//! The BW cover painter writes black for levels 0..2 and leaves level 3 transparent.
extern crate alloc;
use alloc::vec::Vec;
use core::ffi::c_void;
use xp_core::glyph::{GlyphTarget, Surface};
use xp_ui::scene::Rect;

use super::{abi::BitmapInfo, resources::Bitmap};
type RowSink = unsafe extern "C" fn(*mut c_void, i32, *const u8);

extern "C" {
    fn xp_native_home_thumbnail_rows(
        bitmap: *mut c_void,
        top: i32,
        screen_height: i32,
        context: *mut c_void,
        row: RowSink,
    ) -> bool;
}

pub(super) struct Thumbnail {
    left: i32,
    top: i32,
    width: usize,
    stride: usize,
    ink: Vec<u8>,
}

struct Decode<'a> {
    thumb: &'a mut Thumbnail,
    source_x: usize,
    source_width: usize,
}

impl Thumbnail {
    pub fn load(bitmap: &mut Bitmap, slot: Rect, screen: Rect) -> Option<Self> {
        Self::decode(bitmap.info(), slot, screen, |y, ctx, row| unsafe {
            xp_native_home_thumbnail_rows(bitmap.handle(), y, screen.h.into(), ctx, row)
        })
    }

    fn decode(
        info: BitmapInfo,
        slot: Rect,
        screen: Rect,
        rows: impl FnOnce(i32, *mut c_void, RowSink) -> bool,
    ) -> Option<Self> {
        if info.valid == 0 || info.width <= 0 || info.height <= 0 {
            return None;
        }
        let x = i32::from(slot.x) + (i32::from(slot.w) - info.width) / 2;
        let y = i32::from(slot.y) + (i32::from(slot.h) - info.height) / 2;
        let left = x.max(i32::from(slot.x)).max(0);
        let top = y.max(i32::from(slot.y)).max(0);
        let right = (x + info.width)
            .min(i32::from(slot.x) + i32::from(slot.w))
            .min(screen.w.into());
        let bottom = (y + info.height)
            .min(i32::from(slot.y) + i32::from(slot.h))
            .min(screen.h.into());
        let width = (right - left).max(0) as usize;
        let height = (bottom - top).max(0) as usize;
        let stride = width.div_ceil(8);
        let size = stride.checked_mul(height)?;
        let mut ink = Vec::new();
        ink.try_reserve_exact(size).ok()?;
        ink.resize(size, 0);
        let mut thumb = Self {
            left,
            top,
            width,
            stride,
            ink,
        };
        if size != 0 {
            let mut decode = Decode {
                thumb: &mut thumb,
                source_x: usize::try_from(left - x).ok()?,
                source_width: info.width as usize,
            };
            if !rows(y, (&mut decode as *mut Decode).cast(), decode_row) {
                return None;
            }
        }
        Some(thumb)
    }

    /// The current target is exclusively lent for one synchronous resource draw.
    pub unsafe fn paint(&self, target: &GlyphTarget) {
        if self.stride == 0 || self.ink.is_empty() {
            return;
        }
        let bytes =
            unsafe { core::slice::from_raw_parts_mut(target.buffer, target.buffer_len as usize) };
        let Some(mut surface) = Surface::new(target, bytes) else {
            return;
        };
        for (row, data) in self.ink.chunks_exact(self.stride).enumerate() {
            let y = self.top + row as i32;
            if !target.intersects_strip(self.left, y, self.left + self.width as i32 - 1, y) {
                continue;
            }
            for (i, &byte) in data.iter().enumerate() {
                let mut bits = byte;
                while bits != 0 {
                    let offset = bits.leading_zeros();
                    surface.pixel(self.left + (8 * i) as i32 + offset as i32, y, true);
                    bits &= !(0x80 >> offset);
                }
            }
        }
    }
}

