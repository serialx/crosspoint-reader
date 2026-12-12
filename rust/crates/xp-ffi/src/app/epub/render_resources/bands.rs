//! Resident presentation borrowed by the SDK until synchronous detach.
extern crate alloc;
use super::*;
use crate::{
    app::resources::Buffer as Allocation,
    display_source::{DisplayPlaneSource, DisplaySource},
    page_render::gray,
};
use core::{
    cell::{Cell, RefCell, UnsafeCell},
    ffi::c_void,
    mem::MaybeUninit,
    ptr, slice,
};

use crate::page_render::images::resident::{history, LoadError, Placement, ResidentImage};

const ROWS: usize = 80;

struct Status {
    mask: Allocation,
    orientation: u8,
    black: Option<Allocation>,
    target: crate::page_render::direct::Target,
    left: u8,
    stride: u8,
    first: u16,
    end: u16,
}
impl Status {
    fn region(&self) -> (usize, usize, usize, usize) {
        (
            self.left.into(),
            self.stride.into(),
            self.first.into(),
            self.end.into(),
        )
    }

    #[inline(never)]
    fn prepare_target<P: physical::Physical, C: Context>(
        turn: &BandTurn<'_, '_, P, C>,
    ) -> Option<()> {
        let call = turn.call;
        let top = usize::try_from(call.frame.owner.frame.page().status_top).ok()?;
        turn.status
            .replace(Some(Self::new(call.resources, top, usize::MAX)?));
        Some(())
    }

    #[inline(never)]
    fn new(
        resources: &'static crate::app::abi::Resources,
        top: usize,
        bottom: usize,
    ) -> Option<Self> {
        Self::from_target(resources, top, bottom, unsafe { gray::snapshot()? })
    }

    fn from_target(
        resources: &'static crate::app::abi::Resources,
        top: usize,
        bottom: usize,
        mut target: crate::page_render::direct::Target,
    ) -> Option<Self> {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        if target.fonts != unsafe { resources.font_owner.get() }.cast() {
            return None;
        }
        let t = &mut target.glyphs;
        let orientation = t.orientation;
        let (width, height) = if orientation & 1 == 0 {
            (panel_geometry.height, panel_geometry.width)
        } else {
            (panel_geometry.width, panel_geometry.height)
        };
        let top = top.min(height);
        let bottom = bottom.min(height);
        let rows = bottom.checked_sub(top)?;
        let logical_stride = width / 8;
        let logical_bytes = rows * logical_stride;
        if logical_bytes > (panel_geometry.stride * ROWS) {
            return None;
        }
        let (left, right, first, end) = match orientation {
            0 => (top, bottom, 0, panel_geometry.height),
            1 => (0, panel_geometry.width, height - bottom, height - top),
            2 => (
                panel_geometry.width - bottom,
                panel_geometry.width - top,
                0,
                panel_geometry.height,
            ),
            _ => (0, panel_geometry.width, top, bottom),
        };
        let left = left / 8;
        let stride = right.div_ceil(8) - left;
        let bytes = stride * (end - first);
        if bytes > (panel_geometry.stride * ROWS) {
            return None;
        }
        // Keep logical paint storage separate from the already validated first body band.
        let mask = Allocation::allocate(
            resources,
            abi::MEMORY_DEFAULT,
            (bytes + logical_bytes).max(1),
        )?;
        t.buffer = unsafe { mask.as_ptr().add(bytes) };
        t.buffer_len = logical_bytes as u32;
        t.width = width as i32;
        t.height = height as i32;
        t.stride = logical_stride as i32;
        t.origin_y = top as i32;
        t.rows = rows as i32;
        t.orientation = 3;
        t.strip = 1;
        if !t.valid() {
            return None;
        }
        Some(Self {
            mask,
            orientation,
            black: None,
            target,
            left: left as u8,
            stride: stride as u8,
            first: first as u16,
            end: end as u16,
        })
    }

    unsafe fn freeze<C: Context>(&mut self, context: &C, sample: &C::BandStatus) {
        self.capture(|target| context.paint_sample(sample, target));
    }

    unsafe fn capture(&mut self, mut paint: impl FnMut(&mut crate::page_render::direct::Target)) {
        for black in [false, true] {
            let dst = if black {
                let Some(layer) = &self.black else {
                    break;
                };
                layer.as_ptr()
            } else {
                self.mask.as_ptr()
            };
            let background = if black { 0 } else { 255 };
            self.target
                .glyphs
                .buffer
                .write_bytes(background, self.target.glyphs.buffer_len as usize);
            paint(&mut self.target);
            self.pack(dst, black);
        }
    }

    unsafe fn pack(&self, dst: *mut u8, black: bool) {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let t = &self.target.glyphs;
        let logical = slice::from_raw_parts(t.buffer, t.buffer_len as usize);
        let logical_stride = t.stride as usize;
        let top = t.origin_y as usize;
        let orientation = self.orientation;
        let (left, row_bytes, first, end) = self.region();
        let native = slice::from_raw_parts_mut(dst, row_bytes * (end - first));
        native.fill(if black { 0 } else { 255 });
        for (index, &byte) in logical.iter().enumerate() {
            let bits = if black { byte } else { !byte };
            if bits == 0 {
                continue;
            }
            let y = top + index / logical_stride;
            for bit in 0..8 {
                if bits & (0x80 >> bit) == 0 {
                    continue;
                }
                let x = (index % logical_stride) * 8 + bit;
                let (px, py) = match orientation {
                    0 => (y, panel_geometry.height - 1 - x),
                    1 => (panel_geometry.width - 1 - x, panel_geometry.height - 1 - y),
                    2 => (panel_geometry.width - 1 - y, x),
                    _ => (x, y),
                };
                let dst = &mut native[(py - first) * row_bytes + px / 8 - left];
                let bit = 0x80 >> (px & 7);
                if black {
                    *dst |= bit
                } else {
                    *dst &= !bit
                }
            }
        }
    }
    fn fingerprint(&self) -> u32 {
        let (_, stride, first, end) = self.region();
        let bytes = stride * (end - first);
        let digest = |mask: &Allocation| {
            xp_core::crc32(unsafe { slice::from_raw_parts(mask.as_ptr(), bytes) })
        };
        digest(&self.mask)
            ^ self
                .black
                .as_ref()
                .map_or(0, |mask| digest(mask).rotate_left(1))
    }

