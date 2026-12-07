//! A toolbar update owns the reconstructed page and the frozen menu through its FAST upload.
use super::render_resources::ActionLabels;
use super::{page_owner::LoadError, section_owner::ReaderSection};
use super::{
    render::xp_native_reader_source,
    render_resources::physical::{Physical, Query},
    render_resources::renderer::FrozenPage,
    EpubSession, ResourceAccess,
};
use core::{ffi::c_void, ptr};
use xp_ui::{
    ffi::{Paint, SceneView},
    reader::render::Command,
};

extern "C" {
    fn xp_native_toolbar_prepare(
        owner: *const c_void,
        page: *mut c_void,
        view: *const SceneView,
        paint: *const Paint,
        popup: *mut c_void,
        labels: *const ActionLabels,
    ) -> *mut c_void;
    fn xp_native_restore_reader_labels(labels: &ActionLabels);
    fn xp_native_toolbar_release(frame: *mut c_void);
}

#[derive(Clone, Copy, Default, PartialEq, Eq)]
pub(super) enum Pending {
    #[default]
    None,
    Menu,
    Percent,
}

impl EpubSession {
    fn toolbar_underlay_labels(&self, access: &ResourceAccess<'_>) -> Option<ActionLabels> {
        let receipt = self.page_resources(access).receipt()?;
        (!receipt.messages[0].is_null()).then_some(ActionLabels {
            messages: receipt.messages,
            progress: receipt.progress,
        })
    }

    unsafe fn restore_toolbar_canvas(
        &self,
        page: &mut FrozenPage,
        labels: Option<&ActionLabels>,
    ) -> bool {
        let (dest, length) = self.leaves.framebuffer();
        if dest.is_null() || length != 99 * 528 {
            return false;
        }
        let painted = (0..528u16)
            .step_by(80)
            .all(|y| page.paint(dest.add(99 * usize::from(y)), y, (528 - y).min(80)));
        if painted {
            if let Some(labels) = labels {
                xp_native_restore_reader_labels(labels);
            }
        }
        painted
    }

    unsafe fn retry_toolbar_source(&self, access: &ResourceAccess<'_>) -> Result<(), LoadError> {
        self.leaves.font_release(self.resources.font_owner);
        let section = self.section(access).ok_or(LoadError::Source)?;
        let receipt = self
            .page_resources(access)
            .receipt()
            .ok_or(LoadError::Source)?;
        let page =
            ReaderSection::load_page_result(section, self.model(|state| state.current.page))?;
        self.paint_buffered_toolbar_base(access, &page, receipt)?;
        if let Some(labels) = self.toolbar_underlay_labels(access) {
            xp_native_restore_reader_labels(&labels);
        }
        Ok(())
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
        if !self.page_resources(access).overlay_backing() {
            (self.leaves.render_restore_bw)(0);
            return Ok(true);
        }
        let ready = if let Some(mut page) = self.freeze_page(access) {
            self.restore_toolbar_canvas(&mut page, self.toolbar_underlay_labels(access).as_ref())
        } else {
            self.retry_toolbar_source(access)?;
            true
        };
        if ready {
            self.page_resources(access).mark_restored_percent();
        } else {
            self.page_resources(access).set_overlay_backing(false);
        }
        Ok(ready)
    }

    #[inline(never)]
    pub(super) unsafe fn toolbar_from_page(
        &self,
        access: &ResourceAccess<'_>,
        opening: bool,
    ) -> bool {
        // No-shadow refresh reads the baseline again when the next stock operation settles it.
        if self.leaves.query(Query::AsyncRefresh) != 0 {
            return false;
        }
        let history = self.page_resources(access);
        let replacing_toolbar = history.overlay_backing();
        if !replacing_toolbar
            && (!opening
                || history.receipt().is_none()
                || !xp_native_reader_source(ptr::from_ref(self).cast_mut().cast(), 2))
        {
            return false;
        }
        let mut page = match self.freeze_page(access) {
            Some(page) => Some(page),
            None if !replacing_toolbar => return false,
            None => match self.retry_toolbar_source(access) {
                Ok(()) => None,
                Err(LoadError::Memory) => {
                    self.model(|state| state.toolbar_retry = Pending::Menu);
                    return true;
                }
                Err(LoadError::Source) => {
                    history.set_overlay_backing(false);
                    self.model(|state| state.page_stored = false);
                    self.request_update();
                    return true;
                }
            },
        };
        let mut frame = ptr::null_mut();
        let mut stock = false;
        let labels = self.toolbar_underlay_labels(access);
        let restore = |page: &mut Option<super::Box<FrozenPage>>| {
            if replacing_toolbar
                && page
                    .as_mut()
                    .is_some_and(|p| !self.restore_toolbar_canvas(p, labels.as_ref()))
            {
                return false;
            }
            let stored = self.render_operation(access, Command::StoreBw) != 0;
            self.model(|state| state.page_stored = stored);
            history.set_overlay_backing(false);
            true
        };
        let popup = self
            .overlay_popup(access)
            .filter(|p| (self.leaves.popup_active)(p.as_ptr()) != 0);
        let mut page_ready = true;
        self.render_overlay_to(access, &mut |view, paint| {
            if let Some(p) = page.as_deref_mut() {
                frame = xp_native_toolbar_prepare(
                    ptr::from_ref(self).cast(),
                    ptr::from_mut(p).cast(),
                    view,
                    paint,
                    popup.map_or(ptr::null_mut(), |p| p.as_ptr()),
                    labels.as_ref().map_or(ptr::null(), ptr::from_ref),
                );
            }
            if !frame.is_null() {
                return true;
            }
            stock = true;
            page_ready = restore(&mut page);
            page_ready && crate::app::scene::paint(self.resources, view, paint) != 0
        });
        if frame.is_null() && !stock {
            page_ready = restore(&mut page);
        }
        if !page_ready {
            self.request_update();
            return true;
        }
        if frame.is_null() {
            if let Some(popup) = popup {
                (self.leaves.popup_paint)(popup.as_ptr());
            }
        }
        self.push_overlay_refresh(access);
        if !frame.is_null() {
            xp_native_toolbar_release(frame);
            history.set_overlay_backing(true);
            self.model(|state| state.page_stored = true);
        }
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
