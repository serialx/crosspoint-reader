//! Freeze a result page, its header text, footer and optional notice before the commit-time hardware reads.
use super::super::{
    definition_physical::PayloadStorage, definition_view::Drawing as DefinitionDrawing,
};
use super::redraw::{self, Decoration, LookupNotice, Recipe, Rows, Sample};
use super::*;
use crate::app::epub::status_paint::prepared::Alphabet;
use alloc::boxed::Box;
use core::{mem::MaybeUninit, ptr::NonNull};
use xp_core::glyph::Surface;
use xp_ui::{
    dictionary::{definition, view},
    scene::{Command, Rect},
};

#[repr(C)]
#[derive(Clone, Copy)]
struct Style {
    band: Rect,
    inset: i16,
    strip: i16,
    glyph_width: i16,
    glyph_height: i16,
    gap: i16,
    left: u8,
    centered: u8,
    percentage: u8,
    font: i32,
}
extern "C" {
    fn xp_native_definition_band_prepare(
        payload: *const PayloadStorage,
        header: Rect,
        page: i32,
        pages: i32,
        font: i32,
        style: *mut Style,
        body: *mut abi::Text,
    ) -> *mut c_void;
    fn xp_native_definition_band_own_title(frame: *mut c_void) -> bool;
    fn xp_native_definition_band_drop(frame: *mut c_void);
    fn xp_native_definition_band_title(frame: *mut c_void);
    fn xp_native_definition_band_sample(
        frame: *mut c_void,
        percent: *mut u16,
        charging: *mut bool,
        clock: *mut u8,
    );
    fn xp_native_definition_band_battery(frame: *mut c_void, x: i16, percent: u16, charging: bool);
}
struct Native(NonNull<c_void>);
impl Drop for Native {
    fn drop(&mut self) {
        unsafe { xp_native_definition_band_drop(self.0.as_ptr()) };
    }
}
#[repr(C)]
struct InkByte {
    offset: u16,
    bits: u8,
}

// Only the status strip changes after admission. Both backgrounds are allocated before the sample.
struct StripInk {
    left: usize,
    stride: usize,
    top: usize,
    end: usize,
    light: Buffer,
    dark: Buffer,
    ready: bool,
}
impl StripInk {
    fn new(
        resources: &'static abi::Resources,
        style: &Style,
        digits: &Alphabet,
        orientation: u8,
    ) -> Option<Self> {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let height = if orientation & 1 == 0 {
            panel_geometry.width
        } else {
            panel_geometry.height
        } as i32;
        let width = if orientation & 1 == 0 {
            panel_geometry.height
        } else {
            panel_geometry.width
        } as i16;
        let overhang = (digits.tallest_ink().max(i32::from(style.glyph_height))
            - i32::from(style.strip))
        .max(0);
        let top = (i32::from(style.band.y) - overhang).clamp(0, height);
        let end = (i32::from(style.band.y + style.strip) + overhang).clamp(top, height);
        let rect = Rect {
            x: 0,
            y: top as i16,
            w: width,
            h: (end - top) as i16,
        };
        let [left, top, right, end] = super::selection_bands::physical_clip(rect, orientation)?;
        let left = left / 8;
        let stride = right.div_ceil(8) - left;
        let bytes = stride * (end - top);
        if bytes == 0 || bytes > (panel_geometry.stride * ROWS) {
            return None;
        }
        Some(Self {
            left,
            stride,
            top,
            end,
            light: Buffer::allocate(resources, abi::MEMORY_DEFAULT, bytes)?,
            dark: Buffer::allocate(resources, abi::MEMORY_DEFAULT, bytes)?,
            ready: false,
        })
    }
    fn rows(&self, first: usize, rows: usize) -> core::ops::Range<usize> {
        first.max(self.top)..(first + rows).min(self.end)
    }
    unsafe fn copy(&self, buf: *const u8, first: usize, rows: usize, dst: *mut u8) {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        for row in self.rows(first, rows) {
            ptr::copy_nonoverlapping(
                buf.add((row - first) * panel_geometry.stride + self.left),
                dst.add((row - self.top) * self.stride),
                self.stride,
            );
        }
    }
    unsafe fn paint(&self, buf: *mut u8, first: usize, rows: usize) {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        if !self.ready {
            return;
        }
        for row in self.rows(first, rows) {
            for x in 0..self.stride {
                let i = (row - self.top) * self.stride + x;
                let b = &mut *buf.add((row - first) * panel_geometry.stride + self.left + x);
                *b = (*b & *self.light.as_ptr().add(i)) | (!*b & *self.dark.as_ptr().add(i));
            }
        }
    }
}