    fn overlay(&self, band: &mut [u8], y: usize, rows: usize) {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let (left, row_bytes, first, end) = self.region();
        for row in first.max(y)..end.min(y + rows) {
            let offset = (row - y) * panel_geometry.stride + left;
            let mask = unsafe {
                slice::from_raw_parts(self.mask.as_ptr().add((row - first) * row_bytes), row_bytes)
            };
            let pixels = &mut band[offset..offset + row_bytes];
            if let Some(layer) = &self.black {
                let black = unsafe {
                    slice::from_raw_parts(layer.as_ptr().add((row - first) * row_bytes), row_bytes)
                };
                for ((dst, white), black) in pixels.iter_mut().zip(mask).zip(black) {
                    *dst = (*dst & white) | black;
                }
            } else {
                for (dst, src) in pixels.iter_mut().zip(mask) {
                    *dst &= src;
                }
            }
        }
    }
}

#[derive(Clone, Copy)]
enum Body<'a> {
    Text,
    Placeholder(&'a [Placement<'a>]),
    Pixels(&'a [ResidentImage]),
}

#[derive(Clone, Copy, PartialEq)]
enum Upload {
    First,
    Bw,
    #[cfg(feature = "ssd1677-resident")]
    Gray,
}

struct BandTurn<'a, 'b, P, C> {
    call: &'a Call<'b, P, C>,
    body: Body<'a>,
    highlights: super::super::Highlights,
    dither: bool,
    mixed: bool,
    absolute: bool,
    source: UnsafeCell<MaybeUninit<DisplayPlaneSource>>,
    status: RefCell<Option<Status>>,
    fonts: RefCell<Option<crate::font_runtime::PresentationFonts>>,
    upload: Cell<Upload>,
}

#[inline(always)]
pub(super) fn render<P: physical::Physical, C: Context>(
    call: &Call<'_, P, C>,
) -> Result<bool, Refusal> {
    if !call.replay.context.text_only() {
        return render_image(call);
    }
    present(call, Body::Text)
}

impl From<LoadError> for Refusal {
    fn from(error: LoadError) -> Self {
        match error {
            LoadError::Unavailable => Self::Images,
            LoadError::Allocation => Self::ImageAllocation,
        }
    }
}

#[inline(never)]
fn render_image<P: physical::Physical, C: Context>(call: &Call<'_, P, C>) -> Result<bool, Refusal> {
    let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
    let geometry = call.frame.owner.frame.page();
    let placements = Placement::read_page(call.frame.arena, geometry.left, geometry.top)
        .map_err(Refusal::from)?;
    let load = || {
        ResidentImage::load_page(
            &placements,
            (panel_geometry.stride * panel_geometry.height) * 2,
        )
    };
    // Off-screen images still participate in stock's cold placeholder refresh.
    let initial =
        if placements.iter().any(|p| !p.on_screen) && call.replay.context.images_need_decode() {
            Err(LoadError::Unavailable)
        } else {
            load()
        };
    let images = match initial {
        Ok(images) => images,
        Err(LoadError::Allocation) => return Err(Refusal::ImageAllocation),
        Err(LoadError::Unavailable) => {
            if !call.replay.context.images_need_decode() {
                return Err(Refusal::Images);
            }
            if call.replay.context.has_images() && !geometry.placeholder_sent {
                if !present(call, Body::Placeholder(&placements))? {
                    return Ok(false);
                }
                call.replay.context.remember_transient();
                let frame = &call.frame.owner.frame;
                frame.set_page(PageGeometry {
                    placeholder_sent: true,
                    ..frame.page()
                });
                call.gray.take();
                call.frame.owner.frame.scratch.release();
            }
            Placement::decode_missing(&placements).map_err(Refusal::from)?;
            match load() {
                Ok(images) => images,
                Err(error) => {
                    let frame = &call.frame.owner.frame;
                    frame.set_page(PageGeometry {
                        replay_without_cache: true,
                        ..frame.page()
                    });
                    return Err(error.into());
                }
            }
        }
    };
    let fingerprints = if images.len() > 1 {
        history::Fingerprints::collect(images.len(), |i| Ok(images[i].fingerprint()))?
    } else {
        history::Fingerprints::Empty
    };
    let completed = present(call, Body::Pixels(&images))?;
    if completed {
        history::publish(xp_core::crc32(call.frame.arena), fingerprints);
    }
    Ok(completed)
}

#[inline(never)]
fn present<P: physical::Physical, C: Context>(
    call: &Call<'_, P, C>,
    body: Body<'_>,
) -> Result<bool, Refusal> {
    // Read the title while the ordinary lookup still has the full footer and raster budget.
    let mut sample = call
        .replay
        .context
        .freeze_status()
        .ok_or(Refusal::StatusPaint)?;
    let highlights = if matches!(body, Body::Placeholder(_)) {
        Default::default()
    } else {
        call.replay
            .context
            .freeze_highlights()
            .ok_or(Refusal::PlanAllocation)?
    };
    let turn = unsafe {
        crate::app::stable_owner::allocate(|out: *mut BandTurn<'_, '_, P, C>| {
            out.write(BandTurn {
                call,
                body,
                absolute: render::absolute_image_planes(call, call.replay.context.has_images()),
                highlights,
                mixed: !matches!(body, Body::Text) && call.replay.context.elements() > 1,
                dither: matches!(body, Body::Pixels(_)) && !call.replay.context.has_images(),
                source: UnsafeCell::new(MaybeUninit::uninit()),
                status: RefCell::new(None),
                fonts: RefCell::new(None),
                upload: Cell::new(Upload::First),
            });
        })
    }
    .ok_or(if matches!(body, Body::Text) {
        Refusal::PlanAllocation
    } else {
        Refusal::ImageAllocation
    })?;
    if let Err(reason) = turn.prepare(&mut sample) {
        call.gray.take();
        call.frame.owner.frame.scratch.release();
        return Err(reason);
    }
    let peer = call.replay.context.painted_peer(&sample);
    drop(sample);
    if matches!(body, Body::Placeholder(_)) {
        turn.execute(Command::Display(xp_ui::scene::Refresh::Fast));
    } else {
        render::render_resident(&*turn, call.frame.owner.frame.page().inverted);
    }
    let completed = call.replay.physical.source(ptr::null_mut());
    if completed {
        history::publish_peer(peer);
    }
    Ok(completed)
}

#[cold]
pub(in crate::app::epub) fn source_lost() -> ! {
    #[cfg(target_os = "none")]
    unsafe {
        extern "C" {
            fn freeink_x3_abandon_band();
        }
        freeink_x3_abandon_band();
    }
    panic!("resident font presentation invalidated");
}

