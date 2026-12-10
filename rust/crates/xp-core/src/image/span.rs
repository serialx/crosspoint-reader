//! Project a resident EPUB pixel cache into a native display strip.
use super::frame::{Target, MODE_DITHER_BW};

// Bit k in each selector includes cache level k. Dithering alternates selectors by logical column.
const fn table(even: u8, odd: u8) -> [u32; 256] {
    let mut values = [0; 256];
    let mut byte = 0;
    while byte < 256 {
        let mut i = 0;
        while i < 4 {
            let level = (byte >> (6 - 2 * i)) & 3;
            let levels = if i & 1 == 0 { even } else { odd };
            values[byte] |= (((levels >> level) & 1) as u32) << (8 * i);
            i += 1;
        }
        byte += 1;
    }
    values
}

static BLACK: [u32; 256] = table(7, 7);
static DIFF_LSB: [u32; 256] = table(2, 2);
static DIFF_MSB: [u32; 256] = table(6, 6);
static ABS_LSB_WHITE: [u32; 256] = table(10, 10);
static ABS_MSB_WHITE: [u32; 256] = table(12, 12);
static DITHER: [[u32; 256]; 4] = [table(7, 3), table(3, 7), table(1, 3), table(3, 1)];

#[derive(Clone, Copy)]
enum Write {
    Set,
    Clear,
    Replace,
}
impl Write {
    #[inline(always)]
    fn apply(self, byte: &mut u8, bits: u8, mask: u8) {
        match self {
            Self::Set => *byte |= bits & mask,
            Self::Clear => *byte &= !(bits & mask),
            Self::Replace => *byte = (*byte & !mask) | (bits & mask),
        }
    }
}

struct Source<'a> {
    data: &'a [u8],
    stride: usize,
    tables: [&'static [u32; 256]; 2],
    mono: bool,
}
impl Source<'_> {
    #[inline(always)]
    fn four(&self, row: usize, group: usize) -> u8 {
        let base = row * self.stride;
        if self.mono {
            let byte = self.data[base + group / 2];
            (byte >> (4 - (group & 1) * 4)) & 15
        } else {
            // Collect the low bit of each byte lane into an MSB-first nibble.
            (self.tables[row & 1][self.data[base + group] as usize].wrapping_mul(0x0804_0201) >> 24)
                as u8
                & 15
        }
    }
}

// Expand four bits into separate byte lanes to transpose up to eight cache rows at once.
const fn lanes(n: u32) -> u32 {
    ((n & 8) >> 3) | ((n & 4) << 6) | ((n & 2) << 15) | ((n & 1) << 24)
}
const LANES: [u32; 16] = {
    let mut a = [0; 16];
    let mut i = 0;
    while i < 16 {
        a[i] = lanes(i as u32);
        i += 1;
    }
    a
};

struct Band<'a> {
    bytes: &'a mut [u8],
    first: usize,
    pitch: usize,
    width: usize,
    height: usize,
    op: Write,
}

