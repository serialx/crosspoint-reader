//! Footer operands that can be replayed after the hardware sample without font or storage access.
extern crate alloc;
use super::*;
use crate::{app::stable_owner, font_registry::Owner};
use alloc::{boxed::Box, vec::Vec};
use xp_core::{
    font::{raw::Glyph, Font},
    textm::to_pixel,
};

const CHARS: &[u8; 16] = b"0123456789%: APM";

fn index(b: u8) -> usize {
    match b {
        b'0'..=b'9' => usize::from(b - b'0'),
        b'%' => 10,
        b':' => 11,
        b' ' => 12,
        b'A' => 13,
        b'P' => 14,
        b'M' => 15,
        _ => unreachable!("RTC and percentage format alphabet"),
    }
}

struct Digit {
    glyph: *const Glyph,
    pixels: *const u8,
    steps: [i16; 16],
}

pub(crate) struct Alphabet {
    digits: [Digit; 16],
    ascender: i32,
    two_bit: bool,
}
impl Alphabet {
    // Sensor labels are ASCII in SMALL_FONT_ID. That face is always the built-in Ubuntu 8.
    // Resolve its bitmap addresses and pair spacing before taking the presentation pin.
    pub(crate) unsafe fn prepare(target: &Target, id: i32) -> Option<Box<Self>> {
        let data = Owner::data(target.fonts, id, 0).as_ref()?;
        if data.bitmap.is_null()
            || data.glyph.is_null()
            || !data.groups.is_null()
            || data.vector_bitmap_handler.is_some()
        {
            return None;
        }
        let font = Font::new(data);
        let mut table = stable_owner::allocate(|p: *mut Self| {
            p.write_bytes(0, 1);
            (*p).ascender = data.ascender;
            (*p).two_bit = data.is2_bit;
        })?;
        for (i, &ch) in CHARS.iter().enumerate() {
            let g = &*data.glyph.add(font.glyph_index(u32::from(ch))?);
            let digit = &mut table.digits[i];
            digit.glyph = g;
            digit.pixels = data.bitmap.add(g.data_offset as usize);
            for (j, &next) in CHARS.iter().enumerate() {
                if font.ligature(ch.into(), next.into()) != 0 {
                    return None;
                }
                let kern = font.kerning(ch.into(), next.into())?;
                digit.steps[j] = to_pixel(i32::from(g.advance_x) + i32::from(kern))
                    .try_into()
                    .ok()?;
            }
        }
        Some(table)
    }
    fn label(&self, text: &[u8], mut glyph: impl FnMut(&Digit, &Glyph, i32)) -> i32 {
        let (mut min, mut max, mut x) = (0, 0, 0);
        let mut prev: Option<&Digit> = None;
        for &ch in text.iter().take_while(|&&b| b != 0) {
            let i = index(ch);
            if let Some(p) = prev {
                x += i32::from(p.steps[i]);
            }
            let digit = &self.digits[i];
            let g = unsafe { &*digit.glyph };
            let left = x + i32::from(g.left);
            min = left.min(min);
            max = (left + i32::from(g.width)).max(max);
            glyph(digit, g, left);
            prev = Some(digit);
        }
        max - min
    }
    pub(crate) fn width(&self, text: &[u8]) -> i32 {
        self.label(text, |_, _, _| {})
    }
    pub(crate) fn ink(&self, text: &[u8]) -> (i32, i32) {
        let mut top = i32::MAX;
        let mut bottom = 0;
        self.label(text, |_, g, _| {
            if g.height != 0 {
                let y = self.ascender - i32::from(g.top);
                top = top.min(y);
                bottom = bottom.max(y + i32::from(g.height));
            }
        });
        (top, bottom - top)
    }
    pub(crate) fn tallest_ink(&self) -> i32 {
        self.ink(CHARS).1
    }
    // Largest possible ink width for a label with at most this many ASCII characters.
    fn max_width(&self, len: i32) -> i32 {
        let mut step = 0;
        let (mut left, mut right) = (0, 0);
        for digit in &self.digits {
            step = step.max(i32::from(*digit.steps.iter().max().unwrap()));
            let g = unsafe { &*digit.glyph };
            left = left.min(i32::from(g.left));
            right = right.max(i32::from(g.left) + i32::from(g.width));
        }
        step * (len - 1) + right - left
    }

    pub(crate) fn draw(&self, surface: &mut Surface<'_>, x: i32, y: i32, text: &[u8]) {
        self.label(text, |digit, g, left| {
            let bytes = unsafe { slice::from_raw_parts(digit.pixels, usize::from(g.data_length)) };
            surface.draw_bitmap_at(
                bytes,
                (x + left) as i16,
                (y + self.ascender - i32::from(g.top)) as i16,
                g.width,
                g.height,
                self.two_bit,
            );
        });
    }
}