unsafe extern "C" fn paint<P: physical::Physical, C: Context>(
    ctx: *mut c_void,
    scratch: *mut u8,
    y: u16,
    rows: u16,
) -> u32 {
    let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
    let turn = &*ctx.cast::<BandTurn<'_, '_, P, C>>();
    let count = usize::from(rows);
    #[cfg(feature = "ssd1677-resident")]
    if turn.upload.get() == Upload::Gray {
        let p = turn.call.replay.physical;
        let mut begin = physical::Op::new(physical::Kind::StripBegin);
        begin.y = y;
        begin.rows = rows;
        begin.buffer = scratch;
        p.operation(&begin);
        scratch.write_bytes(0, count * panel_geometry.stride);
        if !turn.paint_body(false) {
            source_lost();
        }
        p.operation(&physical::Op::new(physical::Kind::StripEnd));
        return 0;
    }
    if turn.upload.replace(Upload::Bw) != Upload::First && !turn.raster(scratch, y, rows, true) {
        source_lost();
    }
    if turn.call.frame.owner.frame.page().inverted {
        for byte in slice::from_raw_parts_mut(scratch, count * panel_geometry.stride) {
            *byte = !*byte;
        }
    }
    0
}

unsafe extern "C" fn paint_plane<P: physical::Physical, C: Context>(
    ctx: *mut c_void,
    dest: *mut u8,
    y: u16,
    rows: u16,
    plane: u8,
) -> u32 {
    let turn = &*ctx.cast::<BandTurn<'_, '_, P, C>>();
    turn.upload.set(Upload::Bw);
    let Some(mut target) = gray::snapshot() else {
        return 1;
    };
    let absolute = plane != 0 && turn.absolute;
    let g = &mut target.glyphs;
    g.buffer = dest;
    g.origin_y = i32::from(y);
    g.rows = i32::from(rows);
    g.buffer_len = (g.rows * g.stride) as u32;
    g.strip = 1;
    g.plane = plane;
    g.absolute = u8::from(absolute);
    let count = g.buffer_len as usize;
    dest.write_bytes(if plane == 0 || absolute { 255 } else { 0 }, count);
    if plane == 0 {
        turn.highlights.paint(g);
    }
    let ok = turn.paint_into(
        &target,
        plane != 0 && !absolute && !turn.call.replay.context.text_aa(),
    );
    let strip = slice::from_raw_parts_mut(dest, count);
    if plane == 0 || absolute {
        turn.status
            .borrow()
            .as_ref()
            .unwrap()
            .overlay(strip, y.into(), rows.into());
    }
    if plane == 0 && turn.call.frame.owner.frame.page().inverted {
        for byte in strip {
            *byte = !*byte;
        }
    }
    u32::from(!ok)
}

impl<P: physical::Physical, C: Context> BandTurn<'_, '_, P, C> {
    #[inline(never)]
    fn prepare(&self, sample: &mut C::BandStatus) -> Result<(), Refusal> {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let call = self.call;
        if !call.frame.allocate(
            call.resources,
            PlaneBuffer::Scratch,
            panel_geometry.stride * ROWS,
        ) {
            return Err(Refusal::Scratch);
        }
        let scratch = call.frame.buffer(PlaneBuffer::Scratch);
        Status::prepare_target(self).ok_or(Refusal::StatusTarget)?;
        let context = call.replay.context;
        let stamp = {
            let mut status = self.status.borrow_mut();
            let target = &mut status.as_mut().unwrap().target;
            if !context.prepare_status(sample, target) {
                return Err(Refusal::StatusPaint);
            }
            unsafe {
                (*(*target.fonts).registry.generation).load(core::sync::atomic::Ordering::Acquire)
            }
        };
        let font_identity = context.font_identity().ok_or(Refusal::Generation)?;
        self.attach(scratch, stamp)?;
        context.sample(sample);
        let mut status = self.status.borrow_mut();
        let status = status.as_mut().unwrap();
        unsafe {
            status.freeze(context, sample);
            if !matches!(self.body, Body::Placeholder(_)) {
                let images = match self.body {
                    Body::Pixels(images) => Some(super::super::ImageReceipt {
                        staged: false,
                        fingerprint: match images {
                            [only] => only.fingerprint(),
                            _ => 0,
                        },
                        dither: self.dither,
                        mixed: self.mixed,
                    }),
                    _ => None,
                };
                context.remember_status(
                    sample,
                    status.orientation,
                    font_identity,
                    status.fingerprint(),
                    images,
                );
            }
            status.overlay(
                slice::from_raw_parts_mut(
                    scratch,
                    panel_geometry.first_rows() * panel_geometry.stride,
                ),
                panel_geometry.first(),
                panel_geometry.first_rows(),
            );
        }
        Ok(())
    }
    unsafe fn raster(&self, scratch: *mut u8, y: u16, rows: u16, with_status: bool) -> bool {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let p = self.call.replay.physical;
        let mode = p.query(physical::Query::Mode);
        p.operation(&physical::Op::new(physical::Kind::Mode));
        let mut begin = physical::Op::new(physical::Kind::StripBegin);
        begin.y = y;
        begin.rows = rows;
        begin.buffer = scratch;
        p.operation(&begin);
        let length = usize::from(rows) * panel_geometry.stride;
        scratch.write_bytes(255, length);
        if !self.highlights.0.is_empty() {
            if let Some(target) = gray::snapshot() {
                self.highlights.paint(&target.glyphs);
            }
        }
        let ok = self.paint_body(false);
        let band = slice::from_raw_parts_mut(scratch, length);
        let y = usize::from(y);
        let rows = usize::from(rows);
        if with_status {
            self.status
                .borrow()
                .as_ref()
                .unwrap()
                .overlay(band, y, rows);
        }
        p.operation(&physical::Op::new(physical::Kind::StripEnd));
        let mut restore = physical::Op::new(physical::Kind::Mode);
        restore.mode = mode as u8;
        p.operation(&restore);
        ok
    }
    unsafe fn paint_body(&self, images_only: bool) -> bool {
        let Some(target) = gray::snapshot() else {
            return false;
        };
        self.paint_into(&target, images_only)
    }

