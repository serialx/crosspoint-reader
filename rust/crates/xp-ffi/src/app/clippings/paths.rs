extern crate alloc;

use super::super::bookmarks::persistence;
use super::{
    append, copy,
    io::{File, Io, Mode},
    Result, Store,
};
use alloc::vec::Vec;
use xp_core::book::{cache_key, residual::extension};

#[derive(Clone, Copy)]
enum State {
    #[cfg(any(test, feature = "app-test"))]
    Clippings,
    All,
}

const SUFFIXES: [&[u8]; 5] = [b"", b".bak", b".tmp", b".deleted", b".migrate.bak"];
const DEPTH: usize = 32;

#[derive(Clone, Copy)]
enum Phase {
    Check,
    Move,
    Rollback,
}

struct Rename {
    from: Vec<u8>,
    to: Vec<u8>,
}

impl Rename {
    fn new(from: &[u8], to: &[u8], suffix: &[u8]) -> Result<Self> {
        Ok(Self {
            from: append(&[from, suffix, b"\0"])?,
            to: append(&[to, suffix, b"\0"])?,
        })
    }
    fn source(&self) -> &[u8] {
        &self.from[..self.from.len() - 1]
    }
    fn target(&self) -> &[u8] {
        &self.to[..self.to.len() - 1]
    }
    fn present(&self, io: &impl Io) -> Result<bool> {
        if self.from == self.to {
            return Ok(false);
        }
        if io.checked_exists(self.target())? {
            return Err(());
        }
        io.checked_exists(self.source())
    }
}

struct Directory<F> {
    file: Option<F>,
    from: Vec<u8>,
    to: Vec<u8>,
}
struct Workspace<F: File> {
    stack: [Directory<F>; DEPTH],
    name: [u8; 1024],
}
impl<F: File> Drop for Workspace<F> {
    fn drop(&mut self) {
        // Native MoveDirectory[] destroys deeper directory handles first.
        for entry in self.stack.iter_mut().rev() {
            drop(entry.file.take());
        }
    }
}

impl<I: Io, const B: usize> Store<I, B> {
    pub fn delete_for_path(&self, book: &[u8], kind: &[u8]) -> bool {
        let Ok(path) = self.store_path(book, kind) else {
            return false;
        };
        let mut ok = true;
        for suffix in SUFFIXES {
            let Ok(sidecar) = append(&[&path, suffix]) else {
                return false;
            };
            if self.io.exists(&sidecar) && !self.io.remove(&sidecar) {
                self.error(
                    format_args!("Failed deleting clipping state: "),
                    &[&sidecar],
                );
                ok = false;
            }
        }
        ok
    }

    fn move_path(&self, old: &[u8], new: &[u8], phase: Phase) -> Result<()> {
        if old == new {
            return Ok(());
        }
        if matches!(phase, Phase::Check) {
            if self.io.exists(new) {
                return Err(());
            }
            return Ok(());
        }
        let (src, dst) = if matches!(phase, Phase::Rollback) {
            (new, old)
        } else {
            (old, new)
        };
        if self.io.exists(src) && !self.io.rename(src, dst) {
            return Err(());
        }
        Ok(())
    }

    fn move_reading_state(
        &self,
        from: &[u8],
        to: &[u8],
        phase: Phase,
        entry: &I::File,
    ) -> Result<()> {
        let xtc = extension(from, b".xtc") || extension(from, b".xtch");
        if !xtc
            && !extension(from, b".epub")
            && !extension(from, b".txt")
            && !extension(from, b".md")
        {
            return Ok(());
        }
        self.move_path(
            &self.cache_path(from, xtc)?,
            &self.cache_path(to, xtc)?,
            phase,
        )?;
        if !xtc {
            let identity = entry.identity();
            self.move_path(
                &self.identified_cache(from, identity)?,
                &self.identified_cache(to, identity)?,
                phase,
            )?;
            let old = persistence::path(from).map_err(|_| ())?;
            let new = persistence::path(to).map_err(|_| ())?;
            self.move_path(&old, &new, phase)?;
        }
        Ok(())
    }

    fn move_stores(
        &self,
        from: &[u8],
        to: &[u8],
        phase: Phase,
        state: State,
        entry: Option<&I::File>,
    ) -> Result<()> {
        if matches!(state, State::All) {
            self.move_reading_state(from, to, phase, entry.ok_or(())?)?;
        }
        let source = self.store_path(from, b"epub")?;
        let target = self.store_path(to, b"epub")?;
        if source == target {
            return Ok(());
        }
        for suffix in SUFFIXES {
            let old = append(&[&source, suffix])?;
            let new = append(&[&target, suffix])?;
            match phase {
                Phase::Check => {
                    if self.io.exists(&new) {
                        self.error(
                            format_args!("Move would overwrite saved clippings: "),
                            &[to],
                        );
                        return Err(());
                    }
                }
                Phase::Move | Phase::Rollback => {
                    let (src, dst) = match phase {
                        Phase::Rollback => (&new, &old),
                        _ => (&old, &new),
                    };
                    if self.io.exists(src) && !self.io.rename(src, dst) {
                        self.error(
                            format_args!("Failed moving clipping state: "),
                            &[src, b" -> ", dst],
                        );
                        return Err(());
                    }
                }
            }
        }
        Ok(())
    }

