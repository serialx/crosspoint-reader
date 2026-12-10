//! A toolbar update owns the reconstructed page and the frozen menu through its FAST upload.
use super::render_resources::ActionLabels;
use super::{page_owner::LoadError, section_owner::ReaderSection};
use super::{
    render_resources::physical::{Physical, Query},
    render_resources::renderer::FrozenPage,
    EpubSession, ResourceAccess,
};
use core::{ffi::c_void, ptr};
use xp_ui::ffi::{Paint, SceneView};

extern "C" {
    fn xp_native_borrow_reader_page(owner: *const c_void) -> *mut c_void;
    fn xp_native_toolbar_prepare(
        owner: *const c_void,
        page: *mut c_void,
        view: *const SceneView,
        paint: *const Paint,
        popup: *mut c_void,
        labels: *const ActionLabels,
        deferred: bool,
    ) -> *mut c_void;
    fn xp_native_toolbar_release(frame: *mut c_void);
}

#[derive(Clone, Copy, Default, PartialEq, Eq)]
pub(super) enum Pending {
    #[default]
    None,
    Menu,
    Percent,
}

#[repr(C)]
struct PendingToolbarPage {
    reader: *const EpubSession,
    page: *const FrozenPage,
    orientation: u8,
}

struct PageLoan(ptr::NonNull<FrozenPage>);

impl Drop for PageLoan {
    fn drop(&mut self) {
        unsafe { super::render::xp_epub_release_page(self.0.as_ptr()) };
    }
}

impl EpubSession {
    unsafe fn borrow_toolbar_page(&self, orientation: Option<u8>) -> Option<PageLoan> {
        let held = PageLoan(ptr::NonNull::new(
            xp_native_borrow_reader_page(ptr::from_ref(self).cast()).cast(),
        )?);
        if let Some(orientation) = orientation {
            let mut candidate = PendingToolbarPage {
                reader: self,
                page: held.0.as_ptr(),
                orientation,
            };
            if !super::render::xp_native_reader_source(ptr::from_mut(&mut candidate).cast(), 4) {
                return None;
            }
        }
        Some(held)
    }

    fn toolbar_underlay_labels(&self, access: &ResourceAccess<'_>) -> Option<ActionLabels> {
        let receipt = self.page_resources(access).receipt()?;
        (!receipt.messages[0].is_null()).then_some(ActionLabels {
            messages: receipt.messages,
            progress: receipt.progress,
        })
    }

    unsafe fn toolbar_page(
        &self,
        access: &ResourceAccess<'_>,
    ) -> Result<super::Box<FrozenPage>, LoadError> {
        let section = self.section(access).ok_or(LoadError::Source)?;
        let receipt = self
            .page_resources(access)
            .receipt()
            .ok_or(LoadError::Source)?;
        let page =
            ReaderSection::load_page_result(section, self.model(|state| state.current.page))?;
        self.freeze_loaded_page(access, &page, receipt, true)
            .ok_or(LoadError::Memory)
    }

    // A pending transition owns the next complete input gesture. The last uploaded
    // menu stays on the panel until its replacement can be prepared.
    pub(super) fn retry_pending_toolbar(&self) -> bool {
        let pending = self.model(|state| state.toolbar_retry);
        if pending == Pending::None {
            return false;
        }
        let mut input = core::mem::MaybeUninit::uninit();
        unsafe { self.leaves.input_snapshot(input.as_mut_ptr()) };
        let input = unsafe { input.assume_init() };
        if input.released & xp_ui::model::BACK != 0 {
            self.model(|state| state.toolbar_retry = Pending::None);
            return false;
        }
        if input.released != 0
            || input.touch_flags & xp_ui::model::TOUCH_RELEASED != 0
            || input.swipe != 0
        {
            self.model(|state| state.toolbar_retry = Pending::None);
            match pending {
                Pending::Menu => self.redraw_overlay(),
                Pending::Percent => self.activate_more_row(self.model(|state| state.panel_index)),
                Pending::None => {}
            }
        }
        true
    }