    unsafe fn paint_into(
        &self,
        target: &crate::page_render::direct::Target,
        images_only: bool,
    ) -> bool {
        if matches!(self.body, Body::Text) {
            return self
                .call
                .gray
                .borrow_mut()
                .as_mut()
                .is_some_and(|plan| plan.replay_to(target));
        }
        let count = match self.body {
            Body::Pixels(images) => images.len(),
            Body::Placeholder(placements) => placements.len(),
            Body::Text => unreachable!(),
        };
        let paint = |i: usize| match self.body {
            Body::Pixels(images) => images[i].paint(target, self.dither),
            Body::Placeholder(placements) => placements[i].placeholder(target),
            Body::Text => unreachable!(),
        };
        if self.mixed && !images_only {
            self.call
                .gray
                .borrow()
                .as_ref()
                .is_some_and(|plan| plan.replay_images(target, count, paint))
        } else {
            for i in 0..count {
                paint(i);
            }
            true
        }
    }

    #[inline(never)]
    fn attach(&self, scratch: *mut u8, stamp: u32) -> Result<(), Refusal> {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let call = self.call;
        let owner =
            unsafe { call.resources.font_owner.get() }.cast::<crate::font_registry::Owner>();
        let Some(lease) = (unsafe { crate::font_runtime::FontReadLease::acquire(owner) }) else {
            return Err(Refusal::FontWriter);
        };
        if unsafe { (*(*owner).registry.generation).load(core::sync::atomic::Ordering::Acquire) }
            != stamp
        {
            return Err(Refusal::Generation);
        }
        let image_bottom = match self.body {
            Body::Pixels(images) => images.iter().map(|i| i.bottom).max().unwrap_or(0),
            Body::Placeholder(placements) => {
                placements.iter().map(|i| i.y + i.height).max().unwrap_or(0)
            }
            Body::Text => 0,
        };
        let bottom = if self.mixed || matches!(self.body, Body::Text) {
            call.prepare_gray(true)?;
            image_bottom.max(
                call.gray
                    .borrow()
                    .as_ref()
                    .ok_or(Refusal::UnsupportedPlan)?
                    .body_bottom(),
            )
        } else {
            image_bottom
        };
        if bottom.max(self.highlights.bottom()) > call.frame.owner.frame.page().status_top {
            let mut status = self.status.borrow_mut();
            let status = status.as_mut().unwrap();
            let (_, stride, first, end) = status.region();
            status.black = Some(
                Allocation::allocate(
                    call.resources,
                    abi::MEMORY_DEFAULT,
                    (stride * (end - first)).max(1),
                )
                .ok_or(Refusal::StatusTarget)?,
            );
        }
        // Keep the first pixel band ready before any command can reach the panel.
        if !unsafe {
            self.raster(
                scratch,
                panel_geometry.first() as u16,
                panel_geometry.first_rows() as u16,
                false,
            )
        } {
            return Err(Refusal::FirstBand);
        }
        let source = self.source.get().cast::<DisplayPlaneSource>();
        unsafe {
            source.write(DisplayPlaneSource {
                source: DisplaySource {
                    struct_size: core::mem::size_of::<DisplayPlaneSource>() as u32,
                    ctx: ptr::from_ref(self).cast_mut().cast(),
                    scratch,
                    capacity: (panel_geometry.stride * ROWS) as u32,
                    rows: ROWS as u16,
                    width: panel_geometry.width as u16,
                    paint: Some(paint::<P, C>),
                },
                paint_plane: Some(paint_plane::<P, C>),
            });
        }
        if !call.replay.physical.source(source.cast()) {
            return Err(Refusal::Install);
        }
        let pin = lease.into_presentation();
        let valid = if !self.mixed && !matches!(self.body, Body::Text) {
            unsafe {
                (*(*owner).registry.generation).load(core::sync::atomic::Ordering::Acquire) == stamp
            }
        } else {
            call.gray
                .borrow()
                .as_ref()
                .is_some_and(|plan| unsafe { plan.current(owner) })
        };
        if !valid {
            call.replay.physical.source(ptr::null_mut());
            return Err(Refusal::Generation);
        }
        self.fonts.replace(Some(pin));
        Ok(())
    }
}

impl<P: physical::Physical, C: Context> Renderer for BandTurn<'_, '_, P, C> {
    #[cfg(feature = "ssd1677-resident")]
    fn has_whole_gray_source(&self) -> bool {
        crate::app::epub::band_geometry::BandGeometry::current().width == 800
            && matches!(self.body, Body::Text)
    }

    fn query(&self, q: Query) -> u32 {
        if matches!(q, Query::ImagesNeedDecode) && !matches!(self.body, Body::Text) {
            return 0;
        }
        self.call.query(q)
    }
    fn execute(&self, cmd: Command) -> u32 {
        match cmd {
            Command::StoreBw => return 1,
            Command::RestoreBw => {
                return self
                    .call
                    .replay
                    .physical
                    .operation(&physical::Op::new(physical::Kind::Cleanup))
            }
            Command::Clear(_) | Command::Page | Command::Images
                if self.call.query(Query::OverlayCaps) & 1 == 0 =>
            {
                return 0
            }
            #[cfg(feature = "ssd1677-resident")]
            Command::CopyLsb | Command::CopyMsb if self.has_whole_gray_source() => {
                self.upload.set(Upload::Gray);
                let result = self.call.execute(cmd);
                self.upload.set(Upload::Bw);
                return result;
            }
            Command::Status => return 0,
            Command::BorrowScratch => {
                return u32::from(!self.call.frame.buffer(PlaneBuffer::Scratch).is_null())
            }
            Command::GrayBase(mode) => {
                let mut op = physical::Op::new(physical::Kind::GrayBase);
                op.mode = mode as u8;
                return self.call.replay.physical.operation(&op);
            }
            Command::Page | Command::Images => {
                if !unsafe { self.paint_body(matches!(cmd, Command::Images)) } {
                    source_lost();
                }
                return 0;
            }
            _ => {}
        }
        self.call.execute(cmd)
    }
}

// SD shares the panel bus. Compose and pack one physical band at a time before upload.
pub(in crate::app::epub) struct StagedPlane {
    strips: alloc::vec::Vec<GrayStrip>,
    scratch: Allocation,
    generation: u32,
}

impl StagedPlane {
    fn new(resources: &'static abi::Resources) -> Option<Self> {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        crate::assets::stream_cached_image_rows();
        Some(Self {
            strips: alloc::vec::Vec::new(),
            scratch: Allocation::allocate(
                resources,
                abi::MEMORY_DEFAULT,
                panel_geometry.stride * ROWS,
            )?,
            generation: 0,
        })
    }

