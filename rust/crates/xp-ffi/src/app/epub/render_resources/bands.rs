//! One resident UC8253 presentation, borrowed by the SDK until synchronous detach.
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
    paired: bool,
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
        scratch: *mut u8,
        paired: bool,
    ) -> Option<*mut crate::page_render::direct::Target> {
        let call = turn.call;
        let mut target = unsafe { gray::snapshot()? };
        let owner = target.fonts;
        if owner != unsafe { call.resources.font_owner.get() }.cast() {
            return None;
        }
        let t = &mut target.glyphs;
        let orientation = t.orientation;
        let (width, height) = if orientation & 1 == 0 {
            (HEIGHT, WIDTH)
        } else {
            (WIDTH, HEIGHT)
        };
        let top = usize::try_from(call.frame.owner.frame.page.get().status_top)
            .ok()?
            .min(height);
        let rows = height - top;
        let logical_stride = width / 8;
        let logical_bytes = rows * logical_stride;
        if logical_bytes > BYTES {
            return None;
        }
        let (left, right, first, end) = match orientation {
            0 => (top, WIDTH, 0, HEIGHT),
            1 => (0, WIDTH, 0, rows),
            2 => (0, rows, 0, HEIGHT),
            _ => (0, WIDTH, top, HEIGHT),
        };
        let left = left / 8;
        let stride = right.div_ceil(8) - left;
        let bytes = stride * (end - first);
        if bytes > BYTES {
            return None;
        }
        // The native mask is empty until the logical footer has been painted.
        let layer_bytes = bytes.max(core::mem::size_of::<crate::page_render::direct::Target>());
        let mask_bytes = layer_bytes + if paired { bytes } else { 0 };
        let mask = Allocation::allocate(call.resources, abi::MEMORY_DEFAULT, mask_bytes)?;
        unsafe {
            if paired {
                let status = turn.status.borrow();
                let old = status.as_ref()?;
                if old.orientation != orientation || old.region() != (left, stride, first, end) {
                    return None;
                }
                // Preserve the white-background result past the temporary target at the front.
                ptr::copy_nonoverlapping(
                    old.mask.as_ptr(),
                    mask.as_ptr().add(mask.len() - bytes),
                    bytes,
                );
            }
            scratch.write_bytes(if paired { 0 } else { 255 }, logical_bytes);
        }
        t.buffer = scratch;
        t.buffer_len = logical_bytes as u32;
        t.width = width as i32;
        t.height = height as i32;
        t.stride = logical_stride as i32;
        t.origin_y = top as i32;
        t.rows = rows as i32;
        t.orientation = 3;
        t.strip = 1;
        let ptr = mask.as_ptr().cast::<crate::page_render::direct::Target>();
        unsafe { ptr.write(target) };
        turn.status.replace(Some(Self {
            mask,
            orientation,
            paired,
            left: left as u8,
            stride: stride as u8,
            first: first as u16,
            end: end as u16,
        }));
        Some(ptr)
    }

    #[inline(never)]
    unsafe fn finish(&self) -> u32 {
        let (stamp, logical, stride, top) = {
            let target = &*self
                .mask
                .as_ptr()
                .cast::<crate::page_render::direct::Target>();
            let t = &target.glyphs;
            (
                (*(*target.fonts).registry.generation).load(core::sync::atomic::Ordering::Acquire),
                slice::from_raw_parts(t.buffer, t.buffer_len as usize),
                t.stride as usize,
                t.origin_y as usize,
            )
        };
        let (_, row_bytes, first, end) = self.region();
        self.mask
            .as_ptr()
            .write_bytes(if self.paired { 0 } else { 255 }, row_bytes * (end - first));
        self.pack(logical, self.orientation, stride, top);
        stamp
    }

    fn pack(&self, logical: &[u8], orientation: u8, logical_stride: usize, top: usize) {
        let (left, row_bytes, first, end) = self.region();
        let native =
            unsafe { slice::from_raw_parts_mut(self.mask.as_ptr(), row_bytes * (end - first)) };
        for (index, &byte) in logical.iter().enumerate() {
            let bits = if self.paired { byte } else { !byte };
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
                if self.paired {
                    *dst |= bit
                } else {
                    *dst &= !bit
                }
            }
        }
    }
    fn overlay(&self, band: &mut [u8], y: usize, rows: usize) {
        let (left, row_bytes, first, end) = self.region();
        for row in first.max(y)..end.min(y + rows) {
            let offset = (row - y) * STRIDE + left;
            let mask = unsafe {
                slice::from_raw_parts(self.mask.as_ptr().add((row - first) * row_bytes), row_bytes)
            };
            let pixels = &mut band[offset..offset + row_bytes];
            if self.paired {
                let white = unsafe {
                    slice::from_raw_parts(
                        self.mask
                            .as_ptr()
                            .add(self.mask.len() - row_bytes * (end - row)),
                        row_bytes,
                    )
                };
                for ((dst, w), k) in pixels.iter_mut().zip(white).zip(mask) {
                    *dst = (*dst & w) | k;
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
    refusal: Cell<Refusal>,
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
    let geometry = call.frame.owner.frame.page.get();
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
                let page = &call.frame.owner.frame.page;
                page.set(PageGeometry {
                    placeholder_sent: true,
                    ..page.get()
                });
                call.gray.take();
                call.frame.owner.frame.scratch.release();
            }
            Placement::decode_missing(&placements).map_err(Refusal::from)?;
            match load() {
                Ok(images) => images,
                Err(error) => {
                    let page = &call.frame.owner.frame.page;
                    page.set(PageGeometry {
                        replay_without_cache: true,
                        ..page.get()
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
    // Title lookup can reach the SDK's SD error formatter while this state is live.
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
                refusal: Cell::new(Refusal::StatusSample),
            });
        })
    }
    .ok_or(if matches!(body, Body::Text) {
        Refusal::PlanAllocation
    } else {
        Refusal::ImageAllocation
    })?;
    if let Err(reason) = turn.prepare() {
        call.gray.take();
        call.frame.owner.frame.scratch.release();
        return Err(reason);
    }
    if matches!(body, Body::Placeholder(_)) {
        turn.execute(Command::Display(xp_ui::scene::Refresh::Fast));
    } else {
        render::render_resident(&*turn);
    }
    Ok(call.replay.physical.source(ptr::null_mut()))
}

#[cold]
fn source_lost() -> ! {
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
    if turn.mirrored.get() != 0 && !turn.raster(scratch, y, rows) {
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
    fn prepare(&self) -> Result<(), Refusal> {
        let call = self.call;
        let (mirror, len) = call.replay.physical.framebuffer();
        if len != MIRROR_BYTES || mirror.is_null() {
            return Err(Refusal::Mirror);
        }
        self.mirror.set(mirror);
        if call
            .replay
            .context
            .with_status_painter(true, |paint_status| {
                match self.prepare_status(paint_status) {
                    Ok(()) => true,
                    Err(reason) => {
                        self.refusal.set(reason);
                        false
                    }
                }
            })
        {
            Ok(())
        } else {
            Err(self.refusal.get())
        }
    }

    fn prepare_status(&self, paint_status: &StatusPainter<'_>) -> Result<(), Refusal> {
        let call = self.call;
        if !call
            .frame
            .allocate(call.resources, PlaneBuffer::Scratch, BYTES)
        {
            return Err(Refusal::Scratch);
        }
        let scratch = call.frame.buffer(PlaneBuffer::Scratch);
        let stamp = self.capture_status(scratch, paint_status, false)?;
        match self.attach(scratch, stamp) {
            Err(Refusal::FooterOverlap) => {
                // Reuse the same status facts. Drop the first plan before another font lookup.
                self.call.gray.take();
                let second = self.capture_status(scratch, paint_status, true)?;
                if second != stamp {
                    return Err(Refusal::Generation);
                }
                self.attach(scratch, second)
            }
            result => result,
        }
    }

    #[inline(always)]
    fn capture_status(
        &self,
        scratch: *mut u8,
        paint_status: &StatusPainter<'_>,
        paired: bool,
    ) -> Result<u32, Refusal> {
        let target = Status::prepare_target(self, scratch, paired).ok_or(Refusal::StatusTarget)?;
        if !paint_status(unsafe { &mut *target }) {
            return Err(Refusal::StatusPaint);
        }
        Ok(unsafe { self.status.borrow().as_ref().unwrap().finish() })
    }
    unsafe fn raster(&self, scratch: *mut u8, y: u16, rows: u16) -> bool {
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
        if ok {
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
        if !self.status.borrow().as_ref().unwrap().paired
            && bottom > call.frame.owner.frame.page.get().status_top
        {
            return Err(Refusal::FooterOverlap);
        }
        // Keep the first pixel band ready before any command can reach the panel.
        if !unsafe { self.raster(scratch, 480, 48) } {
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
