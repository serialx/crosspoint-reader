use super::{
    app_abi::Text, children::selection_physical::LookupStorage,
    selection_metadata::SelectionMetadata, session_section::Section, EpubSession,
};

#[repr(C)]
pub(super) struct Series {
    name: [u8; 160],
    length: u32,
    index: f32,
}

impl Series {
    pub(super) fn set(&mut self, name: &[u8], index: Option<f32>) {
        let n = xp_core::utf8::safe_truncate(&name[..name.len().min(self.name.len())]);
        self.name[..n].copy_from_slice(&name[..n]);
        self.length = n as u32;
        self.index = index.unwrap_or(f32::NAN);
    }
}

extern "C" {
    fn xp_vocabulary_enabled() -> bool;
    fn xp_vocabulary_append(
        lookup: *mut LookupStorage,
        title: Text,
        author: Text,
        chapter: Text,
        spine: u16,
        page: u16,
        offset: u32,
        series: *const Series,
    );
}

impl EpubSession {
    pub(super) fn release_disabled_vocabulary(&self) {
        self.with_vocabulary(|cache| {
            if cache.is_some() && !unsafe { xp_vocabulary_enabled() } {
                *cache = None;
            }
        });
    }

    pub(super) fn prepare_vocabulary(&self, spine: u16, page: u16, offset: u32) {
        if unsafe { xp_vocabulary_enabled() } {
            let mut pending = SelectionMetadata::default();
            pending.location = Some((spine, page, offset));
            self.set_selection_metadata(pending);
        }
    }

    pub(super) fn record_vocabulary(&self, lookup: *mut LookupStorage) {
        let mut metadata = self.take_selection_metadata();
        let Some((spine, page, offset)) = metadata.location.take() else {
            return;
        };
        if !unsafe { xp_vocabulary_enabled() } {
            return;
        }
        if let Some(book) = self.loop_book() {
            let access = self.lock_resources();
            if let Some(section) = self.section(&access) {
                let toc = unsafe {
                    Section::select_toc(
                        Some(section),
                        book,
                        i32::from(spine),
                        i32::from(page),
                        self.resources,
                        self.leaves,
                    )
                };
                if let Some(selected) = SelectionMetadata::capture(self, book, toc) {
                    metadata = selected;
                }
            }
        }
        self.with_vocabulary(|cache| unsafe {
            if cache.is_none() {
                let mut loaded =
                    crate::app::stable_owner::allocate(|out: *mut Series| out.write_bytes(0, 1));
                if let Some(series) = loaded.as_deref_mut() {
                    if self.loop_book().is_some_and(|book| {
                        super::book_owner::queries::load_series(book.as_ptr(), series)
                    }) {
                        *cache = loaded;
                    }
                }
            }
            xp_vocabulary_append(
                lookup,
                metadata.title(),
                metadata.author(),
                metadata.chapter(),
                spine,
                page.saturating_add(1),
                offset,
                cache
                    .as_deref()
                    .map_or(core::ptr::null(), core::ptr::from_ref),
            );
        });
    }
}