    #[inline(never)]
    unsafe fn compose(
        &mut self,
        resources: &'static abi::Resources,
        arena: &[u8],
        font: i32,
        x: i32,
        y: i32,
        mode: u8,
        images_only: bool,
        absolute: bool,
        dither: bool,
        write_cache: bool,
        highlights: &super::super::Highlights,
    ) -> Option<alloc::vec::Vec<GrayStrip>> {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let mut paint = crate::page_render::direct::ImagePaint::new()?;
        let mut strips = alloc::vec::Vec::new();
        strips
            .try_reserve_exact(panel_geometry.height.div_ceil(ROWS))
            .ok()?;
        let mut generation = 0;
        for first in (0..panel_geometry.height).step_by(ROWS) {
            let rows = ROWS.min(panel_geometry.height - first);
            let bytes =
                slice::from_raw_parts_mut(self.scratch.as_ptr(), rows * panel_geometry.stride);
            bytes.fill(if mode == 0 || absolute { 255 } else { 0 });
            let g = &mut paint.target.glyphs;
            g.buffer = bytes.as_mut_ptr();
            g.buffer_len = bytes.len() as u32;
            g.origin_y = first as i32;
            g.rows = rows as i32;
            g.strip = 1;
            g.plane = mode;
            g.absolute = u8::from(absolute);
            if mode == 0 {
                highlights.paint(g);
            }
            if !paint.compose(arena, font, x, y, images_only, dither, write_cache) {
                return None;
            }
            if mode == 0 {
                generation = xp_core::crc32_extend(generation, bytes);
            }
            strips.push(GrayStrip::save(resources, bytes)?);
        }
        if mode == 0 {
            self.generation = generation;
        }
        Some(strips)
    }

    unsafe fn paint_rows(
        strips: &[GrayStrip],
        status: Option<&Status>,
        dest: *mut u8,
        y: usize,
        rows: usize,
    ) -> bool {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        if dest.is_null() || y > panel_geometry.height || rows > panel_geometry.height - y {
            return false;
        }
        let output = slice::from_raw_parts_mut(dest, rows * panel_geometry.stride);
        let mut first = y;
        while first < y + rows {
            let index = first / ROWS;
            let origin = index * ROWS;
            let height = ROWS.min(panel_geometry.height - origin);
            let count = (origin + height - first).min(y + rows - first);
            let begin = (first - y) * panel_geometry.stride;
            let target = &mut output[begin..begin + count * panel_geometry.stride];
            if first == origin && count == height {
                strips[index].restore(target);
            } else {
                strips[index].restore_range(target, first - origin, height);
            }
            first += count;
        }
        if let Some(status) = status {
            status.overlay(output, y, rows);
        }
        true
    }
}

struct StagedUpload<'a> {
    plane: &'a StagedPlane,
    gray: &'a [GrayStrip],
    absolute: bool,
    status: Cell<Option<&'a Status>>,
    inverted: bool,
}

impl StagedUpload<'_> {
    unsafe extern "C" fn feed_plane(
        ctx: *mut c_void,
        dest: *mut u8,
        y: u16,
        rows: u16,
        plane: u8,
    ) -> u32 {
        if plane == 0 {
            return Self::feed(ctx, dest, y, rows);
        }
        let upload = &*ctx.cast::<Self>();
        let count = crate::app::epub::band_geometry::BandGeometry::current()
            .height
            .div_ceil(ROWS);
        let offset = usize::from(plane - 1) * count;
        let Some(strips) = upload.gray.get(offset..offset + count) else {
            return 1;
        };
        u32::from(!StagedPlane::paint_rows(
            strips,
            if upload.absolute {
                upload.status.get()
            } else {
                None
            },
            dest,
            y.into(),
            rows.into(),
        ))
    }
    unsafe extern "C" fn feed(ctx: *mut c_void, scratch: *mut u8, y: u16, rows: u16) -> u32 {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let upload = &*ctx.cast::<Self>();
        if !StagedPlane::paint_rows(
            &upload.plane.strips,
            upload.status.get(),
            scratch,
            y.into(),
            rows.into(),
        ) {
            return 1;
        }
        if upload.inverted {
            for byte in
                slice::from_raw_parts_mut(scratch, usize::from(rows) * panel_geometry.stride)
            {
                *byte = !*byte;
            }
        }
        0
    }
}

// PackBits keeps solid margins and repeated rows inexpensive. A dense strip stays raw.
struct GrayStrip {
    bytes: Allocation,
    delta: bool,
}

fn pack_strip(raw: &[u8], delta: bool, mut put: impl FnMut(u8)) {
    let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
    let byte = |i| {
        if delta && i >= panel_geometry.stride {
            raw[i] ^ raw[i - panel_geometry.stride]
        } else {
            raw[i]
        }
    };
    let mut pos = 0;
    while pos < raw.len() {
        let end = (pos + 128).min(raw.len());
        let first = byte(pos);
        let run = (pos + 1..end).take_while(|&i| byte(i) == first).count() + 1;
        if run >= 3 {
            put((257 - run) as u8);
            put(first);
            pos += run;
        } else {
            let start = pos;
            pos += run;
            while pos < end {
                if pos + 2 < raw.len() && byte(pos) == byte(pos + 1) && byte(pos) == byte(pos + 2) {
                    break;
                }
                pos += 1;
            }
            put((pos - start - 1) as u8);
            for i in start..pos {
                put(byte(i));
            }
        }
    }
}

impl GrayStrip {
    fn save(resources: &'static abi::Resources, raw: &[u8]) -> Option<Self> {
        let mut plain = 0;
        let mut delta = 0;
        pack_strip(raw, false, |_| plain += 1);
        pack_strip(raw, true, |_| delta += 1);
        let len = raw.len().min(plain).min(delta);
        let bytes = Allocation::allocate(resources, abi::MEMORY_DEFAULT, len)?;
        let out = unsafe { slice::from_raw_parts_mut(bytes.as_ptr(), len) };
        if len == raw.len() {
            out.copy_from_slice(raw);
        } else {
            let mut cursor = out.iter_mut();
            pack_strip(raw, delta < plain, |v| *cursor.next().unwrap() = v);
        }
        Some(Self {
            bytes,
            delta: delta < plain && len != raw.len(),
        })
    }

