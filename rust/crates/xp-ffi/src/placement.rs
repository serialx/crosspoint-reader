//! Resolved glyph placements borrow coverage from the active font pin.
use core::slice;
use xp_core::glyph::{Draw, Kind, Surface};

// The overflow pass packs positions from the front, shared bitmap descriptors from the back.
#[derive(Clone, Copy)]
#[repr(C)]
pub(crate) struct Position {
    pub(crate) left: i16,
    pub(crate) top: i16,
    pub(crate) glyph: u16,
}
#[derive(Clone, Copy, PartialEq, Eq)]
#[repr(C)]
pub(crate) struct Bitmap {
    pub(crate) bits: *const u8,
    pub(crate) width: u8,
    pub(crate) height: u8,
    pub(crate) two_bit: bool,
    pub(crate) kind: PaintKind,
}
#[derive(Clone, Copy, PartialEq, Eq)]
pub(crate) enum PaintKind {
    Bitmap,
    Half,
    SmallCaps,
    Fill,
    Shade,
}
#[cfg(target_pointer_width = "32")]
const _: () = assert!(core::mem::size_of::<Bitmap>() == 8);
const _: () = assert!(core::mem::size_of::<Position>() == 6);
impl Bitmap {
    #[inline(never)]
    /// Bitmap coverage must remain readable for its complete packed extent.
    #[optimize(speed)]
    pub(crate) unsafe fn draw(&self, surface: &mut Surface<'_>, p: &Position, scale: i32) {
        let (x, y) = (i32::from(p.left), i32::from(p.top));
        let (w, h) = (i32::from(self.width), i32::from(self.height));
        match self.kind {
            PaintKind::Fill => {
                surface.fill(x, y, w, h, true);
                return;
            }
            PaintKind::Shade => {
                surface.css_background(x, y, w, h);
                return;
            }
            _ => {}
        }
        let len =
            (usize::from(self.width) * usize::from(self.height) * if self.two_bit { 2 } else { 1 })
                .div_ceil(8);
        let bits = slice::from_raw_parts(self.bits, len);
        if self.kind == PaintKind::Bitmap && scale == 0 {
            surface.draw_placed_bitmap::<true>(
                bits,
                p.left,
                p.top,
                self.width,
                self.height,
                self.two_bit,
            );
            return;
        }
        // Bearings have already been applied using the original scale.
        let (num, den) = if self.kind == PaintKind::Half {
            (1, 2)
        } else {
            (3, 4)
        };
        let glyph = xp_core::font::raw::Glyph {
            width: self.width,
            height: self.height,
            advance_x: 0,
            left: 0,
            top: 0,
            data_length: len as u16,
            data_offset: 0,
        };
        surface.draw(
            bits,
            &Draw {
                glyph,
                x,
                y,
                ascender: 0,
                scale_num: num,
                scale_den: den,
                scale256: scale,
                kind: if scale == 0 {
                    Kind::Coverage
                } else {
                    Kind::Bilinear
                } as u8,
                two_bit: self.two_bit.into(),
                state: 1,
                solid: 0,
            },
        );
    }
}
