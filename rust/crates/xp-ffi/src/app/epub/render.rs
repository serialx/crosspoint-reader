extern crate alloc;
use super::{
    app_abi,
    page::Page,
    page_view::View,
    render_resources::{
        physical::{Physical, Query as PhysicalQuery},
        renderer::{self, Context},
        PageGeometry,
    },
    EpubSession, ResourceAccess,
};

#[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
pub(super) struct BandStatus {
    pub(super) facts: xp_ui::reader::status::Facts,
    paint: Option<super::status_paint::prepared::Prepared>,
    operands: StatusOperands,
    publication: (Option<i32>, bool, u8),
}
#[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
struct StatusOperands {
    value: Option<super::abi::XpEpubStatus>,
    title: xp_ui::network::wifi_resources::SmallZ,
}
#[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
impl BandStatus {
    #[inline(never)]
    fn sample(owner: &EpubSession, access: &ResourceAccess<'_>) -> Option<alloc::boxed::Box<Self>> {
        let mut status = unsafe {
            crate::app::stable_owner::allocate(|p: *mut BandStatus| {
                p.write(BandStatus {
                    facts: Default::default(),
                    paint: None,
                    publication: (None, false, 0),
                    operands: StatusOperands {
                        value: None,
                        title: xp_ui::network::wifi_resources::SmallZ::new(),
                    },
                })
            })
        }?;
        let BandStatus {
            facts,
            publication,
            operands,
            ..
        } = &mut *status;
        let mut copied = true;
        let ready = owner.sample_status(
            access,
            true,
            |f, p, shown, note| {
                *facts = *f;
                *publication = (p, shown, note);
            },
            &mut |_, v| {
                let bytes = unsafe { v.title.bytes() }.unwrap_or_default();
                copied = operands
                    .title
                    .try_reserve(bytes.len())
                    .and_then(|_| operands.title.write_joined(&[bytes]))
                    .is_ok();
                operands.value = Some(super::abi::XpEpubStatus {
                    title: app_abi::Text::from_bytes(&[]),
                    ..*v
                });
            },
        );
        (ready && copied).then_some(status)
    }