    // A clipped consumer can start inside an XOR-coded band. Rebuild its preceding rows locally.
    #[inline(never)]
    fn restore_range(&self, out: &mut [u8], first: usize, height: usize) {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let input = unsafe { slice::from_raw_parts(self.bytes.as_ptr(), self.bytes.len()) };
        let start = first * panel_geometry.stride;
        if input.len() == height * panel_geometry.stride {
            out.copy_from_slice(&input[start..start + out.len()]);
            return;
        }
        let mut row = [0u8; if cfg!(feature = "ssd1677-resident") {
            100
        } else {
            99
        }];
        let mut pos = 0;
        let mut stream = input.iter().copied();
        while let Some(opcode) = stream.next() {
            let repeated = opcode > 127;
            let count = if repeated {
                257 - usize::from(opcode)
            } else {
                usize::from(opcode) + 1
            };
            let value = if repeated { stream.next().unwrap() } else { 0 };
            for _ in 0..count {
                let mut byte = if repeated {
                    value
                } else {
                    stream.next().unwrap()
                };
                if self.delta {
                    let previous = &mut row[pos % panel_geometry.stride];
                    byte ^= *previous;
                    *previous = byte;
                }
                if pos >= start {
                    out[pos - start] = byte;
                }
                pos += 1;
                if pos == start + out.len() {
                    return;
                }
            }
        }
    }

    fn restore(&self, out: &mut [u8]) {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let bytes = unsafe { slice::from_raw_parts(self.bytes.as_ptr(), self.bytes.len()) };
        if out.len() == bytes.len() {
            out.copy_from_slice(bytes);
            return;
        }
        let mut data = bytes;
        let mut pos = 0;
        while let Some((&opcode, rest)) = data.split_first() {
            if opcode <= 127 {
                let len = usize::from(opcode) + 1;
                out[pos..pos + len].copy_from_slice(&rest[..len]);
                pos += len;
                data = &rest[len..];
            } else {
                let len = 257 - usize::from(opcode);
                out[pos..pos + len].fill(rest[0]);
                pos += len;
                data = &rest[1..];
            }
        }
        if self.delta {
            for i in panel_geometry.stride..out.len() {
                out[i] ^= out[i - panel_geometry.stride];
            }
        }
    }
}
struct StagedTurn<'a, 'b, P, C> {
    call: &'a Call<'b, P, C>,
    plane: &'a StagedPlane,
    gray: &'a [GrayStrip],
}

impl<P: physical::Physical, C: Context> Renderer for StagedTurn<'_, '_, P, C> {
    fn query(&self, q: Query) -> u32 {
        if matches!(q, Query::ImagesNeedDecode) {
            return 0;
        }
        self.call.query(q)
    }
    fn execute(&self, cmd: Command) -> u32 {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        match cmd {
            Command::StoreBw => 1,
            Command::RestoreBw => self
                .call
                .replay
                .physical
                .operation(&physical::Op::new(physical::Kind::Cleanup)),
            Command::BorrowScratch => 1,
            Command::StripBegin { .. }
            | Command::StripEnd
            | Command::Clear(_)
            | Command::Page
            | Command::Images
            | Command::Status => 0,
            Command::WritePlane {
                plane: mode,
                y,
                rows,
                ..
            } => {
                let mut op = physical::Op::new(physical::Kind::WritePlane);
                op.mode = plane(mode);
                op.y = y;
                op.rows = rows;
                let index = (usize::from(plane(mode)) - 1) * panel_geometry.height.div_ceil(ROWS)
                    + usize::from(y) / ROWS;
                let dest = unsafe {
                    slice::from_raw_parts_mut(
                        self.plane.scratch.as_ptr(),
                        usize::from(rows) * panel_geometry.stride,
                    )
                };
                self.gray[index].restore(dest);
                op.buffer = dest.as_mut_ptr();
                self.call.replay.physical.operation(&op)
            }
            _ => self.call.execute(cmd),
        }
    }
}

#[inline(never)]
fn prepare_staged_pixels<P: physical::Physical, C: Context>(
    call: &Call<'_, P, C>,
    plane: &mut StagedPlane,
) -> Option<alloc::vec::Vec<GrayStrip>> {
    let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
    let context = call.replay.context;
    let geometry = call.frame.owner.frame.page();
    let highlights = context.freeze_highlights()?;
    let dither = !context.has_images();
    let absolute = render::absolute_image_planes(call, context.has_images());
    let compose = |plane: &mut StagedPlane, mode, cache| unsafe {
        plane.compose(
            call.resources,
            call.frame.arena,
            geometry.font,
            geometry.left,
            geometry.top,
            mode,
            mode != 0 && !context.text_aa() && !absolute,
            mode != 0 && absolute,
            dither,
            cache,
            &highlights,
        )
    };
    plane.strips = compose(plane, 0, !geometry.replay_without_cache)?;
    let mut gray = alloc::vec::Vec::new();
    if !geometry.inverted && (context.text_aa() || context.has_images()) {
        gray.try_reserve_exact(2 * panel_geometry.height.div_ceil(ROWS))
            .ok()?;
        for pass in [1, 2] {
            gray.extend(compose(plane, pass, false)?);
        }
    }
    Some(gray)
}

#[inline(never)]
pub(super) fn stage_plane<P: physical::Physical, C: Context>(
    call: &Call<'_, P, C>,
) -> Option<bool> {
    let mut sample = call.replay.context.freeze_status()?;
    let mut plane = StagedPlane::new(call.resources)?;
    let gray = prepare_staged_pixels(call, &mut plane)?;
    submit_staged_pixels(call, &plane, &gray, &mut sample)
}