    fn move_tree(
        &self,
        from: &[u8],
        to: &[u8],
        phase: Phase,
        state: State,
        workspace: &mut Workspace<I::File>,
    ) -> Result<()> {
        for directory in &mut workspace.stack {
            if let Some(mut file) = directory.file.take() {
                file.close();
            }
        }
        let root = self.io.open(from, Mode::Read).ok_or(())?;
        if !root.is_directory() {
            return Err(());
        }
        workspace.stack[0] = Directory {
            file: Some(root),
            from: copy(from)?,
            to: copy(to)?,
        };
        let mut depth = 1;
        while depth > 0 {
            let directory = &mut workspace.stack[depth - 1];
            let file = directory.file.as_mut().ok_or(())?;
            let Some(entry) = file.next().map_err(|_| ())? else {
                file.close();
                depth -= 1;
                continue;
            };
            let length = entry.name(&mut workspace.name);
            if length == 0 || length >= workspace.name.len() {
                self.error(format_args!("Invalid name in folder move"), &[]);
                return Err(());
            }
            let name = &workspace.name[..length];
            if name == b"." || name == b".." {
                continue;
            }
            let old = append(&[
                &directory.from,
                if directory.from.ends_with(b"/") {
                    b""
                } else {
                    b"/"
                },
                name,
            ])?;
            let new = append(&[
                &directory.to,
                if directory.to.ends_with(b"/") {
                    b""
                } else {
                    b"/"
                },
                name,
            ])?;
            if entry.is_directory() {
                if depth == DEPTH {
                    self.error(
                        format_args!("Folder move exceeds directory depth limit"),
                        &[],
                    );
                    return Err(());
                }
                workspace.stack[depth] = Directory {
                    file: Some(entry),
                    from: old,
                    to: new,
                };
                depth += 1;
            } else {
                self.move_stores(&old, &new, phase, state, Some(&entry))?;
            }
        }
        Ok(())
    }

    fn move_file(&self, from: &[u8], to: &[u8], identity: (u64, u32)) -> Result<()> {
        let xtc = extension(from, b".xtc") || extension(from, b".xtch");
        let reflow =
            extension(from, b".epub") || extension(from, b".txt") || extension(from, b".md");
        let mut steps = Vec::new();
        steps
            .try_reserve_exact(SUFFIXES.len() + 7)
            .map_err(|_| ())?;
        let mut plan = |step: Rename| -> Result<()> {
            if step.present(&self.io)? {
                steps.push(step);
            }
            Ok(())
        };
        if reflow {
            let old = persistence::path(from).map_err(|_| ())?;
            let new = persistence::path(to).map_err(|_| ())?;
            // A backup may be the only readable generation after an interrupted save.
            for suffix in [b"".as_slice(), b".bak", b".tmp"] {
                plan(Rename::new(&old, &new, suffix)?)?;
            }
        }
        if reflow || xtc {
            for suffix in [b".key".as_slice(), b".rights", b".meta.json"] {
                plan(Rename::new(from, to, suffix)?)?;
            }
        }
        let old = self.store_path(from, b"epub")?;
        let new = self.store_path(to, b"epub")?;
        for suffix in SUFFIXES {
            plan(Rename::new(&old, &new, suffix)?)?;
        }
        let cache_index = steps.len();
        let mut optional = None;
        let mut stale_sections = None;
        if reflow || xtc {
            let (cache, legacy) = self.cache_move(from, to, xtc, identity)?;
            if cache.present(&self.io)? {
                if legacy {
                    stale_sections = Some(append(&[cache.source(), b"/sections"])?);
                }
                if !self
                    .io
                    .checked_exists(&append(&[cache.source(), b"/progress.bin"])?)?
                    && !self
                        .io
                        .checked_exists(&append(&[cache.source(), b"/progress.bin.tmp"])?)?
                {
                    optional = Some(cache_index);
                }
                steps.push(cache);
            }
        }
        // The book commits last. No path construction is allowed after this point.
        let book = Rename::new(from, to, b"")?;
        if let Some(path) = stale_sections {
            if self.io.checked_exists(&path)? && !self.io.remove_tree(&path) {
                return Err(());
            }
        }
        let mut skipped = None;
        for (index, step) in steps.iter().chain(core::iter::once(&book)).enumerate() {
            if self.io.rename_prepared(&step.from, &step.to) {
                continue;
            }
            if Some(index) == optional {
                skipped = Some(index);
                continue;
            }
            for (i, done) in steps[..index].iter().enumerate().rev() {
                if Some(i) != skipped && !self.io.rename_prepared(&done.to, &done.from) {
                    self.error(
                        format_args!("Book move rollback failed: "),
                        &[done.target()],
                    );
                }
            }
            return Err(());
        }
        if reflow || xtc {
            let (old, new) = steps.get(cache_index).map_or((&[][..], &[][..]), |cache| {
                (
                    cache.source(),
                    if skipped.is_some() {
                        cache.source()
                    } else {
                        cache.target()
                    },
                )
            });
            self.io.moved(from, to, old, new);
        }
        Ok(())
    }