    pub(super) unsafe fn painter(
        &self,
        target: &mut crate::page_render::direct::Target,
    ) -> Option<Option<super::status_paint::prepared::Prepared>> {
        let Some(mut value) = self.operands.value else {
            return Some(None);
        };
        value.title = app_abi::Text::from_bytes(self.operands.title.as_bytes());
        super::status_paint::prepared::Prepared::new(&self.facts, &value, target).map(Some)
    }
}
struct RenderContext<'a, 'b> {
    access: &'a ResourceAccess<'b>,
    page: View<'a>,
    dither_images: bool,
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    receipt: core::cell::Cell<Option<super::render_resources::PageReceipt>>,
}
impl RenderContext<'_, '_> {
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    #[inline(never)]
    fn resident_page(&self, inverted: bool) -> bool {
        use renderer::Refusal;
        let session = self.access.owner;
        if session.leaves.query(PhysicalQuery::IsUc8253) == 0 {
            return false;
        }
        let reason = if inverted {
            Refusal::Inverted
        } else if session.has_clippings() {
            Refusal::Clippings
        } else {
            return true;
        };
        reason.log(self);
        false
    }
    fn geometry(&self) -> PageGeometry {
        self.access.owner.page_resources(self.access).geometry()
    }
}
impl Context for RenderContext<'_, '_> {
    fn now(&self) -> u32 {
        unsafe { (self.access.owner.runtime.now_ms)() }
    }
    fn has_images(&self) -> bool {
        !self.dither_images && self.page.has_images()
    }
    #[cfg(feature = "display-uc8253")]
    fn text_only(&self) -> bool {
        !self.page.has_images()
    }
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    #[inline(never)]
    fn prewarm_status(&self, target: &mut crate::page_render::direct::Target) {
        self.access
            .owner
            .with_status(self.access, &mut |facts, value| unsafe {
                super::status_paint::paint_target(facts, value, target, true);
            });
    }
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    type BandStatus = alloc::boxed::Box<BandStatus>;
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    #[inline(never)]
    fn freeze_status(&self) -> Option<Self::BandStatus> {
        BandStatus::sample(self.access.owner, self.access)
    }
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    #[inline(never)]
    fn prepare_status(
        &self,
        status: &mut Self::BandStatus,
        target: &mut crate::page_render::direct::Target,
    ) -> bool {
        if let Some(mut value) = status.operands.value {
            let title = core::mem::replace(
                &mut status.operands.title,
                xp_ui::network::wifi_resources::SmallZ::new(),
            );
            value.title = app_abi::Text::from_bytes(title.as_bytes());
            status.paint = unsafe {
                super::status_paint::prepared::Prepared::new(&status.facts, &value, target)
            };
            return status.paint.is_some();
        }
        true
    }
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    #[inline(never)]
    fn sample(&self, status: &mut Self::BandStatus) {
        #[cfg(not(feature = "app-test"))]
        unsafe {
            (self.access.owner.leaves.status_facts)(
                &mut status.facts,
                super::abi::StatusPhase::Commit,
            )
        };
        let (progress, shown, note) = status.publication;
        self.access.owner.publish_status(progress, shown, note);
    }
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    fn paint_sample(
        &self,
        status: &Self::BandStatus,
        target: &mut crate::page_render::direct::Target,
    ) {
        if let Some(paint) = &status.paint {
            unsafe { paint.paint(&status.facts, &target.glyphs) };
        }
    }
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    fn remember_status(
        &self,
        status: &Self::BandStatus,
        orientation: u8,
        font_generation: u32,
        status_crc: u32,
        images: Option<super::render_resources::ImageReceipt>,
    ) {
        use super::render_resources::{PageReceipt, StatusCounters, StatusReading};
        let g = self.geometry();
        let (Ok(left), Ok(top), Ok(status_top)) =
            (g.left.try_into(), g.top.try_into(), g.status_top.try_into())
        else {
            return;
        };
        let counters = match status.operands.value {
            Some(v) => {
                let (Ok(page), Ok(pages), Ok(y_offset)) =
                    (v.page.try_into(), v.pages.try_into(), v.y_offset.try_into())
                else {
                    return;
                };
                Some(StatusCounters {
                    page,
                    pages,
                    y_offset,
                    book_progress: v.book_progress,
                    building: v.building != 0,
                    bookmarked: v.bookmarked,
                })
            }
            None => None,
        };
        self.receipt.set(Some(PageReceipt {
            messages: [core::ptr::null(); 2],
            progress: [u8::MAX; 2],
            images,
            counters,
            sample: StatusReading {
                clock: status.facts.clock,
                charging: status.facts.charging,
                battery: status.facts.battery_percent,
                clock_valid: status.facts.clock_valid,
            },
            source_crc: xp_core::crc32(self.page.arena()),
            status_crc,
            font_generation,
            orientation,
            font: g.font,
            left,
            top,
            status_top,
        }));
    }
    fn images_need_decode(&self) -> bool {
        self.page.info(self.access.owner.leaves).images_need_decode != 0
    }
    fn elements(&self) -> u16 {
        self.page.element_count()
    }
    fn take_forced(&self) -> bool {
        self.access.owner.take_forced_refresh(self.access)
    }
    fn counter(&self) -> u32 {
        self.access.owner.render_refresh_counter(self.access) as u32
    }
    fn set_counter(&self, value: u32) {
        self.access
            .owner
            .set_render_refresh_counter(self.access, value.cast_signed());
    }
    fn frequency(&self) -> u32 {
        self.access.owner.refresh_frequency(self.access) as u32
    }
    fn text_aa(&self) -> bool {
        self.access.owner.settings(false).text_aa != 0
    }
    fn is_a4(&self) -> bool {
        self.access.owner.overlay_geometry().a4 != 0
    }
    fn image_reset(&self) {
        unsafe { crate::assets::xp_assets_image_reset(false) };
    }
    fn paint(&self, owner: core::pin::Pin<&super::render_resources::PageResources>, mode: u8) {
        #[cfg(not(feature = "reader-strips"))]
        let _ = owner;
        let geometry = self.geometry();
        #[allow(unused_mut)]
        let mut request = crate::page_render::direct::Request {
            font: geometry.font,
            x: geometry.left,
            y: geometry.top,
            mode,
            plan: core::ptr::null_mut(),
            bounds: core::ptr::null_mut(),
            count: 0,
            prepare: 0,
            dither_images: u8::from(self.dither_images),
        };
        #[cfg(feature = "reader-strips")]
        if let Some((plan, bounds, preparing)) = owner.plan_loan() {
            request.plan = plan;
            request.bounds = bounds.cast();
            request.count = usize::from(self.page.element_count());
            request.prepare = u8::from(preparing);
        }
        #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
        let write_cache = mode != 0 || !owner.take_cache_replay();
        #[cfg(not(all(feature = "display-uc8253", not(feature = "reader-strips"))))]
        let write_cache = true;
        let status = unsafe {
            crate::page_render::direct::paint_request_current(
                self.page.arena(),
                &request,
                write_cache,
            )
        };
        log_page_status(self.access.owner.leaves, status);
    }
    fn highlights(&self) {
        let geometry = self.geometry();
        self.access.owner.draw_clipping_highlights(
            self.access,
            self.page,
            geometry.font,
            geometry.top,
            geometry.left,
        );
    }
    fn status(&self) {
        self.access.owner.render_status_bar(self.access);
    }
    fn log_enabled(&self, severity: u8) -> bool {
        unsafe { (self.access.owner.leaves.log_enabled)(severity) != 0 }
    }
    fn log(&self, severity: u8, bytes: &[u8]) {
        unsafe {
            (self.access.owner.leaves.log)(
                severity,
                app_abi::Text {
                    data: b"ERS".as_ptr(),
                    len: 3,
                },
                app_abi::Text {
                    data: bytes.as_ptr(),
                    len: bytes.len(),
                },
            )
        };
    }
}