// Cropped, byte-aligned ink from the fallible native text run, at its final logical position.
struct Ink {
    start: usize,
    width: usize,
    bytes: Vec<u8>,
}
impl Ink {
    unsafe fn take(target: &GlyphTarget) -> Option<Self> {
        let stride = target.stride as usize;
        let bits = slice::from_raw_parts(target.buffer, target.buffer_len as usize);
        let mut left = stride;
        let (mut right, mut top, mut end) = (0, bits.len(), 0);
        for (i, &b) in bits.iter().enumerate() {
            if b != 255 {
                left = left.min(i % stride);
                right = right.max(i % stride + 1);
                top = top.min(i / stride);
                end = i / stride + 1;
            }
        }
        let mut bytes = Vec::new();
        let width = right.saturating_sub(left);
        if width != 0 {
            bytes.try_reserve_exact(width * (end - top)).ok()?;
            for row in top..end {
                bytes.extend_from_slice(&bits[row * stride + left..row * stride + right]);
            }
        }
        Some(Self {
            start: if width != 0 { top * stride + left } else { 0 },
            width,
            bytes,
        })
    }
    unsafe fn paint(&self, target: &GlyphTarget) {
        if self.width == 0 {
            return;
        }
        for (y, row) in self.bytes.chunks_exact(self.width).enumerate() {
            let dst = target.buffer.add(self.start + y * target.stride as usize);
            for (x, &byte) in row.iter().enumerate() {
                *dst.add(x) &= byte;
            }
        }
    }
}

#[derive(Clone, Copy, PartialEq)]
enum TitleSpace {
    Centered(i32),
    Truncated(i32, i32),
}
fn space(layout: &Layout, facts: &Facts, title_width: i32) -> TitleSpace {
    let (margin, available) = layout.title_space(facts, title_width);
    if title_width <= available {
        TitleSpace::Centered(margin + (available - title_width) / 2)
    } else {
        TitleSpace::Truncated(margin, available)
    }
}

pub(crate) struct Prepared {
    progress: Ink,
    layout: Layout,
    alphabet: Option<Box<Alphabet>>,
    battery_y: i32,
    title_width: i32,
    titles: Vec<(TitleSpace, Ink)>,
    bookmark: bool,
}