impl Band<'_> {
    fn portrait<const REVERSE: bool>(
        &mut self,
        src: &Source<'_>,
        x: usize,
        y: usize,
        h: usize,
        columns: core::ops::Range<usize>,
    ) {
        let left = columns.start;
        let right = columns.end;
        let mut row = 0;
        while row < h {
            let px = if REVERSE {
                y + row
            } else {
                self.width - 1 - y - row
            };
            let offset = if REVERSE { px & 7 } else { 7 - (px & 7) };
            let count = (8 - offset).min(h - row);
            let shift = 8 - offset - count;
            let mask = (((1u16 << count) - 1) << shift) as u8;
            // Accumulate neighboring tiles together so each pass reads consecutive cache bytes.
            let groups = right.div_ceil(4);
            for first_group in (left / 4..groups).step_by(16) {
                let end_group = (first_group + 16).min(groups);
                let mut tiles = [0u32; 16];
                let active = &mut tiles[..end_group - first_group];
                for r in row..row + count {
                    if src.mono {
                        for (offset, tile) in active.iter_mut().enumerate() {
                            *tile =
                                (*tile << 1) | LANES[src.four(r, first_group + offset) as usize];
                        }
                    } else {
                        let base = r * src.stride;
                        let packed = &src.data[base + first_group..base + end_group];
                        let table = src.tables[r & 1];
                        for (tile, &byte) in active.iter_mut().zip(packed) {
                            *tile = (*tile << 1) | table[byte as usize];
                        }
                    }
                }
                for (offset, &tile) in active.iter().enumerate() {
                    let group = first_group + offset;
                    let a = (group * 4).max(left);
                    let b = (group * 4 + 4).min(right);
                    let bits = tile << shift;
                    // Walk destination rows in increasing address order for both rotations.
                    let (sy, mut lanes, mask) = if REVERSE {
                        (
                            self.height - x - b,
                            bits.swap_bytes() >> ((group * 4 + 4 - b) * 8),
                            mask,
                        )
                    } else {
                        (
                            x + a,
                            bits.reverse_bits().swap_bytes() >> ((a & 3) * 8),
                            mask.reverse_bits(),
                        )
                    };
                    let mut dest = (sy - self.first) * self.pitch + px / 8;
                    for _ in a..b {
                        self.op.apply(&mut self.bytes[dest], lanes as u8, mask);
                        lanes >>= 8;
                        dest += self.pitch;
                    }
                }
            }
            row += count;
        }
    }
    fn landscape<const REVERSE: bool>(
        &mut self,
        src: &Source<'_>,
        x: usize,
        y: usize,
        w: usize,
        rows: core::ops::Range<usize>,
    ) {
        for r in rows {
            let sy = if REVERSE {
                self.height - 1 - y - r
            } else {
                y + r
            };
            let dest =
                &mut self.bytes[(sy - self.first) * self.pitch..(sy - self.first + 1) * self.pitch];
            let mut col = 0;
            while col < w {
                let px = if REVERSE {
                    self.width - 1 - x - col
                } else {
                    x + col
                };
                let offset = if REVERSE { 7 - (px & 7) } else { px & 7 };
                let count = (8 - offset).min(w - col);
                let mut bits = 0u8;
                let mut used = 0;
                while used < count {
                    let pos = col + used;
                    let take = (4 - (pos & 3)).min(count - used);
                    let four = src.four(r, pos / 4);
                    bits = (bits << take) | ((four >> (4 - (pos & 3) - take)) & ((1 << take) - 1));
                    used += take;
                }
                let shift = 8 - offset - count;
                let mask = (((1u16 << count) - 1) << shift) as u8;
                bits <<= shift;
                if REVERSE {
                    self.op
                        .apply(&mut dest[px / 8], bits.reverse_bits(), mask.reverse_bits())
                } else {
                    self.op.apply(&mut dest[px / 8], bits, mask)
                }
                col += count;
            }
        }
    }
}