pub(super) fn log_page_status(leaves: &super::abi::XpEpubLeaves, status: u32) {
    let message: &[u8] = match status {
        1 => b"Invalid page render (1)",
        2 => b"Invalid page render (2)",
        _ => return,
    };
    unsafe {
        (leaves.log)(
            1,
            app_abi::Text::from_bytes(b"GFX"),
            app_abi::Text::from_bytes(message),
        );
    }
}
impl EpubSession {
    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    #[inline(never)]
    pub(super) unsafe fn freeze_page(
        &self,
        access: &ResourceAccess<'_>,
    ) -> Option<alloc::boxed::Box<renderer::FrozenPage>> {
        let receipt = self.page_resources(access).receipt()?;
        let index = self.model(|state| state.current.page);
        let page = self.load_page(self.section(access)?, index)?;
        self.freeze_loaded_page(access, &page, receipt)
    }

    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    pub(super) unsafe fn freeze_loaded_page(
        &self,
        access: &ResourceAccess<'_>,
        page: &Page,
        receipt: super::render_resources::PageReceipt,
    ) -> Option<alloc::boxed::Box<renderer::FrozenPage>> {
        let view = page.borrow();
        if view.has_images() != receipt.images.is_some() || self.has_clippings() {
            return None;
        }
        let _scan = super::render_resources::PageFontScan::builtin(
            self.leaves,
            self.resources,
            Some((
                view.arena(),
                receipt.font,
                receipt.left.into(),
                receipt.top.into(),
            )),
        )?;
        let sample = self.previous_status(access, receipt)?;
        renderer::FrozenPage::prepare(self.resources, view.arena(), receipt, &sample)
    }

