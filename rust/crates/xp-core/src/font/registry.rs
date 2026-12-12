//! Font selection and discovery policy. Container and directory ownership stays
//! with the facade so public C++ references and allocation behavior stay stable.
use core::{
    ffi::{c_char, c_void, CStr},
    ptr,
};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct File {
    pub name: *const c_char,
    pub size: u8,
    pub style: u8,
}
#[repr(C)]
#[derive(Clone, Copy)]
pub struct Files {
    pub ctx: *const c_void,
    pub count: usize,
    pub get: unsafe extern "C" fn(*const c_void, usize) -> File,
}
impl Files {
    /// # Safety
    /// index is below count; the callback returns a live borrowed filename.
    pub unsafe fn at(&self, index: usize) -> File {
        (self.get)(self.ctx, index)
    }
}
unsafe fn string<'a>(s: *const c_char) -> &'a [u8] {
    CStr::from_ptr(s).to_bytes()
}

/// # Safety
/// The indexed view and its borrowed filenames stay valid throughout this call.
pub unsafe fn nearest(files: &Files, size: u8, style: u8, exact: bool) -> i32 {
    let mut best = -1;
    let mut delta = 255;
    let mut best_size = 0;
    for i in 0..files.count {
        let f = files.at(i);
        if f.style != style {
            continue;
        }
        if exact {
            if f.size == size {
                return i as i32;
            }
            continue;
        }
        let d = f.size.abs_diff(size);
        if best < 0 || d < delta || (d == delta && f.size < best_size) {
            best = i as i32;
            delta = d;
            best_size = f.size;
        }
    }
    best
}
pub fn font_id(mut hash: u32, name: &[u8], size: u8) -> i32 {
    for &b in name {
        hash = (hash ^ u32::from(b)).wrapping_mul(16777619);
    }
    hash = (hash ^ u32::from(size)).wrapping_mul(16777619);
    if hash == 0 {
        1
    } else {
        hash as i32
    }
}
pub fn vector_name(name: &[u8]) -> Option<usize> {
    let n = name.len().checked_sub(4)?;
    if n == 0 || n > 127 {
        return None;
    }
    let suffix = &name[n..];
    [b".ttf", b".otf", b".ttc"]
        .iter()
        .any(|s| suffix.eq_ignore_ascii_case(*s))
        .then_some(n)
}
pub fn vector_style(name: &[u8]) -> u8 {
    let bold = name.windows(4).any(|s| s.eq_ignore_ascii_case(b"bold"));
    let italic = name.windows(6).any(|s| s.eq_ignore_ascii_case(b"italic"))
        || name.windows(7).any(|s| s.eq_ignore_ascii_case(b"oblique"));
    u8::from(bold) | (u8::from(italic) << 1)
}
// Only a separated suffix overrides the font's metadata. A style word
// inside a family name remains a hint.
fn suffix_role(stem: &[u8]) -> Option<usize> {
    let separator = |b: &u8| matches!(*b, b' ' | b'-' | b'_');
    let at = stem.iter().rposition(separator)?;
    let tail = &stem[at + 1..];
    let previous = &stem[..at];
    for word in [b"italic".as_slice(), b"oblique"] {
        for weight in [b"bold".as_slice(), b"black"] {
            if tail.len() == word.len() + weight.len()
                && tail[..weight.len()].eq_ignore_ascii_case(weight)
                && tail[weight.len()..].eq_ignore_ascii_case(word)
            {
                return Some(3);
            }
            if tail.eq_ignore_ascii_case(word)
                && previous
                    .iter()
                    .rposition(separator)
                    .is_some_and(|pos| previous[pos + 1..].eq_ignore_ascii_case(weight))
            {
                return Some(3);
            }
        }
        if tail.eq_ignore_ascii_case(word) {
            return Some(2);
        }
    }
    if [b"regular".as_slice(), b"book", b"roman"]
        .iter()
        .any(|s| tail.eq_ignore_ascii_case(s))
    {
        return Some(0);
    }
    (tail.eq_ignore_ascii_case(b"bold") || tail.eq_ignore_ascii_case(b"black")).then_some(1)
}