#[inline(never)]
fn submit_staged_pixels<P: physical::Physical, C: Context>(
    call: &Call<'_, P, C>,
    plane: &StagedPlane,
    gray: &[GrayStrip],
    sample: &mut C::BandStatus,
) -> Option<bool> {
    let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
    let geometry = call.frame.owner.frame.page();
    let context = call.replay.context;
    let fingerprints = if context.has_images() {
        let places = Placement::read_page(call.frame.arena, geometry.left, geometry.top).ok()?;
        history::Fingerprints::collect(places.len(), |i| match places[i].cached_fingerprint() {
            Err(LoadError::Unavailable) => Ok(0),
            result => result,
        })
        .ok()?
    } else {
        history::Fingerprints::Empty
    };
    let dither = !context.has_images();
    let font_identity = context.font_identity()?;
    let mut status = Status::new(
        call.resources,
        geometry.status_top.try_into().ok()?,
        usize::MAX,
    )?;
    if !context.prepare_status(sample, &mut status.target) {
        return None;
    }
    let (_, stride, first, end) = status.region();
    status.black = Some(Allocation::allocate(
        call.resources,
        abi::MEMORY_DEFAULT,
        (stride * (end - first)).max(1),
    )?);
    let turn = StagedTurn { call, plane, gray };
    let upload = StagedUpload {
        plane,
        gray,
        absolute: render::absolute_image_planes(call, call.replay.context.has_images()),
        status: Cell::new(None),
        inverted: geometry.inverted,
    };
    let mut source = DisplayPlaneSource {
        source: DisplaySource {
            struct_size: core::mem::size_of::<DisplayPlaneSource>() as u32,
            ctx: ptr::from_ref(&upload).cast_mut().cast(),
            scratch: turn.plane.scratch.as_ptr(),
            capacity: (panel_geometry.stride * ROWS) as u32,
            rows: ROWS as u16,
            width: panel_geometry.width as u16,
            paint: Some(StagedUpload::feed),
        },
        paint_plane: Some(StagedUpload::feed_plane),
    };
    if !call.replay.physical.source(&mut source.source) {
        return None;
    }
    context.sample(sample);
    unsafe {
        let generation = turn.plane.generation;
        status.freeze(context, sample);
        context.remember_status(
            sample,
            status.orientation,
            font_identity,
            xp_core::crc32_extend(generation, &status.fingerprint().to_le_bytes()),
            Some(super::super::ImageReceipt {
                staged: true,
                fingerprint: fingerprints.single(),
                dither,
                mixed: context.elements() > 1,
            }),
        );
    }
    upload.status.set(Some(&status));
    render::render_resident(&turn, geometry.inverted);
    let completed = call.replay.physical.source(ptr::null_mut());
    if completed {
        history::publish_peer(context.painted_peer(sample));
        history::publish(xp_core::crc32(call.frame.arena), fingerprints);
    }
    Some(completed)
}

pub(in crate::app::epub) struct FrozenPage {
    pub(in crate::app::epub) references: core::sync::atomic::AtomicU32,
    layout: u32,
    origin: [i16; 2],
    font: i32,
    orientation: u8,
    shared_body: bool,
    pixels: FrozenPixels,
}

enum FrozenPixels {
    Bands(FrozenBands),
    Staged {
        strips: alloc::vec::Vec<GrayStrip>,
        status: Status,
    },
}

pub(in crate::app::epub) struct FrozenBands {
    body: Option<gray::OwnedGlyphs>,
    highlights: super::super::Highlights,
    images: alloc::vec::Vec<ResidentImage>,
    dither: bool,
    status: Status,
    target: crate::page_render::direct::Target,
}

impl FrozenPage {
    pub(in crate::app::epub) fn toolbar_image_state(&self) -> u32 {
        let FrozenPixels::Bands(bands) = &self.pixels else {
            return 0;
        };
        // The page receipt already validates each healthy illustration. Record which positions painted a placeholder.
        bands
            .images
            .iter()
            .enumerate()
            .fold(0, |state, (index, image)| {
                if image.is_placeholder() {
                    (state ^ (index as u32 + 1)).wrapping_mul(16_777_619)
                } else {
                    state
                }
            })
    }

    #[inline(never)]
    pub(in crate::app::epub) unsafe fn prepare(
        resources: &'static abi::Resources,
        bytes: &[u8],
        receipt: super::super::PageReceipt,
        sample: &crate::app::epub::render::BandStatus,
        overlay: bool,
    ) -> Option<alloc::boxed::Box<Self>> {
        if let Some(image) = receipt.images.filter(|image| image.staged) {
            if !Self::current_orientation(receipt.display.orientation()) {
                return None;
            }
            return Self::prepare_staged(resources, bytes, &receipt, sample, image);
        }
        Self::prepare_bands(resources, bytes, &receipt, sample, overlay)
    }

    #[inline(never)]
    unsafe fn current_orientation(orientation: u8) -> bool {
        gray::snapshot().is_some_and(|t| {
            t.glyphs.orientation == orientation && t.glyphs.plane == 0 && t.glyphs.strip == 0
        })
    }

    #[inline(never)]
    unsafe fn prepare_staged(
        resources: &'static abi::Resources,
        bytes: &[u8],
        receipt: &super::super::PageReceipt,
        sample: &crate::app::epub::render::BandStatus,
        image: super::super::ImageReceipt,
    ) -> Option<alloc::boxed::Box<Self>> {
        let mut plane = StagedPlane::new(resources)?;
        plane.strips = plane.compose(
            resources,
            bytes,
            receipt.font,
            receipt.left.into(),
            receipt.top.into(),
            0,
            false,
            false,
            image.dither,
            false,
            &sample.highlights,
        )?;
        let status = Self::staged_status(resources, receipt, sample, plane.generation)?;
        crate::app::stable_owner::allocate(|out: *mut Self| {
            out.write(Self {
                references: 1.into(),
                layout: receipt.source_crc,
                origin: [receipt.left, receipt.top],
                font: receipt.font,
                orientation: receipt.display.orientation(),
                shared_body: !image.dither && sample.highlights.0.is_empty(),
                pixels: FrozenPixels::Staged {
                    strips: plane.strips,
                    status,
                },
            });
        })
    }

    #[inline(never)]
    unsafe fn staged_status(
        resources: &'static abi::Resources,
        receipt: &super::super::PageReceipt,
        sample: &crate::app::epub::render::BandStatus,
        generation: u32,
    ) -> Option<Status> {
        let mut status = Status::new(resources, receipt.status_top.try_into().ok()?, usize::MAX)?;
        let (_, stride, first, end) = status.region();
        status.black = Some(Allocation::allocate(
            resources,
            abi::MEMORY_DEFAULT,
            (stride * (end - first)).max(1),
        )?);
        let painter = sample.painter(&mut status.target)?;
        status.capture(|target| {
            if let Some(painter) = &painter {
                painter.paint(&sample.facts, &target.glyphs);
            }
        });
        if xp_core::crc32_extend(generation, &status.fingerprint().to_le_bytes())
            != receipt.status_crc
        {
            return None;
        }
        Some(status)
    }