    #[cfg(all(
        feature = "display-uc8253",
        not(feature = "reader-strips"),
        target_os = "none",
        not(feature = "app-test")
    ))]
    #[inline(never)]
    pub(super) unsafe fn paint_buffered_toolbar_base(
        &self,
        access: &ResourceAccess<'_>,
        page: &Page,
        receipt: super::render_resources::PageReceipt,
    ) -> Result<(), super::page_owner::LoadError> {
        use super::page_owner::LoadError;
        use crate::page_render::{direct, gray};
        let mut target = gray::snapshot().ok_or(LoadError::Source)?;
        if target.glyphs.orientation != receipt.orientation
            || target.glyphs.plane != 0
            || target.glyphs.strip != 0
            || target.inverted != 0
            || self.has_clippings()
        {
            return Err(LoadError::Source);
        }
        // All fallible screen operands are acquired while the previous canvas is intact.
        let sample = self
            .previous_status(access, receipt)
            .ok_or(LoadError::Memory)?;
        let status = sample.painter(&mut target).ok_or(LoadError::Memory)?;
        let view = page.borrow();
        let request = direct::Request {
            font: receipt.font,
            x: receipt.left.into(),
            y: receipt.top.into(),
            mode: 0,
            plan: core::ptr::null_mut(),
            bounds: core::ptr::null_mut(),
            count: 0,
            prepare: 0,
            dither_images: u8::from(receipt.images.is_some_and(|image| image.dither)),
        };
        target
            .glyphs
            .buffer
            .write_bytes(255, target.glyphs.buffer_len as usize);
        if direct::paint(view.arena(), &target, &request, false) != 0 {
            return Err(LoadError::Source);
        }
        if let Some(status) = status {
            status.paint(&sample.facts, &target.glyphs);
        }
        Ok(())
    }

    #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
    fn previous_status(
        &self,
        access: &ResourceAccess<'_>,
        receipt: super::render_resources::PageReceipt,
    ) -> Option<alloc::boxed::Box<BandStatus>> {
        let mut sample = BandStatus::sample(self, access)?;
        match (sample.operands.value.as_mut(), receipt.counters) {
            (Some(value), Some(saved)) => {
                value.page = saved.page.into();
                value.pages = saved.pages.into();
                value.book_progress = saved.book_progress;
                value.y_offset = saved.y_offset.into();
                value.building = u8::from(saved.building);
                value.bookmarked = saved.bookmarked;
            }
            (_, None) => sample.operands.value = None,
            (None, Some(_)) => return None,
        }
        sample.facts.clock = receipt.sample.clock;
        sample.facts.clock_valid = receipt.sample.clock_valid;
        sample.facts.battery_percent = receipt.sample.battery;
        sample.facts.charging = receipt.sample.charging;
        Some(sample)
    }

    pub(super) fn render_contents(
        &self,
        access: &ResourceAccess<'_>,
        page: Page,
        font: i32,
        dither_images: bool,
        margins: [i32; 4],
        strip_enabled: bool,
    ) -> bool {
        #[cfg(feature = "app-test")]
        if matches!(page.borrow(), View::Legacy(..)) {
            self.render_legacy_contents(access, page, font, margins, strip_enabled);
            return true;
        }
        #[cfg(feature = "app-test")]
        assert!(self.legacy_pages.get().is_none() && self.render_hooks.is_none());
        let view = page.borrow();
        let context = RenderContext {
            access,
            page: view,
            dither_images,
            #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
            receipt: core::cell::Cell::new(None),
        };
        let geometry = PageGeometry {
            font,
            left: margins[3],
            top: margins[0],
            status_top: self.overlay_geometry().height - margins[2] - 8,
            inverted: self.leaves.query(PhysicalQuery::Inverted) != 0,
            ..PageGeometry::EMPTY
        };
        #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
        let strip_enabled = {
            let _ = strip_enabled;
            context.resident_page(geometry.inverted)
        };
        let committed = renderer::run(
            self.page_resources(access),
            view.arena(),
            self.leaves,
            &context,
            self.resources,
            geometry,
            strip_enabled,
        );
        #[cfg(all(feature = "display-uc8253", not(feature = "reader-strips")))]
        if committed {
            if let Some(receipt) = context.receipt.get() {
                self.page_resources(access).remember(receipt);
                #[cfg(all(target_os = "none", not(feature = "app-test")))]
                unsafe {
                    xp_native_reader_source(self as *const Self as *mut core::ffi::c_void, 1);
                }
            }
        }
        // The run's frame lease detaches all Page/source loans before Page release.
        drop(page);
        committed
    }
}