pub(super) struct Header {
    native: NonNull<c_void>,
    strip: StripInk,
    style: Style,
    title: [Vec<InkByte>; 7],
    digits: Box<Alphabet>,
    percent: u16,
    charging: bool,
    label: [u8; 8],
    clock: [u8; 10],
}
impl Header {
    #[inline(never)]
    unsafe fn allocate(
        native: NonNull<c_void>,
        digits: Box<Alphabet>,
        strip: StripInk,
        style: Style,
    ) -> Option<Box<Self>> {
        // The page recorder needs the render stack while the header remains live.
        crate::app::stable_owner::allocate(|out: *mut Self| {
            out.write(Self {
                native,
                digits,
                strip,
                style,
                title: Default::default(),
                percent: 0,
                charging: false,
                label: [0; 8],
                clock: [0; 10],
            })
        })
    }

    #[inline(never)]
    #[optimize(speed)]
    unsafe fn freeze_title(
        &mut self,
        leaves: &XpEpubLeaves,
        scratch: &Buffer,
        resources: &abi::Resources,
    ) -> Option<()> {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let fonts = resources.font_owner.get().cast();
        let mut title = Overlay::Empty;
        let labels = if crate::font_registry::Owner::bitmap_ui(fonts, self.style.font) {
            title = Overlay::prepare(resources, || {
                xp_native_definition_band_title(self.native.as_ptr());
                Ok(())
            });
            if matches!(title, Overlay::Empty) {
                return None;
            }
            None
        } else {
            let labels = Labels::prepare()?;
            scratch
                .as_ptr()
                .write_bytes(255, panel_geometry.stride * ROWS);
            with_band(leaves, scratch.as_ptr(), 0, ROWS, || {
                xp_native_definition_band_title(self.native.as_ptr())
            });
            Some(labels)
        };
        for (band, ink) in self
            .title
            .iter_mut()
            .take(panel_geometry.height.div_ceil(ROWS))
            .enumerate()
        {
            let first = band * ROWS;
            let rows = ROWS.min(panel_geometry.height - first);
            let len = rows * panel_geometry.stride;
            scratch.as_ptr().write_bytes(255, len);
            if let Some(labels) = &labels {
                labels.next()?;
                with_band(leaves, scratch.as_ptr(), first, rows, || {
                    xp_native_definition_band_title(self.native.as_ptr())
                });
            } else if !title.raster(scratch.as_ptr(), first, rows) {
                return None;
            }
            let b = slice::from_raw_parts(scratch.as_ptr(), len);
            let count = b.iter().filter(|&&v| v != 255).count();
            if count > 8192 / core::mem::size_of::<InkByte>() {
                return None;
            }
            ink.try_reserve_exact(count).ok()?;
            ink.extend(
                b.iter()
                    .enumerate()
                    .filter(|(_, v)| **v != 255)
                    .map(|(i, &bits)| InkByte {
                        offset: i as u16,
                        bits,
                    }),
            );
        }
        labels.map_or(Some(()), |labels| labels.finish())
    }
    pub(super) unsafe fn sample(&mut self, leaves: &XpEpubLeaves, scratch: &Buffer) {
        xp_native_definition_band_sample(
            self.native.as_ptr(),
            &mut self.percent,
            &mut self.charging,
            self.clock.as_mut_ptr(),
        );
        self.raster_sample(leaves, scratch);
    }
    unsafe fn raster_sample(&mut self, leaves: &XpEpubLeaves, scratch: &Buffer) {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let s = xp_ui::reader::status::progress_text(0, 0, f32::from(self.percent), false, true);
        let bytes = s.as_z();
        self.label[..bytes.len()].copy_from_slice(bytes);
        for first in (0..panel_geometry.height).step_by(ROWS) {
            let rows = ROWS.min(panel_geometry.height - first);
            if self.strip.rows(first, rows).is_empty() {
                continue;
            }
            for (background, dst) in [
                (255, self.strip.light.as_ptr()),
                (0, self.strip.dark.as_ptr()),
            ] {
                scratch
                    .as_ptr()
                    .write_bytes(background, rows * panel_geometry.stride);
                with_band(leaves, scratch.as_ptr(), first, rows, || {
                    self.status(scratch.as_ptr(), rows)
                });
                self.strip.copy(scratch.as_ptr(), first, rows, dst);
            }
        }
        self.strip.ready = true;
    }
    pub(super) unsafe fn paint(&self, buf: *mut u8, first: usize, rows: usize) {
        for entry in &self.title[first / ROWS] {
            *buf.add(usize::from(entry.offset)) &= entry.bits;
        }
        self.strip.paint(buf, first, rows);
    }
    unsafe fn status(&self, buf: *mut u8, rows: usize) {
        let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
        let s = &self.style;
        let y = i32::from(s.band.y);
        let left = i32::from(s.band.x + s.inset);
        let right = i32::from(s.band.x + s.band.w - s.inset);
        let width = if s.percentage != 0 {
            self.digits.width(&self.label)
        } else {
            0
        };
        let reserve = i32::from(s.glyph_width)
            + 2
            + if width != 0 {
                width + i32::from(s.gap)
            } else {
                0
            };
        let x = if s.left != 0 { left } else { right - reserve };
        let icon = x + reserve - i32::from(s.glyph_width) - 2;
        xp_native_definition_band_battery(
            self.native.as_ptr(),
            icon as i16,
            self.percent,
            self.charging,
        );
        let target = gray::snapshot()
            .unwrap_or_else(|| crate::app::epub::render_resources::renderer::source_lost());
        let bytes = slice::from_raw_parts_mut(buf, rows * panel_geometry.stride);
        let mut surface = Surface::from_validated(&target.glyphs, bytes);
        if width != 0 {
            let (top, h) = self.digits.ink(&self.label);
            let icon_y = y + i32::from(s.strip - s.glyph_height) / 2;
            self.digits.draw(
                &mut surface,
                x,
                icon_y + (i32::from(s.glyph_height) - h) / 2 - top,
                &self.label,
            );
        }
        if self.clock[0] != 0 {
            let width = self.digits.width(&self.clock);
            let (top, h) = self.digits.ink(&self.clock);
            let x = if s.centered != 0 {
                i32::from(s.band.x) + (i32::from(s.band.w) - width) / 2
            } else if s.left != 0 {
                right - width
            } else {
                left
            };
            self.digits.draw(
                &mut surface,
                x,
                y + (i32::from(s.strip) - h) / 2 - top,
                &self.clock,
            );
        }
    }
}
#[path = "definition_fonts.rs"]
pub(super) mod fonts;