/// Returns false before writing when the placement needs the scalar writer's clipping or 16-bit offset wrap.
pub fn paint<B: AsRef<[u8]>>(
    t: &Target,
    out: &mut [u8],
    chunks: &[B],
    x: usize,
    y: usize,
    w: usize,
    mono: bool,
) -> bool {
    if w == 0 || w > u16::MAX as usize {
        return false;
    }
    let stride = w.div_ceil(if mono { 8 } else { 4 });
    let vertical = t.orientation & 1 == 0;
    let (lw, lh) = if vertical {
        (t.height, t.width)
    } else {
        (t.width, t.height)
    };
    if t.orientation > 3
        || t.origin < 0
        || t.rows < 0
        || !(1..=65535).contains(&t.width)
        || !(1..=65535).contains(&t.height)
        || x.saturating_add(w) > lw as usize
        || y > lh as usize
        || t.origin > t.height - t.rows
        || t.stride < ((t.width + 7) / 8)
        || (t.stride as usize).saturating_mul(t.rows as usize) > out.len().min(65536)
    {
        return false;
    }
    if t.mode > MODE_DITHER_BW {
        return true;
    }
    let mut bottom = y;
    for chunk in chunks {
        let len = chunk.as_ref().len();
        bottom = bottom.saturating_add(len / stride);
        if !len.is_multiple_of(stride) || bottom > lh as usize {
            return false;
        }
    }
    let (tables, op) = if mono {
        if matches!(t.mode, 1 | 2) && t.absolute == 0 {
            return true;
        }
        ([&BLACK; 2], Write::Clear)
    } else {
        match t.mode {
            0 => ([&BLACK; 2], Write::Clear),
            1 if t.absolute != 0 => ([&ABS_LSB_WHITE; 2], Write::Replace),
            2 if t.absolute != 0 => ([&ABS_MSB_WHITE; 2], Write::Replace),
            1 => ([&DIFF_LSB; 2], Write::Set),
            2 => ([&DIFF_MSB; 2], Write::Set),
            MODE_DITHER_BW => {
                let phase = x & 1;
                ([&DITHER[phase], &DITHER[phase ^ 2]], Write::Clear)
            }
            _ => return true,
        }
    };
    let first = t.origin as usize;
    let last = first + t.rows as usize;
    let reverse_y = matches!(t.orientation, 0 | 1);
    let (lo, hi) = if reverse_y {
        (t.height as usize - last, t.height as usize - first)
    } else {
        (first, last)
    };
    let mut band = Band {
        bytes: out,
        first,
        pitch: t.stride as usize,
        width: t.width as usize,
        height: t.height as usize,
        op,
    };
    let left = lo.saturating_sub(x).min(w);
    let right = hi.saturating_sub(x).min(w);
    if vertical && left == right {
        return true;
    }
    let mut next_y = y;
    for chunk in chunks {
        let data = chunk.as_ref();
        let y = next_y;
        let h = data.len() / stride;
        next_y += h;
        let tabs = [tables[y & 1], tables[(y & 1) ^ 1]];
        let src = Source {
            data,
            stride,
            tables: tabs,
            mono,
        };
        match t.orientation {
            0 => band.portrait::<true>(&src, x, y, h, left..right),
            2 => band.portrait::<false>(&src, x, y, h, left..right),
            1 => band.landscape::<true>(
                &src,
                x,
                y,
                w,
                lo.saturating_sub(y).min(h)..hi.saturating_sub(y).min(h),
            ),
            _ => band.landscape::<false>(
                &src,
                x,
                y,
                w,
                lo.saturating_sub(y).min(h)..hi.saturating_sub(y).min(h),
            ),
        }
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::image::frame::Writer;

    #[test]
    fn packed_chunks_match_individual_writes() {
        let source = core::array::from_fn::<_, 120, _>(|i| (i * 147 + 31) as u8);
        for orientation in 0..4 {
            for mode in 0..=4 {
                for absolute in 0..2 {
                    for mono in [false, true] {
                        for origin in [0, 3, 9, 15, 23] {
                            for x in 0..8 {
                                let y = 7 - x;
                                let width = 17 - x;
                                let rows = 13;
                                let stride = (width as usize).div_ceil(if mono { 8 } else { 4 });
                                let data = &source[..stride * rows];
                                let mut expected = [0xa6; 40];
                                let t = Target {
                                    data: expected.as_mut_ptr(),
                                    len: 40,
                                    stride: 5,
                                    origin,
                                    rows: 8,
                                    width: 35,
                                    height: 32,
                                    mode,
                                    orientation,
                                    absolute,
                                };
                                let mut actual = expected;
                                assert!(paint(
                                    &t,
                                    &mut actual,
                                    &[&data[..stride * 5], &data[stride * 5..]],
                                    x,
                                    y,
                                    width,
                                    mono
                                ));
                                let mut writer = unsafe { Writer::new(t) };
                                for (dy, row) in data.chunks_exact(stride).enumerate() {
                                    writer.begin_row((y + dy) as i32);
                                    for col in 0..width {
                                        if mono {
                                            if row[col / 8] & (128 >> (col & 7)) != 0 {
                                                writer.pixel((x + col) as i32, 0, false);
                                            }
                                        } else {
                                            writer.pixel(
                                                (x + col) as i32,
                                                (row[col / 4] >> (6 - (col & 3) * 2)) & 3,
                                                false,
                                            );
                                        }
                                    }
                                }
                                assert_eq!(actual,expected,"orientation={orientation} mode={mode} absolute={absolute} mono={mono} x={x} origin={origin}");
                            }
                        }
                    }
                }
            }
        }
    }
}