#[cfg(feature = "app-test")]
use core::ffi::c_void;
#[cfg(feature = "app-test")]
use xp_ui::reader::render::{self, Command, PhysicalRenderer, Query, Renderer};

#[cfg(feature = "app-test")]
struct RenderCall<'a, 'b> {
    access: &'a ResourceAccess<'b>,
    native: PhysicalRenderer<'a>,
    page: View<'a>,
    font: i32,
    left: i32,
    top: i32,
}
#[cfg(feature = "app-test")]
impl RenderCall<'_, '_> {
    fn highlights(&self, page: View<'_>, font: i32, left: i32, top: i32) {
        let owner = self.access.owner;
        #[cfg(feature = "app-test")]
        if let Some(hook) = owner.render_hooks {
            unsafe { (hook.highlights)(hook.context, page.fixture_pointer(), font, top, left) };
            return;
        }
        owner.draw_clipping_highlights(self.access, page, font, top, left);
    }
}
#[cfg(feature = "app-test")]
impl Drop for RenderCall<'_, '_> {
    fn drop(&mut self) {
        let owner = self.access.owner;
        unsafe { (owner.legacy_render().render_finish_page)(owner.native(self.access)) };
    }
}

#[cfg(feature = "app-test")]
impl Renderer for RenderCall<'_, '_> {
    fn query(&self, query: Query) -> u32 {
        let owner = self.access.owner;
        match query {
            Query::TakeForced => u32::from(owner.take_forced_refresh(self.access)),
            Query::Counter => owner.render_refresh_counter(self.access) as u32,
            _ => self.native.query(query),
        }
    }
    fn execute(&self, command: Command) -> u32 {
        let owner = self.access.owner;
        match command {
            Command::Status => {
                #[cfg(feature = "app-test")]
                if let Some(hook) = owner.render_hooks {
                    unsafe { (hook.status)(hook.context) };
                    return 0;
                }
                owner.render_status_bar(self.access);
            }
            Command::Highlights => {
                self.highlights(self.page, self.font, self.left, self.top);
            }
            Command::SetCounter(value) => {
                owner.set_render_refresh_counter(self.access, value as i32);
            }
            _ => return self.native.execute(command),
        }
        0
    }
}
#[cfg(feature = "app-test")]
impl EpubSession {
    pub(super) fn render_legacy_contents(
        &self,
        access: &ResourceAccess<'_>,
        page: Page,
        font: i32,
        margins: [i32; 4],
        strip_enabled: bool,
    ) {
        let native = self.native(access);
        let services = unsafe { (self.legacy_render().render_services)(native).as_ref() }
            .expect("physical renderer services");
        let call = RenderCall {
            access,
            native: unsafe { PhysicalRenderer::new(services) },
            page: page.borrow(),
            font,
            left: margins[3],
            top: margins[0],
        };
        let context = (&call as *const RenderCall<'_, '_>).cast_mut().cast();
        let View::Legacy(raw, services) = page.borrow() else {
            panic!("legacy Page required");
        };
        unsafe {
            (services.render_bind_page)(
                native,
                raw.as_ptr(),
                font,
                margins[3],
                margins[0],
                margins[2],
                legacy_highlights,
                context,
            )
        };
        render::render(&call, strip_enabled);
        // Detach strip sources, prewarm and buffers before destroying their Page.
        drop(call);
        drop(page);
    }
}