    fn cache_move(
        &self,
        from: &[u8],
        to: &[u8],
        xtc: bool,
        identity: (u64, u32),
    ) -> Result<(Rename, bool)> {
        if xtc {
            return Ok((
                Rename::new(
                    &self.cache_path(from, true)?,
                    &self.cache_path(to, true)?,
                    b"",
                )?,
                false,
            ));
        }
        // An existing legacy target could donate another book's progress on first open.
        if self.io.checked_exists(&self.cache_path(to, false)?)? {
            return Err(());
        }
        let mut old = self.identified_cache(from, identity)?;
        let legacy = !self.io.checked_exists(&old)?;
        if legacy {
            old = self.cache_path(from, false)?;
        }
        let new = self.identified_cache(to, identity)?;
        Ok((Rename::new(&old, &new, b"")?, legacy))
    }

    fn identified_cache(&self, book: &[u8], identity: (u64, u32)) -> Result<Vec<u8>> {
        let mut buf = [0; cache_key::IDENTIFIED_MAX];
        append(&[
            b"/.crosspoint",
            cache_key::identified(self.io.path_hash(book), identity, &mut buf),
        ])
    }

    fn cache_path(&self, book: &[u8], xtc: bool) -> Result<Vec<u8>> {
        let mut buf = [0; cache_key::MAX_LEN];
        append(&[
            b"/.crosspoint",
            cache_key::key(self.io.path_hash(book), xtc, &mut buf),
        ])
    }

    #[cfg(any(test, feature = "app-test"))]
    pub fn move_book(&self, from: &[u8], to: &[u8]) -> bool {
        self.move_with_state(from, to, State::Clippings)
    }

    pub fn move_book_with_state(&self, from: &[u8], to: &[u8]) -> bool {
        self.move_with_state(from, to, State::All)
    }

    fn move_with_state(&self, from: &[u8], to: &[u8], state: State) -> bool {
        if from == to {
            return true;
        }
        if self.io.exists(to) {
            return false;
        }
        let (directory, identity) = {
            let Some(root) = self.io.open(from, Mode::Read) else {
                return false;
            };
            if root.is_directory() {
                (true, (0, 0))
            } else {
                (false, root.identity())
            }
        };
        if !directory && matches!(state, State::All) {
            return self.move_file(from, to, identity).is_ok();
        }
        let mut workspace = if directory {
            // This workspace is temporary; the name buffer must not occupy the task stack.
            let layout = core::alloc::Layout::new::<Workspace<I::File>>();
            let Some(p) = core::ptr::NonNull::new(unsafe {
                alloc::alloc::alloc(layout).cast::<Workspace<I::File>>()
            }) else {
                self.error(format_args!("OOM: folder move work stack"), &[]);
                return false;
            };
            Some(unsafe {
                let slots =
                    core::ptr::addr_of_mut!((*p.as_ptr()).stack).cast::<Directory<I::File>>();
                for i in 0..DEPTH {
                    slots.add(i).write(Directory {
                        file: None,
                        from: Vec::new(),
                        to: Vec::new(),
                    });
                }
                core::ptr::addr_of_mut!((*p.as_ptr()).name)
                    .cast::<u8>()
                    .write_bytes(0, 1024);
                alloc::boxed::Box::from_raw(p.as_ptr())
            })
        } else {
            None
        };
        let mut run = |phase| match &mut workspace {
            Some(workspace) => self.move_tree(from, to, phase, state, workspace),
            None => self.move_stores(from, to, phase, state, None),
        };
        if run(Phase::Check).is_err() {
            return false;
        }
        if run(Phase::Move).is_ok() && self.io.rename(from, to) {
            return true;
        }
        if run(Phase::Rollback).is_err() {
            self.error(
                format_args!("Book move rollback failed: "),
                &[from, b" -> ", to],
            );
        }
        false
    }
}