struct PageInput {
    style: Style,
    bytes: abi::Text,
    font: i32,
    x: i32,
    y: i32,
    footer: Command,
}

#[inline(never)]
pub(in crate::app::epub::children) unsafe fn present(
    drawing: &mut DefinitionDrawing<'_>,
) -> Option<()> {
    let leaves = drawing.leaves;
    if leaves.query(Query::UsesBandPath) == 0 || leaves.query(Query::IsBw) == 0 {
        return None;
    }
    let resources = crate::app::app()?.resources;
    let work = drawing.owner.frame.get();
    let (native, page) = prepare_input(drawing.owner, leaves, resources, &mut (*work).commands)?;
    let bytes = page.bytes.bytes()?;
    let owner = resources.font_owner.get().cast();
    if crate::font_sd::control(owner).face(page.font).is_some() {
        fonts::prepare(resources, bytes, page.font)?;
    }
    present_page(drawing, resources, native, &page)
}

#[inline(never)]
unsafe fn prepare_input(
    owner: &super::super::definition_owned::DefinitionSession,
    leaves: &XpEpubLeaves,
    resources: &abi::Resources,
    commands: &mut [Command],
) -> Option<(Native, PageInput)> {
    let work = owner.frame.get();
    let state = (*work).state;
    let mut arena = Arena::new(commands, &mut [], &mut []).ok()?;
    definition::view(&(*work).layout, &mut arena).ok()?;
    let scene = arena.finish(Refresh::Fast, 1).ok()?;
    let [_, title, body_cmd, footer] = scene.commands else {
        return None;
    };
    let (title, body_cmd, footer) = (*title, *body_cmd, *footer);
    if title.resource != view::HEADER
        || body_cmd.resource != view::BODY
        || footer.resource != view::FOOTER
    {
        return None;
    }
    let font = leaves.settings(resources.font_owner, true).font;
    let mut style = MaybeUninit::uninit();
    let mut body = abi::Text::from_bytes(&[]);
    let layout_pixels = PixelCheck::begin(resources.font_owner.get().cast())?;
    let native = Native(NonNull::new(xp_native_definition_band_prepare(
        owner.payload.get(),
        title.rect,
        state.page,
        state.pages,
        font,
        style.as_mut_ptr(),
        &mut body,
    ))?);
    layout_pixels.finish()?;
    if body.data.is_null() {
        return None;
    }
    Some((
        native,
        PageInput {
            style: style.assume_init(),
            bytes: body,
            font,
            x: i32::from(body_cmd.rect.x),
            y: i32::from(body_cmd.rect.y),
            footer,
        },
    ))
}

