//! Read-only section-cache queries used while mapping a saved reader position.
use super::{file::CacheFile, owner::ReaderSection};
use crate::{
    app::{
        abi,
        epub::{abi::XpEpubLeaves, Text},
    },
    section_cache::{self, Query},
};
use core::{ffi::c_void, ptr::NonNull};

pub(in crate::app::epub) struct CachedSection {
    path: Text,
    resources: &'static abi::Resources,
    leaves: &'static XpEpubLeaves,
}
impl CachedSection {
    pub(in crate::app::epub) unsafe fn open(
        book: NonNull<c_void>,
        spine: i32,
        resources: &'static abi::Resources,
        leaves: &'static XpEpubLeaves,
    ) -> Option<Self> {
        Some(Self {
            path: unsafe { ReaderSection::cache_path(book, spine) }?,
            resources,
            leaves,
        })
    }
    #[cfg(all(
        feature = "display-uc8253",
        not(feature = "reader-strips"),
        not(feature = "app-test")
    ))]
    pub(in crate::app::epub) fn page(&self, index: u32) -> Option<super::super::page_owner::Page> {
        CacheFile::new(&self.path, self.resources, self.leaves)
            .with_page_file(index, |file, bytes, visible| {
                file.load_page(self.resources, bytes, visible).ok()
            })
    }

    #[cfg(all(
        feature = "display-uc8253",
        not(feature = "reader-strips"),
        not(feature = "app-test")
    ))]
    pub(in crate::app::epub) fn committed_page(
        &self,
        index: u32,
        partial: Option<super::PageRange>,
        lost_partial: &mut bool,
    ) -> Option<super::super::page_owner::Page> {
        if let Some(range) = partial {
            let mut path = Text::default();
            path.assign_parts(&[self.path.bytes(), b".part"]).ok()?;
            if unsafe { (self.resources.path_exists)(path.wire()) } != 0 {
                let mut file = super::super::book_owner::FileSlot::new();
                if file.open(self.leaves, &path, false, c"SCT") {
                    if file.seek(range.offset.get()) {
                        let page = file.load_page(self.resources, range.length, range.visible);
                        // A failed chapter restart can leave only the header of the old page source.
                        if matches!(page, Err(super::super::page_owner::LoadError::Source)) {
                            *lost_partial =
                                range.length > file.size().saturating_sub(range.offset.get());
                        }
                        return page.ok();
                    }
                    let truncated = range.offset.get() > file.size();
                    drop(file);
                    let page = self.page(index);
                    *lost_partial = truncated && page.is_none();
                    return page;
                }
            }
        }
        self.page(index)
    }

    pub(in crate::app::epub) fn query(&self, operation: Query) -> Option<u16> {
        let mut file = CacheFile::new(&self.path, self.resources, self.leaves);
        let mut out = [0; 3];
        section_cache::query(&mut file, operation, &mut out)?;
        Some(out[0] as u16)
    }
    pub(in crate::app::epub) fn anchor(&self, anchor: &[u8]) -> Option<u16> {
        let mut file = CacheFile::new(&self.path, self.resources, self.leaves);
        section_cache::anchor(&mut file, anchor).map(|page| page as u16)
    }
}