fn tail(size: u8, out: &mut [u8; 11]) -> usize {
    out[0] = b'_';
    let mut n = 1;
    if size >= 100 {
        out[n] = b'0' + size / 100;
        n += 1;
    }
    if size >= 10 {
        out[n] = b'0' + size / 10 % 10;
        n += 1;
    }
    out[n] = b'0' + size % 10;
    n += 1;
    out[n..n + 7].copy_from_slice(b".cpfont");
    n + 7
}
pub fn canonical(name: &[u8], family: &[u8], size: u8) -> bool {
    let mut buf = [0u8; 11];
    let n = tail(size, &mut buf);
    name.starts_with(family) && name.get(family.len()..) == Some(&buf[..n])
}
/// # Safety
/// Strings are terminated; out is writable for capacity bytes (null if zero).
pub unsafe fn path(
    root: *const c_char,
    family: *const c_char,
    file: *const c_char,
    size: u8,
    loose: bool,
    out: *mut u8,
    capacity: usize,
) -> bool {
    if root.is_null() {
        return false;
    }
    let mut tail_buf = [0u8; 11];
    let suffix_len = tail(size, &mut tail_buf);
    let mut parts: [&[u8]; 6] = [&[]; 6];
    parts[0] = string(root);
    parts[1] = b"/";
    if file.is_null() {
        parts[2] = string(family);
        parts[3] = b"/";
        parts[4] = parts[2];
        parts[5] = &tail_buf[..suffix_len];
    } else if loose {
        parts[2] = string(file);
    } else {
        parts[2] = string(family);
        parts[3] = b"/";
        parts[4] = string(file);
    }
    let mut length = 0;
    for part in parts {
        for &b in part {
            if length + 1 < capacity {
                out.add(length).write(b);
            }
            length += 1;
        }
    }
    if capacity != 0 {
        out.add(length.min(capacity - 1)).write(0);
    }
    length > 0 && length < capacity
}

#[repr(C)]
pub struct Candidate {
    pub index: usize,
    pub weight: u16,
    pub italic: bool,
}
/// # Safety
/// Candidates index files and filenames remain live and terminated during selection.
pub unsafe fn select_faces(
    candidates: *const Candidate,
    count: usize,
    files: &Files,
    selected: *mut i32,
) -> bool {
    let candidates = if count == 0 {
        &[]
    } else {
        core::slice::from_raw_parts(candidates, count)
    };
    let mut picks = [None; 4];
    let pick = |role: usize, used: &[Option<usize>; 4]| {
        let regular = used[0].map_or(400, |i| candidates[i].weight);
        let target = if role & 1 != 0 {
            regular.saturating_add(300)
        } else {
            400
        };
        let base = if role == 3 {
            used[2].or(used[0])
        } else {
            used[0]
        };
        candidates
            .iter()
            .enumerate()
            .filter_map(|(i, c)| {
                if used.contains(&Some(i)) {
                    return None;
                }
                let name = string(files.at(c.index).name);
                let stem = &name[..vector_name(name).unwrap_or(name.len())];
                let explicit = suffix_role(stem);
                if let Some(hint) = explicit {
                    if hint != role {
                        return None;
                    }
                } else {
                    let hints = vector_style(stem);
                    let italic = c.italic || hints & 2 != 0;
                    let bold = c.weight >= 700 || hints & 1 != 0;
                    if italic != (role & 2 != 0)
                        || (!(401..700).contains(&c.weight) && bold != (role & 1 != 0))
                        || (role & 1 != 0 && base.is_some_and(|b| c.weight < candidates[b].weight))
                    {
                        return None;
                    }
                }
                let want = if role == 2 && explicit.is_none() {
                    regular
                } else {
                    target
                };
                Some((
                    (
                        explicit.is_none(),
                        c.weight.abs_diff(want),
                        core::cmp::Reverse(c.weight),
                        name,
                    ),
                    i,
                ))
            })
            .min_by_key(|(key, _)| *key)
            .map(|(_, i)| i)
    };
    picks[0] = pick(0, &picks);
    let promoted = picks[0].is_none();
    if promoted {
        picks[0] = [2, 1, 3].into_iter().find_map(|role| pick(role, &picks));
    }
    for role in [2, 1, 3] {
        picks[role] = pick(role, &picks);
    }
    for (role, index) in picks.into_iter().enumerate() {
        selected
            .add(role)
            .write(index.map_or(-1, |i| candidates[i].index as i32));
    }
    promoted && picks[0].is_some()
}