#[inline(never)]
unsafe fn present_page(
    drawing: &mut DefinitionDrawing<'_>,
    resources: &'static abi::Resources,
    native: Native,
    page: &PageInput,
) -> Option<()> {
    let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
    let bytes = page.bytes.bytes()?;
    let leaves = drawing.leaves;
    let work = drawing.owner.frame.get();
    let state = (*work).state;
    let pixels = PixelCheck::begin(resources.font_owner.get().cast())?;
    let scratch = Buffer::allocate(resources, abi::MEMORY_DEFAULT, panel_geometry.stride * ROWS)?;
    let target = gray::snapshot()?;
    let digits = Alphabet::prepare(&target, page.style.font)?;
    let strip = StripInk::new(resources, &page.style, &digits, target.glyphs.orientation)?;
    let mut header = Header::allocate(native.0, digits, strip, page.style)?;
    pixels.finish()?;
    header.freeze_title(leaves, &scratch, resources)?;
    let mut frame = Frame {
        leaves,
        body: None,
        shared: None,
        images: Vec::new(),
        body_clip: None,
        header: Some(&mut header),
        popup: Default::default(),
        scratch: scratch.as_ptr(),
        first_band: true,
        wire_inverted: leaves.query(Query::Inverted) != 0,
    };
    frame.popup = Overlay::prepare(resources, || {
        let mut notice = &[][..];
        if state.message_visible != 0 {
            let mut layout = popup::Layout::default();
            (leaves.child_selection_physical.dictionary_popup_layout)(&mut layout);
            let mut arena = Arena::new(&mut (*work).commands, &mut [], &mut [])?;
            popup::view(
                &layout,
                drawing
                    .message
                    .bytes()
                    .ok_or(xp_ui::scene::Error::Invalid)?,
                drawing,
                &mut arena,
            )?;
            notice = arena.finish(Refresh::Fast, 1)?.commands;
        }
        drawing.paint(core::slice::from_ref(&page.footer))?;
        drawing.paint(notice)
    });
    // Finish the overlay scans before opening the reader scope that owns the body bitmaps.
    let _scan = Scan::reader(leaves, resources, Some((bytes, page.font, page.x, page.y)))?;
    let fonts = resources.font_owner.get().cast();
    let pixels = PixelCheck::begin(fonts)?;
    let lease = FontReadLease::acquire(fonts)?;
    frame.prepare_page(resources, bytes, page.font, page.x, page.y)?;
    pixels.finish()?;
    let _pin = lease.into_presentation();
    transfer(
        &mut frame,
        &scratch,
        b"Band refusal: source-install (result)",
        || {
            drawing.owner.publish_scene();
            (resources.refresh)(Refresh::Fast as u8)
        },
    )?;
    let sample = Sample {
        percent: header.percent,
        charging: header.charging,
        clock: header.clock,
        message: if state.message_visible != 0 {
            drawing.message
        } else {
            abi::Text::from_bytes(b"")
        },
    };
    redraw::publish(
        ptr::addr_of_mut!((*work).commands).cast(),
        ptr::from_ref(drawing.owner).cast(),
        capture,
        &sample,
    );
    Some(())
}