#[cfg(feature = "app-test")]
unsafe extern "C" fn legacy_highlights(
    context: *mut c_void,
    page: *mut c_void,
    font: i32,
    left: i32,
    top: i32,
) {
    let call = unsafe { &*context.cast::<RenderCall<'_, '_>>() };
    assert_eq!(call.page.fixture_pointer(), page);
    call.highlights(call.page, font, left, top);
}

#[cfg(all(
    feature = "display-uc8253",
    not(feature = "reader-strips"),
    target_os = "none",
    not(feature = "app-test")
))]
extern "C" {
    pub(super) fn xp_native_reader_source(owner: *mut core::ffi::c_void, operation: u8) -> bool;
}

#[cfg(all(
    feature = "display-uc8253",
    not(feature = "reader-strips"),
    not(feature = "app-test")
))]
mod replay {
    use super::{renderer::FrozenPage, BandStatus, EpubSession};
    use crate::app::{
        abi::Resources,
        epub::{
            abi::XpEpubLeaves,
            render_resources::{PageFontScan, PageReceipt},
            section_owner::CachedSection,
        },
    };

    struct SavedPage {
        section: CachedSection,
        index: u32,
        receipt: PageReceipt,
        status: Box<BandStatus>,
        leaves: &'static XpEpubLeaves,
        resources: &'static Resources,
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_page_operands(owner: &EpubSession) -> *mut SavedPage {
        let access = owner.borrowed_resources();
        let capture = || {
            let receipt = owner.page_resources(&access).receipt()?;
            let (spine, index) = owner.model(|s| (s.current.spine, s.current.page));
            let section =
                CachedSection::open(owner.book(&access)?, spine, owner.resources, owner.leaves)?;
            let status = owner.previous_status(&access, receipt)?;
            let index = index.try_into().ok()?;
            crate::app::stable_owner::allocate(|out: *mut SavedPage| {
                out.write(SavedPage {
                    section,
                    index,
                    receipt,
                    status,
                    leaves: owner.leaves,
                    resources: owner.resources,
                });
            })
        };
        capture().map_or(core::ptr::null_mut(), Box::into_raw)
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_page_reopen(saved: &SavedPage) -> *mut FrozenPage {
        let prepare = || {
            let page = saved.section.page(saved.index)?;
            let bytes = page.borrow().arena();
            let r = saved.receipt;
            let _scan = PageFontScan::builtin(
                saved.leaves,
                saved.resources,
                Some((bytes, r.font, r.left.into(), r.top.into())),
            )?;
            FrozenPage::prepare(saved.resources, bytes, r, &saved.status)
        };
        prepare().map_or(core::ptr::null_mut(), Box::into_raw)
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_page_operands_release(saved: *mut SavedPage) {
        drop(Box::from_raw(saved));
    }

    use super::alloc::boxed::Box;

    use super::super::render_resources::ActionLabels;

    #[no_mangle]
    unsafe extern "C" fn xp_epub_page_actions(
        owner: &EpubSession,
        out: &mut ActionLabels,
        publish: bool,
    ) -> bool {
        let access = owner.borrowed_resources();
        let resources = owner.page_resources(&access);
        let Some(mut receipt) = resources.receipt() else {
            return false;
        };
        if publish {
            receipt.messages = out.messages;
            receipt.progress = out.progress;
            resources.remember(receipt);
        } else {
            out.messages = receipt.messages;
            out.progress = receipt.progress;
        }
        true
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_freeze_page(owner: &EpubSession) -> *mut FrozenPage {
        let access = owner.borrowed_resources();
        owner
            .freeze_page(&access)
            .map_or(core::ptr::null_mut(), Box::into_raw)
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_frozen_rows(
        page: &mut FrozenPage,
        dst: *mut u8,
        first: u16,
        rows: u16,
    ) -> bool {
        page.paint(dst, first, rows)
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_release_page(page: *mut FrozenPage) {
        drop(Box::from_raw(page));
    }
}