impl Prepared {
    #[inline(never)]
    pub(crate) unsafe fn new(f: &Facts, v: &XpEpubStatus, target: &mut Target) -> Option<Self> {
        let t = &target.glyphs;
        let reset = || t.buffer.write_bytes(255, t.buffer_len as usize);
        let run = Run::new(target, true);
        let mut layout = Layout::new(f);
        reset();
        progress(&run, f, v, &mut layout);
        let progress = Ink::take(t)?;
        let percent = f.show_battery != 0 && f.show_battery_percent != 0;
        let clock = f.clock_available != 0 && f.clock_mode != 0;
        let alphabet = if percent || clock {
            Some(Alphabet::prepare(target, f.font)?)
        } else {
            None
        };
        let mut out = Self {
            progress,
            layout,
            alphabet,
            battery_y: if f.show_battery != 0 {
                run.battery_y(f.font, layout.text_y, f.battery_height)
            } else {
                0
            },
            title_width: 0,
            titles: Vec::new(),
            bookmark: f.text_lane() && v.bookmarked != 0,
        };
        let text = v.title.bytes().unwrap_or_default();
        let len = text.iter().position(|&b| b == 0).unwrap_or(text.len());
        if len == 0 {
            return Some(out);
        }
        // The native measure consumes NUL-terminated text.
        let mut whole: SmallZ = SmallZ::new();
        whole.try_reserve(len).ok()?;
        whole.write_joined(&[&text[..len]]).ok()?;
        out.title_width = run.width(f.font, whole.as_z());

        // Short titles have exactly the same centered pixels for every possible sample.
        let mut widest = out.layout;
        if f.show_battery != 0 {
            let bw = if percent {
                out.alphabet.as_ref()?.max_width(4)
            } else {
                0
            };
            widest.battery(f.battery_width, bw, percent);
        }
        if clock {
            widest.clock(
                out.alphabet
                    .as_ref()?
                    .max_width(if f.clock_12h != 0 { 8 } else { 5 }),
                f.clock_mode,
            );
        }
        if out.bookmark {
            widest.bookmark();
        }
        let screen = f.screen_width - 2 * f.horizontal_margin - f.margin_left - f.margin_right;
        if out.title_width <= screen - 2 * (widest.left_width.max(widest.right_width) + 30) {
            reset();
            if !title(&run, f, &widest, v.title, v.y_offset) {
                return None;
            }
            out.titles.try_reserve_exact(1).ok()?;
            out.titles
                .push((space(&widest, f, out.title_width), Ink::take(t)?));
            return Some(out);
        }

        let mut battery_widths = Vec::new();
        let mut clock_widths = Vec::new();
        fn unique(widths: &mut Vec<i32>, width: i32) -> Option<()> {
            if !widths.contains(&width) {
                widths.try_reserve(1).ok()?;
                widths.push(width);
            }
            Some(())
        }
        if percent {
            for n in 0..=100 {
                let s = status::progress_text(0, 0, n as f32, false, true);
                unique(&mut battery_widths, out.alphabet.as_ref()?.width(s.as_z()))?;
            }
        } else {
            unique(&mut battery_widths, 0)?;
        }
        unique(&mut clock_widths, -1)?; // Includes a first RTC read that fails.
        if clock {
            let twelve = f.clock_12h != 0;
            {
                for hour in 0..24 {
                    for minute in 0..60 {
                        let mut s = [0; 9];
                        crate::hal::clock::xp_hal_clock_format(
                            s.as_mut_ptr(),
                            s.len(),
                            twelve,
                            hour,
                            minute,
                        );
                        unique(&mut clock_widths, out.alphabet.as_ref()?.width(&s))?;
                    }
                }
            }
        }
        for bw in battery_widths {
            for &cw in &clock_widths {
                let mut layout = out.layout;
                if f.show_battery != 0 {
                    layout.battery(f.battery_width, bw, percent);
                }
                if cw >= 0 {
                    layout.clock(cw, f.clock_mode);
                }
                if out.bookmark {
                    layout.bookmark();
                }
                let key = space(&layout, f, out.title_width);
                if out.titles.iter().any(|(k, _)| *k == key) {
                    continue;
                }
                reset();
                if !title(&run, f, &layout, v.title, v.y_offset) {
                    return None;
                }
                let ink = Ink::take(t)?;
                out.titles.try_reserve(1).ok()?;
                out.titles.push((key, ink));
            }
        }
        Some(out)
    }

    pub(crate) fn has_title_ink(&self) -> bool {
        self.titles.iter().any(|(_, ink)| !ink.bytes.is_empty())
    }

    pub(crate) unsafe fn paint(&self, f: &Facts, target: &GlyphTarget) {
        self.progress.paint(target);
        let mut layout = self.layout;
        shapes(target, |s| {
            if f.show_battery != 0 {
                let width = if f.show_battery_percent != 0 {
                    let percent =
                        status::progress_text(0, 0, f32::from(f.battery_percent), false, true);
                    let alphabet = self.alphabet.as_ref().unwrap();
                    alphabet.draw(
                        s,
                        layout.left + f.battery_width + 4,
                        layout.text_y,
                        percent.as_z(),
                    );
                    alphabet.width(percent.as_z())
                } else {
                    0
                };
                battery(s, f, layout.left, self.battery_y);
                layout.battery(f.battery_width, width, f.show_battery_percent != 0);
            }
            if f.clock_available != 0 && f.clock_mode != 0 && f.clock_valid != 0 {
                let alphabet = self.alphabet.as_ref().unwrap();
                let x = layout.clock(alphabet.width(&f.clock), f.clock_mode);
                alphabet.draw(s, x, layout.text_y, &f.clock);
            }
            if self.bookmark {
                let x = layout.bookmark();
                bookmark(s, f, x, layout.text_y);
            }
        });
        if !self.titles.is_empty() {
            let key = space(&layout, f, self.title_width);
            self.titles
                .iter()
                .find(|(k, _)| *k == key)
                .expect("preflight covers all sensor widths")
                .1
                .paint(target);
        }
    }
}

#[cfg(feature = "app-test")]
#[no_mangle]
pub unsafe extern "C" fn xp_app_test_committed_status(
    f: *mut Facts,
    v: *const XpEpubStatus,
    sample: unsafe extern "C" fn(*mut Facts),
    background: u8,
) -> bool {
    let mut target = MaybeUninit::uninit();
    xp_native_render_target(target.as_mut_ptr(), ptr::null_mut());
    let mut target = target.assume_init();
    let Some(status) = Prepared::new(&*f, &*v, &mut target) else {
        return false;
    };
    sample(f);
    target
        .glyphs
        .buffer
        .write_bytes(background, target.glyphs.buffer_len as usize);
    status.paint(&*f, &target.glyphs);
    true
}