pub(super) struct ResultPage {
    native: Native,
    style: Style,
    state: definition::State,
    notice: LookupNotice,
    sample: Sample,
}

impl ResultPage {
    pub(super) unsafe fn header(
        &self,
        target: &crate::page_render::direct::Target,
        resources: &'static abi::Resources,
        leaves: &XpEpubLeaves,
        scratch: &Buffer,
    ) -> Option<Box<Header>> {
        let pixels = PixelCheck::begin(resources.font_owner.get().cast())?;
        let digits = Alphabet::prepare(target, self.style.font)?;
        let strip = StripInk::new(resources, &self.style, &digits, target.glyphs.orientation)?;
        let mut h = Header::allocate(self.native.0, digits, strip, self.style)?;
        pixels.finish()?;
        h.freeze_title(leaves, scratch, resources)?;
        h.percent = self.sample.percent;
        h.charging = self.sample.charging;
        h.clock = self.sample.clock;
        h.raster_sample(leaves, scratch);
        Some(h)
    }
    pub(super) unsafe fn paint(
        &mut self,
        resources: &abi::Resources,
    ) -> Result<(), xp_ui::scene::Error> {
        super::super::definition_view::footer(resources, &self.state);
        self.notice.paint(resources)
    }
}

unsafe extern "C" fn capture(
    raw: *const c_void,
    sample: &Sample,
    repeat: bool,
    first_page: &mut abi::Text,
) -> *mut c_void {
    let mut capture = || {
        let app = crate::app::app()?;
        let owner = &*raw.cast::<super::super::definition_owned::DefinitionSession>();
        let (native, page) =
            prepare_input(owner, app.epub, app.resources, &mut [Command::default(); 4])?;
        if repeat && !xp_native_definition_band_own_title(native.0.as_ptr()) {
            return None;
        }
        let mut layout = popup::Layout::default();
        (app.epub.child_selection_physical.dictionary_popup_layout)(&mut layout);
        let result = ResultPage {
            native,
            style: page.style,
            state: (*owner.frame.get()).state,
            notice: LookupNotice {
                layout,
                message: sample.message,
            },
            sample: *sample,
        };
        let recipe = Recipe {
            page: None,
            font: page.font,
            x: page.x,
            y: page.y,
            clip: None,
            decoration: Decoration::Result(result),
        };
        Rows::new(recipe, page.bytes.bytes(), repeat, first_page)
    };
    capture().map_or(ptr::null_mut(), |owner| Box::into_raw(owner).cast())
}