#[repr(C)]
pub struct Discovery {
    pub ctx: *mut c_void,
    pub vectors: bool,
    pub open: unsafe extern "C" fn(*mut c_void, *const c_char, bool) -> i32,
    pub next: unsafe extern "C" fn(*mut c_void, bool, *mut u8, *mut bool) -> bool,
    pub close: unsafe extern "C" fn(*mut c_void, bool),
    pub families: unsafe extern "C" fn(*mut c_void) -> usize,
    pub family_name: unsafe extern "C" fn(*mut c_void, usize) -> *const c_char,
    pub begin_family: unsafe extern "C" fn(*mut c_void, *const c_char, *const u8, usize, bool),
    pub files: unsafe extern "C" fn(*mut c_void, bool) -> Files,
    pub add_file: unsafe extern "C" fn(*mut c_void, bool, *const c_char, u8, u8, bool) -> bool,
    pub commit_family: unsafe extern "C" fn(*mut c_void, bool, *const c_char) -> usize,
    pub diagnostic: unsafe extern "C" fn(*mut c_void, u32, *const c_char, *const c_char, usize),
    pub end_family: unsafe extern "C" fn(*mut c_void),
}
unsafe fn family_exists(io: &Discovery, name: &[u8]) -> bool {
    for i in 0..(io.families)(io.ctx) {
        if string((io.family_name)(io.ctx, i)) == name {
            return true;
        }
    }
    false
}
unsafe fn scan_directory(
    io: &Discovery,
    root: *const c_char,
    family: *const c_char,
    dir: *const c_char,
) {
    if (io.open)(io.ctx, dir, false) != 1 {
        (io.close)(io.ctx, false);
        return;
    }
    let mut name = [0u8; 128];
    let mut directory = false;
    while (io.next)(io.ctx, false, name.as_mut_ptr(), &mut directory) {
        if directory || name[0] == b'.' || name[0] == b'_' {
            continue;
        }
        let text = string(name.as_ptr().cast());
        let (vector, size, style) = if let Some(size) = crate::sdfont::filename(text) {
            (false, size, 0)
        } else if io.vectors {
            if let Some(base) = vector_name(text) {
                (true, 0, vector_style(&text[..base]))
            } else {
                continue;
            }
        } else {
            continue;
        };
        if !vector {
            let files = (io.files)(io.ctx, false);
            if nearest(&files, size, style, true) >= 0 {
                (io.diagnostic)(io.ctx, 3, name.as_ptr().cast(), dir, 0);
                continue;
            }
        }
        let canonical = !vector && canonical(text, string(family), size);
        // The allocator callback preserves filename OOM handling before checking paths.
        if !(io.add_file)(io.ctx, vector, name.as_ptr().cast(), size, style, canonical) {
            continue;
        }
    }
    (io.close)(io.ctx, false);
    let cp_count = (io.files)(io.ctx, false).count;
    let vec_count = (io.files)(io.ctx, true).count;
    if cp_count == 0 && vec_count == 0 {
        return;
    }
    let n = (io.commit_family)(io.ctx, cp_count == 0, dir);
    (io.diagnostic)(io.ctx, 4, family, root, n);
}
/// # Safety
/// Discovery callbacks synchronously borrow names and maintain live container
/// records until the next mutation. Root/child file handles belong to the facade.
pub unsafe fn scan_root(io: &Discovery, root: *const c_char) {
    let opened = (io.open)(io.ctx, root, true);
    if opened != 1 {
        (io.diagnostic)(
            io.ctx,
            if opened == 0 { 1 } else { 2 },
            root,
            ptr::null(),
            0,
        );
        (io.close)(io.ctx, true);
        return;
    }
    let mut name = [0u8; 128];
    let mut directory = false;
    while (io.next)(io.ctx, true, name.as_mut_ptr(), &mut directory) {
        if name[0] == b'.' || name[0] == b'_' {
            continue;
        }
        let text = string(name.as_ptr().cast());
        if directory {
            if family_exists(io, text) {
                continue;
            }
            (io.begin_family)(io.ctx, root, name.as_ptr(), text.len(), false);
            let mut dir = [0u8; 160];
            path(
                root,
                name.as_ptr().cast(),
                name.as_ptr().cast(),
                0,
                true,
                dir.as_mut_ptr(),
                dir.len(),
            );
            scan_directory(io, root, name.as_ptr().cast(), dir.as_ptr().cast());
            (io.end_family)(io.ctx);
        } else if io.vectors {
            let Some(base) = vector_name(text) else {
                continue;
            };
            if family_exists(io, &text[..base]) {
                continue;
            }
            (io.begin_family)(io.ctx, root, name.as_ptr(), base, true);
            if !(io.add_file)(io.ctx, true, name.as_ptr().cast(), 0, 0, false) {
                (io.end_family)(io.ctx);
                continue;
            }
            (io.commit_family)(io.ctx, true, ptr::null());
            name[base] = 0;
            (io.diagnostic)(io.ctx, 5, name.as_ptr().cast(), root, 0);
            (io.end_family)(io.ctx);
        }
    }
    (io.close)(io.ctx, true);
}