    pub(super) unsafe fn restore_toolbar_page(
        &self,
        access: &ResourceAccess<'_>,
    ) -> Result<bool, LoadError> {
        if self.leaves.query(Query::UsesBandPath) == 0 {
            (self.leaves.render_restore_bw)(0);
            return Ok(true);
        }
        if self.borrow_toolbar_page(None).is_none() {
            let _page = self.toolbar_page(access).or_else(|_| {
                self.leaves.font_release(self.resources.font_owner);
                self.toolbar_page(access)
            })?;
        }
        self.page_resources(access).mark_restored_percent();
        Ok(true)
    }

    pub(super) unsafe fn replace_toolbar(
        &self,
        access: &ResourceAccess<'_>,
        opening: bool,
        after_settle: impl FnOnce(),
    ) -> bool {
        let history = self.page_resources(access);
        let loan = if !opening
            && history.overlay_backing()
            && self.with_recovery(|state, recovery| {
                state.refresh_pending
                    && !state.facts.frame_stale
                    && recovery.committed_position.is_some_and(|pos| {
                        pos.page == state.current.page && pos.spine == state.current.spine
                    })
            }) == Some(true)
        {
            history
                .receipt()
                .and_then(|r| self.borrow_toolbar_page(Some(r.display.orientation())))
        } else {
            None
        };
        self.settle_overlay_refresh(access);
        after_settle();
        self.prepare_toolbar(access, opening, loan)
    }

    pub(super) unsafe fn toolbar_from_page(
        &self,
        access: &ResourceAccess<'_>,
        opening: bool,
    ) -> bool {
        self.prepare_toolbar(access, opening, None)
    }

    #[inline(never)]
    unsafe fn prepare_toolbar(
        &self,
        access: &ResourceAccess<'_>,
        opening: bool,
        mut loan: Option<PageLoan>,
    ) -> bool {
        // No-shadow refresh reads the baseline again when the next stock operation settles it.
        let deferred = self.leaves.query(Query::AsyncRefresh) != 0;
        if self.leaves.query(Query::UsesBandPath) == 0 {
            return false;
        }
        let history = self.page_resources(access);
        if opening && !history.overlay_backing() && history.receipt().is_none() {
            // The page has not committed yet. Its ordinary render will reopen the menu.
            self.request_update();
            return true;
        }
        let popup = self
            .overlay_popup(access)
            .filter(|p| (self.leaves.popup_active)(p.as_ptr()) != 0);
        let labels = self.toolbar_underlay_labels(access);
        for attempt in 0..2 {
            if attempt != 0 {
                self.leaves.font_release(self.resources.font_owner);
            }
            // A rejected replacement must reload from the receipt, even if another reader consumer survives settle.
            let existing = if opening {
                self.borrow_toolbar_page(None)
            } else {
                loan.take()
            };
            let page = if let Some(page) = existing {
                page
            } else {
                match self.toolbar_page(access) {
                    Ok(page) => PageLoan(ptr::NonNull::from(super::Box::leak(page))),
                    Err(LoadError::Source) if attempt != 0 => {
                        history.set_overlay_backing(false);
                        self.model(|state| state.page_stored = false);
                        self.request_update();
                        return true;
                    }
                    Err(_) => continue,
                }
            };
            let mut frame = ptr::null_mut();
            self.render_overlay_to(access, &mut |view, paint| {
                frame = xp_native_toolbar_prepare(
                    ptr::from_ref(self).cast(),
                    page.0.as_ptr().cast(),
                    view,
                    paint,
                    popup.map_or(ptr::null_mut(), |p| p.as_ptr()),
                    labels.as_ref().map_or(ptr::null(), ptr::from_ref),
                    deferred,
                );
                !frame.is_null()
            });
            if !frame.is_null() {
                // A prepared toolbar owns the page through the deferred baseline upload.
                core::mem::forget(page);
                self.push_overlay_refresh(access);
                xp_native_toolbar_release(frame);
                history.set_overlay_backing(true);
                self.model(|state| state.page_stored = true);
                return true;
            }
        }
        self.model(|state| state.toolbar_retry = Pending::Menu);
        true
    }
}

#[no_mangle]
unsafe extern "C" fn xp_epub_toolbar_popup(owner: &EpubSession) -> *mut c_void {
    let access = owner.borrowed_resources();
    owner
        .overlay_popup(&access)
        .map_or(ptr::null_mut(), |p| p.as_ptr())
}