    #[inline(never)]
    unsafe fn prepare_bands(
        resources: &'static abi::Resources,
        bytes: &[u8],
        receipt: &super::super::PageReceipt,
        sample: &crate::app::epub::render::BandStatus,
        overlay: bool,
    ) -> Option<alloc::boxed::Box<Self>> {
        let mut target = gray::snapshot()?;
        if target.glyphs.orientation != receipt.display.orientation()
            || target.glyphs.plane != 0
            || target.glyphs.strip != 0
        {
            return None;
        }
        let mut images = alloc::vec::Vec::new();
        if let Some(saved) = receipt.images {
            let places =
                Placement::read_page(bytes, receipt.left.into(), receipt.top.into()).ok()?;
            images = ResidentImage::load_for_page(
                &places,
                receipt.source_crc,
                saved.dither,
                overlay,
                Some(saved.fingerprint),
            )
            .ok()?;
        }
        let mut status = Status::new(resources, receipt.status_top.try_into().ok()?, usize::MAX)?;
        let painter = sample.painter(&mut status.target)?;
        let lease = crate::font_runtime::FontReadLease::acquire(target.fonts)?;

        let body = if receipt.images.is_none_or(|image| image.mixed) {
            Some(gray::OwnedGlyphs::prepare(
                resources,
                bytes,
                receipt.font,
                receipt.left.into(),
                receipt.top.into(),
                target.fonts,
                images.len(),
            )?)
        } else {
            None
        };
        let bottom = images
            .iter()
            .map(|image| image.bottom)
            .max()
            .unwrap_or(0)
            .max(body.as_ref().map_or(0, gray::OwnedGlyphs::bottom));
        if bottom.max(sample.highlights.bottom()) > receipt.status_top.into() {
            let (_, stride, first, end) = status.region();
            status.black = Some(Allocation::allocate(
                resources,
                abi::MEMORY_DEFAULT,
                (stride * (end - first)).max(1),
            )?);
        }
        status.capture(|target| {
            if let Some(painter) = &painter {
                painter.paint(&sample.facts, &target.glyphs);
            }
        });
        if status.fingerprint() != receipt.status_crc {
            return None;
        }
        drop(lease);
        target.fonts = ptr::null();
        target.native = ptr::null_mut();
        target.glyphs.buffer = ptr::null_mut();
        target.glyphs.strip = 1;
        let highlights = sample.highlights.copy()?;
        crate::app::stable_owner::allocate(|out: *mut Self| {
            out.write(Self {
                references: 1.into(),
                layout: receipt.source_crc,
                origin: [receipt.left, receipt.top],
                font: receipt.font,
                orientation: receipt.display.orientation(),
                shared_body: !receipt.images.is_some_and(|image| image.dither),
                pixels: FrozenPixels::Bands(FrozenBands {
                    highlights,
                    body,
                    images,
                    dither: receipt.images.is_some_and(|image| image.dither),
                    status,
                    target,
                }),
            });
        })
    }

    pub(in crate::app::epub) unsafe fn paint(
        &self,
        buffer: *mut u8,
        first: u16,
        rows: u16,
    ) -> bool {
        match &self.pixels {
            FrozenPixels::Bands(bands) => bands.paint(buffer, first, rows),
            FrozenPixels::Staged { strips, status } => {
                StagedPlane::paint_rows(strips, Some(status), buffer, first.into(), rows.into())
            }
        }
    }
}
impl FrozenBands {
    unsafe fn paint(&self, buffer: *mut u8, first: u16, rows: u16) -> bool {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let target = crate::page_render::direct::Target {
            glyphs: xp_core::glyph::GlyphTarget {
                buffer,
                buffer_len: u32::from(rows) * panel_geometry.stride as u32,
                origin_y: first.into(),
                rows: rows.into(),
                ..self.target.glyphs
            },
            ..self.target
        };
        let t = &target.glyphs;
        if buffer.is_null() || !t.valid() {
            return false;
        }
        buffer.write_bytes(255, t.buffer_len as usize);
        self.highlights.paint(t);
        if !self.paint_body(&target) {
            return false;
        }
        self.status.overlay(
            slice::from_raw_parts_mut(buffer, usize::from(rows) * panel_geometry.stride),
            first.into(),
            rows.into(),
        );
        true
    }

    unsafe fn paint_body(&self, target: &crate::page_render::direct::Target) -> bool {
        let t = &target.glyphs;
        match &self.body {
            Some(body) if self.images.is_empty() => body.paint(t),
            Some(body) => {
                if !body.paint_images(&target, self.images.len(), |i| {
                    self.images[i].paint(target, self.dither)
                }) {
                    return false;
                }
            }
            None => {
                for image in &self.images {
                    image.paint(&target, self.dither);
                }
            }
        }
        true
    }
}

pub(in crate::app::epub) struct SharedBody(core::ptr::NonNull<FrozenPage>);

impl SharedBody {
    pub(in crate::app::epub) unsafe fn borrow(
        bytes: &[u8],
        font: i32,
        x: i32,
        y: i32,
        orientation: u8,
        header: bool,
    ) -> Option<Self> {
        #[cfg(any(not(target_os = "none"), feature = "app-test"))]
        {
            let _ = (bytes, font, x, y, orientation, header);
            None
        }
        #[cfg(all(target_os = "none", not(feature = "app-test")))]
        {
            extern "C" {
                fn xp_native_borrow_reader_page(owner: *const c_void) -> *mut c_void;
            }
            let owned = Self(core::ptr::NonNull::new(
                xp_native_borrow_reader_page(ptr::null()).cast(),
            )?);
            let page = owned.0.as_ref();
            (page.layout == xp_core::crc32(bytes)
                && page.font == font
                && page.shared_body
                && page.orientation == orientation
                && page.origin.map(i32::from) == [x, y]
                && !(header && matches!(page.pixels, FrozenPixels::Staged { .. })))
            .then_some(owned)
        }
    }

    pub(in crate::app::epub) unsafe fn paint(
        &self,
        target: &crate::page_render::direct::Target,
    ) -> bool {
        match &self.0.as_ref().pixels {
            FrozenPixels::Bands(bands) => bands.paint_body(target),
            FrozenPixels::Staged { strips, .. } => StagedPlane::paint_rows(
                strips,
                None,
                target.glyphs.buffer,
                target.glyphs.origin_y as usize,
                target.glyphs.rows as usize,
            ),
        }
    }
}

impl Drop for SharedBody {
    fn drop(&mut self) {
        #[cfg(all(target_os = "none", not(feature = "app-test")))]
        unsafe {
            crate::app::epub::render::xp_epub_release_page(self.0.as_ptr())
        };
    }
}

#[cfg(not(feature = "app-test"))]
#[path = "xtc_status.rs"]
mod xtc_status;