/// # Safety
/// Same indexed-view loan contract as nearest; emit only appends an output size.
pub unsafe fn sizes(files: &Files, ctx: *mut c_void, emit: unsafe extern "C" fn(*mut c_void, u8)) {
    let mut seen = [false; 256];
    for i in 0..files.count {
        seen[usize::from(files.at(i).size)] = true;
    }
    for (size, &present) in seen.iter().enumerate() {
        if present {
            emit(ctx, size as u8);
        }
    }
}
/// # Safety
/// Getter returns stable terminated names; target contains length readable bytes.
pub unsafe fn find_family(
    ctx: *const c_void,
    count: usize,
    get: unsafe extern "C" fn(*const c_void, usize) -> *const c_char,
    target: &[u8],
) -> i32 {
    for i in 0..count {
        if string(get(ctx, i)) == target {
            return i as i32;
        }
    }
    -1
}
/// # Safety
/// Roots are terminated and static; the synchronous exists callback retains no path.
pub unsafe fn root(
    family: *const c_char,
    hidden: *const c_char,
    visible: *const c_char,
    exists: unsafe extern "C" fn(*const c_char) -> bool,
    write: bool,
) -> *const c_char {
    if write {
        let hidden_exists = exists(hidden);
        let visible_exists = exists(visible);
        return if hidden_exists {
            hidden
        } else if visible_exists {
            visible
        } else {
            hidden
        };
    }
    if family.is_null() || *family == 0 {
        return ptr::null();
    }
    let mut buf = [0u8; 160];
    for root in [hidden, visible] {
        path(root, family, family, 0, true, buf.as_mut_ptr(), buf.len());
        if exists(buf.as_ptr().cast()) {
            return root;
        }
    }
    ptr::null()
}

/// # Safety
/// Same indexed-view loan contract as nearest.
pub unsafe fn has_size(files: &Files, size: u8) -> bool {
    (0..files.count).any(|i| files.at(i).size == size)
}

#[repr(C)]
pub struct Registry {
    pub ctx: *mut c_void,
    pub clear: unsafe extern "C" fn(*mut c_void),
    pub scan: unsafe extern "C" fn(*mut c_void, *const c_char),
    pub sort: unsafe extern "C" fn(*mut c_void) -> usize,
    pub resize: unsafe extern "C" fn(*mut c_void, usize),
    pub finish: unsafe extern "C" fn(*mut c_void) -> usize,
}
/// # Safety
/// Registry owns its family container; scans are synchronous and roots are static.
pub unsafe fn discover(
    io: &Registry,
    hidden: *const c_char,
    visible: *const c_char,
    maximum: usize,
) -> bool {
    (io.clear)(io.ctx);
    (io.scan)(io.ctx, hidden);
    (io.scan)(io.ctx, visible);
    if (io.sort)(io.ctx) > maximum {
        (io.resize)(io.ctx, maximum);
    }
    (io.finish)(io.ctx) != 0
}

#[cfg(test)]
mod selection_tests {
    use super::*;

    fn select<const N: usize>(faces: [(&CStr, u16, bool); N]) -> (bool, [i32; 4]) {
        unsafe extern "C" fn at(ctx: *const c_void, index: usize) -> File {
            File {
                name: (*ctx.cast::<&CStr>().add(index)).as_ptr(),
                size: 0,
                style: 0,
            }
        }
        let names = faces.map(|f| f.0);
        let files = Files {
            ctx: names.as_ptr().cast(),
            count: N,
            get: at,
        };
        let candidates: [Candidate; N] = core::array::from_fn(|index| Candidate {
            index,
            weight: faces[index].1,
            italic: faces[index].2,
        });
        let mut selected = [-1; 4];
        let promoted =
            unsafe { select_faces(candidates.as_ptr(), N, &files, selected.as_mut_ptr()) };
        (promoted, selected)
    }

    #[test]
    fn explicit_suffix_overrides_metadata() {
        assert_eq!(
            select([
                (c"Family_black-oblique.TTF", 400, false),
                (c"Family Book.ttf", 700, true),
                (c"Family-Italic.otf", 400, false),
                (c"Family-Bold.ttf", 400, true)
            ]),
            (false, [1, 3, 2, 0])
        );
        assert_eq!(suffix_role(b"Boldface"), None);
        assert_eq!(suffix_role(b"Family-BlackItalic"), Some(3));
        assert_eq!(suffix_role(b"Family_roman"), Some(0));
    }

    #[test]
    fn promote_single_style_only_once() {
        assert_eq!(
            select([(c"Family-Oblique.ttf", 400, true)]),
            (true, [0, -1, -1, -1])
        );
        assert_eq!(select([]), (false, [-1; 4]));
    }
}