unsafe extern "C" fn decode_row(context: *mut c_void, y: i32, packed: *const u8) {
    let decode = unsafe { &mut *context.cast::<Decode>() };
    let thumb = &mut decode.thumb;
    let Ok(index) = usize::try_from(y - thumb.top) else {
        return;
    };
    let Some(out) = thumb.ink.chunks_exact_mut(thumb.stride).nth(index) else {
        return;
    };
    let row = unsafe { core::slice::from_raw_parts(packed, decode.source_width.div_ceil(4)) };
    for dx in 0..thumb.width {
        let sx = decode.source_x + dx;
        if (row[sx / 4] >> (6 - 2 * (sx % 4))) & 3 != 3 {
            out[dx / 8] |= 0x80 >> (dx % 8);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::app::home_test_allocator::Probe;
    use core::alloc::Layout;
    use xp_core::glyph::Clip;

    fn info() -> BitmapInfo {
        BitmapInfo {
            width: 31,
            height: 29,
            valid: 1,
        }
    }
    fn shade(x: i32, y: i32) -> u8 {
        ((x * 3 + y / 2) % 4) as u8
    }
    fn decode(slot: Rect, screen: Rect) -> Option<Thumbnail> {
        Thumbnail::decode(info(), slot, screen, |top, ctx, row| {
            for y in (0..29).rev() {
                let mut bytes = [0u8; 8];
                for x in 0..31 {
                    bytes[x as usize / 4] |= shade(x, y) << (6 - 2 * (x % 4));
                }
                unsafe { row(ctx, top + y, bytes.as_ptr()) };
            }
            true
        })
    }
    #[test]
    fn cover_matches_full_clipped_bitmap_on_all_band_schedules() {
        let (w, h) = (48, 40);
        for orientation in 0..4 {
            let (sw, sh) = if orientation % 2 == 0 { (h, w) } else { (w, h) };
            let screen = Rect {
                x: 0,
                y: 0,
                w: sw,
                h: sh,
            };
            for slot in [
                Rect {
                    x: 3,
                    y: 5,
                    w: 19,
                    h: 13,
                },
                Rect {
                    x: -3,
                    y: -2,
                    w: 40,
                    h: 35,
                },
                Rect {
                    x: 34,
                    y: 32,
                    w: 22,
                    h: 21,
                },
            ] {
                let thumb = decode(slot, screen).unwrap();
                let x0 = i32::from(slot.x) + (i32::from(slot.w) - 31) / 2;
                let y0 = i32::from(slot.y) + (i32::from(slot.h) - 29) / 2;
                let mut expected = [0xb7; 240];
                for y in 0..29 {
                    for x in 0..31 {
                        let (lx, ly) = (x0 + x, y0 + y);
                        if !(0..i32::from(sw)).contains(&lx)
                            || !(0..i32::from(sh)).contains(&ly)
                            || !(i32::from(slot.x)..i32::from(slot.x + slot.w)).contains(&lx)
                            || !(i32::from(slot.y)..i32::from(slot.y + slot.h)).contains(&ly)
                            || shade(x, y) == 3
                        {
                            continue;
                        }
                        let (px, py) = match orientation {
                            0 => (ly, i32::from(h) - 1 - lx),
                            1 => (i32::from(w) - 1 - lx, i32::from(h) - 1 - ly),
                            2 => (i32::from(w) - 1 - ly, lx),
                            _ => (lx, ly),
                        };
                        expected[(py * 6 + px / 8) as usize] &= !(0x80 >> (px % 8));
                    }
                }
                for step in [1, 7, 16, 39, 40] {
                    for y in (0..u32::from(h as u16)).step_by(step).rev() {
                        let rows = step.min(h as usize - y as usize);
                        let mut bytes = vec![0xcf; (rows + 2) * 6];
                        bytes[6..6 + rows * 6].fill(0xb7);
                        let target = GlyphTarget {
                            buffer: bytes[6..].as_mut_ptr(),
                            buffer_len: (rows * 6) as u32,
                            width: w.into(),
                            height: h.into(),
                            stride: 6,
                            origin_y: y as i32,
                            rows: rows as i32,
                            clip: Clip {
                                left: 0,
                                top: 0,
                                right: sw.into(),
                                bottom: sh.into(),
                            },
                            orientation,
                            plane: 0,
                            absolute: 0,
                            strip: 1,
                            scanning: 0,
                        };
                        unsafe { thumb.paint(&target) };
                        assert_eq!(
                            &bytes[6..6 + rows * 6],
                            &expected[y as usize * 6..(y as usize + rows) * 6]
                        );
                        assert_eq!(&bytes[..6], &[0xcf; 6]);
                        assert_eq!(&bytes[6 + rows * 6..], &[0xcf; 6]);
                    }
                }
            }
        }
    }
    #[test]
    fn failed_cover_storage_and_card_read_release_the_partial_cover() {
        let rect = Rect {
            x: 0,
            y: 0,
            w: 15,
            h: 12,
        };
        let observer = Probe::new(Layout::array::<u8>(24).unwrap());
        observer.fail_next();
        assert!(Thumbnail::decode(info(), rect, rect, |_, _, _| panic!(
            "decoded after refusal"
        ))
        .is_none());
        assert_eq!(observer.counts(), (1, 0, 0, 0, 1));
        assert!(Thumbnail::decode(info(), rect, rect, |_, _, _| false).is_none());
        assert_eq!(observer.counts(), (2, 1, 1, 0, 1));
    }
}
