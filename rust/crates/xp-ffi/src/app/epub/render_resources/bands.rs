//! One resident UC8253 presentation, borrowed by the SDK until synchronous detach.
extern crate alloc;
use super::*;
use crate::{
    app::resources::Buffer as Allocation, display_source::DisplaySource, page_render::gray,
};
use core::{
    cell::{Cell, RefCell, UnsafeCell},
    ffi::c_void,
    mem::MaybeUninit,
    ptr, slice,
};

use crate::page_render::images::resident::{LoadError, Placement, ResidentImage};

const WIDTH: usize = 792;
const HEIGHT: usize = 528;
const STRIDE: usize = WIDTH / 8;
const ROWS: usize = 80;
pub(super) const MIRROR_BYTES: usize = STRIDE * HEIGHT;
const BYTES: usize = ROWS * STRIDE;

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
        if target.fonts != unsafe { resources.font_owner.get() }.cast() {
            return None;
        }
        let t = &mut target.glyphs;
        let orientation = t.orientation;
        let (width, height) = if orientation & 1 == 0 {
            (HEIGHT, WIDTH)
        } else {
            (WIDTH, HEIGHT)
        };
        let top = top.min(height);
        let bottom = bottom.min(height);
        let rows = bottom.checked_sub(top)?;
        let logical_stride = width / 8;
        let logical_bytes = rows * logical_stride;
        if logical_bytes > BYTES {
            return None;
        }
        let (left, right, first, end) = match orientation {
            0 => (top, bottom, 0, HEIGHT),
            1 => (0, WIDTH, height - bottom, height - top),
            2 => (WIDTH - bottom, WIDTH - top, 0, HEIGHT),
            _ => (0, WIDTH, top, bottom),
        };
        let left = left / 8;
        let stride = right.div_ceil(8) - left;
        let bytes = stride * (end - first);
        if bytes > BYTES {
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
                    0 => (y, HEIGHT - 1 - x),
                    1 => (WIDTH - 1 - x, HEIGHT - 1 - y),
                    2 => (WIDTH - 1 - y, x),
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
        let (left, row_bytes, first, end) = self.region();
        for row in first.max(y)..end.min(y + rows) {
            let offset = (row - y) * STRIDE + left;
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

struct BandTurn<'a, 'b, P, C> {
    call: &'a Call<'b, P, C>,
    body: Body<'a>,
    dither: bool,
    mixed: bool,
    source: UnsafeCell<MaybeUninit<DisplaySource>>,
    status: RefCell<Option<Status>>,
    fonts: RefCell<Option<crate::font_runtime::PresentationFonts>>,
    mirrored: Cell<usize>,
    mirror: Cell<*mut u8>,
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
    let geometry = call.frame.owner.frame.page();
    let placements = Placement::read_page(call.frame.arena, geometry.left, geometry.top)
        .map_err(Refusal::from)?;
    let load = || ResidentImage::load_page(&placements, MIRROR_BYTES * 2);
    let images = match load() {
        Ok(images) => images,
        Err(LoadError::Allocation) => return Err(Refusal::ImageAllocation),
        Err(LoadError::Unavailable) => {
            if !call.replay.context.images_need_decode() {
                return Err(Refusal::Images);
            }
            if call.replay.context.has_images() {
                if !present(call, Body::Placeholder(&placements))? {
                    return Ok(false);
                }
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
    present(call, Body::Pixels(&images))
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
    let turn = unsafe {
        crate::app::stable_owner::allocate(|out: *mut BandTurn<'_, '_, P, C>| {
            out.write(BandTurn {
                call,
                body,
                mixed: !matches!(body, Body::Text) && call.replay.context.elements() > 1,
                dither: matches!(body, Body::Pixels(_)) && !call.replay.context.has_images(),
                source: UnsafeCell::new(MaybeUninit::uninit()),
                status: RefCell::new(None),
                fonts: RefCell::new(None),
                mirrored: Cell::new(0),
                mirror: Cell::new(ptr::null_mut()),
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
    drop(sample);
    if matches!(body, Body::Placeholder(_)) {
        turn.execute(Command::Display(xp_ui::scene::Refresh::Fast));
    } else {
        render::render_resident(&*turn);
    }
    Ok(call.replay.physical.source(ptr::null_mut()))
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
    let turn = &*ctx.cast::<BandTurn<'_, '_, P, C>>();
    let y0 = usize::from(y);
    let count = usize::from(rows);
    if turn.mirrored.get() != 0 && !turn.raster(scratch, y, rows, true) {
        source_lost();
    }
    if HEIGHT - y0 - count == turn.mirrored.get() {
        ptr::copy_nonoverlapping(scratch, turn.mirror.get().add(y0 * STRIDE), count * STRIDE);
        turn.mirrored.set(HEIGHT - y0);
    }
    0
}

impl<P: physical::Physical, C: Context> BandTurn<'_, '_, P, C> {
    #[inline(never)]
    fn prepare(&self, sample: &mut C::BandStatus) -> Result<(), Refusal> {
        let call = self.call;
        let (mirror, len) = call.replay.physical.framebuffer();
        if len != MIRROR_BYTES || mirror.is_null() {
            return Err(Refusal::Mirror);
        }
        self.mirror.set(mirror);
        if !call
            .frame
            .allocate(call.resources, PlaneBuffer::Scratch, BYTES)
        {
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
        self.attach(scratch, stamp)?;
        context.sample(sample);
        let mut status = self.status.borrow_mut();
        let status = status.as_mut().unwrap();
        unsafe {
            status.freeze(context, sample);
            if !matches!(self.body, Body::Placeholder(_)) {
                let images = match self.body {
                    Body::Pixels(images) => Some(super::super::ImageReceipt {
                        generation: ResidentImage::generation(images),
                        dither: self.dither,
                        mixed: self.mixed,
                    }),
                    _ => None,
                };
                context.remember_status(
                    sample,
                    status.orientation,
                    super::super::font_identity(status.target.fonts),
                    status.fingerprint(),
                    images,
                );
            }
            status.overlay(slice::from_raw_parts_mut(scratch, 48 * STRIDE), 480, 48);
        }
        Ok(())
    }
    unsafe fn raster(&self, scratch: *mut u8, y: u16, rows: u16, with_status: bool) -> bool {
        let p = self.call.replay.physical;
        let mode = p.query(physical::Query::Mode);
        p.operation(&physical::Op::new(physical::Kind::Mode));
        let mut begin = physical::Op::new(physical::Kind::StripBegin);
        begin.y = y;
        begin.rows = rows;
        begin.buffer = scratch;
        p.operation(&begin);
        let length = usize::from(rows) * STRIDE;
        scratch.write_bytes(255, length);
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
        if matches!(self.body, Body::Text) {
            return self
                .call
                .gray
                .borrow_mut()
                .as_mut()
                .is_some_and(|plan| plan.replay());
        }
        let Some(target) = gray::snapshot() else {
            return false;
        };
        let count = match self.body {
            Body::Pixels(images) => images.len(),
            Body::Placeholder(placements) => placements.len(),
            Body::Text => unreachable!(),
        };
        let paint = |i: usize| match self.body {
            Body::Pixels(images) => images[i].paint(&target, self.dither),
            Body::Placeholder(placements) => placements[i].placeholder(&target),
            Body::Text => unreachable!(),
        };
        if self.mixed && !images_only {
            self.call
                .gray
                .borrow()
                .as_ref()
                .is_some_and(|plan| plan.replay_images(&target, count, paint))
        } else {
            for i in 0..count {
                paint(i);
            }
            true
        }
    }

    #[inline(never)]
    fn attach(&self, scratch: *mut u8, stamp: u32) -> Result<(), Refusal> {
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
        if bottom > call.frame.owner.frame.page().status_top {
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
        if !unsafe { self.raster(scratch, 480, 48, false) } {
            return Err(Refusal::FirstBand);
        }
        let source = self.source.get().cast::<DisplaySource>();
        unsafe {
            source.write(DisplaySource {
                struct_size: core::mem::size_of::<DisplaySource>() as u32,
                ctx: ptr::from_ref(self).cast_mut().cast(),
                scratch,
                capacity: BYTES as u32,
                rows: ROWS as u16,
                width: WIDTH as u16,
                paint: Some(paint::<P, C>),
            });
        }
        if !call.replay.physical.source(source) {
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
    fn query(&self, q: Query) -> u32 {
        if matches!(q, Query::ImagesNeedDecode) && !matches!(self.body, Body::Text) {
            return 0;
        }
        self.call.query(q)
    }
    fn execute(&self, cmd: Command) -> u32 {
        match cmd {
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

pub(in crate::app::epub) struct FrozenPage {
    body: Option<gray::OwnedGlyphs>,
    images: alloc::vec::Vec<ResidentImage>,
    dither: bool,
    status: Status,
    target: crate::page_render::direct::Target,
}

impl FrozenPage {
    #[inline(never)]
    pub(in crate::app::epub) unsafe fn prepare(
        resources: &'static abi::Resources,
        bytes: &[u8],
        receipt: super::super::PageReceipt,
        sample: &crate::app::epub::render::BandStatus,
    ) -> Option<alloc::boxed::Box<Self>> {
        let mut target = gray::snapshot()?;
        if target.glyphs.orientation != receipt.orientation
            || target.glyphs.plane != 0
            || target.glyphs.strip != 0
            || target.inverted != 0
            || xp_core::crc32(bytes) != receipt.source_crc
        {
            return None;
        }
        let mut images = alloc::vec::Vec::new();
        if let Some(saved) = receipt.images {
            let places =
                Placement::read_page(bytes, receipt.left.into(), receipt.top.into()).ok()?;
            images = ResidentImage::load_page(&places, MIRROR_BYTES * 2).ok()?;
            if ResidentImage::generation(&images) != saved.generation {
                return None;
            }
        }
        let mut status = Status::new(resources, receipt.status_top.try_into().ok()?, usize::MAX)?;
        let painter = sample.painter(&mut status.target)?;
        let lease = crate::font_runtime::FontReadLease::acquire(target.fonts)?;
        if super::super::font_identity(target.fonts) != receipt.font_generation {
            return None;
        }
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
        if bottom > receipt.status_top.into() {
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
        crate::app::stable_owner::allocate(|out: *mut Self| {
            out.write(Self {
                body,
                images,
                dither: receipt.images.is_some_and(|image| image.dither),
                status,
                target,
            });
        })
    }

    pub(in crate::app::epub) unsafe fn paint(
        &mut self,
        buffer: *mut u8,
        first: u16,
        rows: u16,
    ) -> bool {
        let t = &mut self.target.glyphs;
        t.buffer = buffer;
        t.buffer_len = u32::from(rows) * STRIDE as u32;
        t.origin_y = first.into();
        t.rows = rows.into();
        if buffer.is_null() || !t.valid() {
            return false;
        }
        buffer.write_bytes(255, t.buffer_len as usize);
        match &self.body {
            Some(body) if self.images.is_empty() => body.paint(t),
            Some(body) => {
                if !body.paint_images(&self.target, self.images.len(), |i| {
                    self.images[i].paint(&self.target, self.dither)
                }) {
                    return false;
                }
            }
            None => {
                for image in &self.images {
                    image.paint(&self.target, self.dither);
                }
            }
        }
        self.status.overlay(
            slice::from_raw_parts_mut(buffer, usize::from(rows) * STRIDE),
            first.into(),
            rows.into(),
        );
        true
    }
}

#[cfg(not(feature = "app-test"))]
#[path = "xtc_status.rs"]
mod xtc_status;
