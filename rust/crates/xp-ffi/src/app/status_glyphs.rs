//! Immutable flash glyphs for the battery and RTC formats.
extern crate alloc;
use crate::{app::stable_owner, font_registry::Owner};
use alloc::boxed::Box;
use core::{
    ffi::{c_char, CStr},
    ptr, slice,
};
use xp_core::{
    font::{raw::Glyph, Font},
    glyph::{GlyphTarget, Surface},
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
    pub(crate) unsafe fn from_fonts(fonts: *const Owner, id: i32) -> Option<Box<Self>> {
        let data = Owner::data(fonts, id, 0).as_ref()?;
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
    fn ink_bounds(&self, text: &[u8]) -> (i32, i32, i32) {
        let mut top = i32::MAX;
        let mut bottom = i32::MIN;
        let width = self.label(text, |_, glyph, _| {
            if glyph.height != 0 {
                let y = self.ascender - i32::from(glyph.top);
                top = top.min(y);
                bottom = bottom.max(y + i32::from(glyph.height));
            }
        });
        (width, top, bottom)
    }
    pub(crate) fn ink(&self, text: &[u8]) -> (i32, i32) {
        let (_, top, bottom) = self.ink_bounds(text);
        (top, bottom.max(0) - top)
    }
    pub(crate) fn tallest_ink(&self) -> i32 {
        self.ink(CHARS).1
    }
    // Largest possible ink width for a label with at most this many ASCII characters.
    pub(crate) fn max_width(&self, len: i32) -> i32 {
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

#[no_mangle]
unsafe extern "C" fn xp_ui_status_glyphs(fonts: *const Owner, font: i32) -> *mut Alphabet {
    Alphabet::from_fonts(fonts, font).map_or(ptr::null_mut(), Box::into_raw)
}

#[no_mangle]
unsafe extern "C" fn xp_ui_status_glyphs_drop(alphabet: *mut Alphabet) {
    if !alphabet.is_null() {
        drop(Box::from_raw(alphabet));
    }
}

#[repr(C)]
struct InkBounds {
    width: i16,
    top: i16,
    height: i16,
}

#[no_mangle]
unsafe extern "C" fn xp_ui_status_ink(alphabet: &Alphabet, value: *const c_char) -> InkBounds {
    let (width, top, bottom) = alphabet.ink_bounds(CStr::from_ptr(value).to_bytes());
    InkBounds {
        width: width as i16,
        top: top as i16,
        height: bottom.saturating_sub(top).max(0) as i16,
    }
}

#[no_mangle]
unsafe extern "C" fn xp_ui_status_draw(
    alphabet: &Alphabet,
    value: *const c_char,
    target: &GlyphTarget,
    x: i32,
    y: i32,
) {
    let pixels = slice::from_raw_parts_mut(target.buffer, target.buffer_len as usize);
    if let Some(mut surface) = Surface::new(target, pixels) {
        alphabet.draw(&mut surface, x, y, CStr::from_ptr(value).to_bytes());
    }
}
