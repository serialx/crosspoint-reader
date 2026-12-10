//! Run blit_inputs.py into a file, then pass its path to this release example.
use std::{env, fs, hint::black_box, time::Instant};
use xp_core::glyph::{Clip, GlyphTarget, Surface};

const STRIDE: usize = 99;
const BATCH: usize = 128;
const SAMPLES: usize = 31;

fn main() {
    let inputs = fs::read_to_string(env::args().nth(1).expect("fixture file")).unwrap();
    println!("fixture,orientation,offset,source_bytes,dest_bytes,cache,kernel,median_ns,p95_ns,ratio_memcpy");
    full_strip();
    for line in inputs.lines() {
        let mut f = line.split_whitespace();
        let label = f.next().unwrap();
        let w: u8 = f.next().unwrap().parse().unwrap();
        let h: u8 = f.next().unwrap().parse().unwrap();
        let two = f.next().unwrap() == "2";
        let hex = f.next().unwrap();
        let bits: Vec<_> = (0..hex.len())
            .step_by(2)
            .map(|i| u8::from_str_radix(&hex[i..i + 2], 16).unwrap())
            .collect();
        for orientation in 0..4 {
            for offset in 0..8 {
                let (pw, ph) = if orientation & 1 == 0 { (h, w) } else { (w, h) };
                let x = 16 + offset;
                let y = 16;
                let (lx, ly) = match orientation {
                    0 => (80 - y - i16::from(w), x),
                    1 => (792 - x - i16::from(w), 80 - y - i16::from(h)),
                    2 => (y, 792 - x - i16::from(h)),
                    _ => (x, y),
                };
                let t = GlyphTarget {
                    buffer: std::ptr::null_mut(),
                    buffer_len: (STRIDE * 80) as u32,
                    width: 792,
                    height: 80,
                    stride: STRIDE as i32,
                    origin_y: 0,
                    rows: 80,
                    clip: Clip {
                        left: 0,
                        top: 0,
                        right: 792,
                        bottom: 792,
                    },
                    orientation,
                    plane: 0,
                    absolute: 0,
                    strip: 1,
                    scanning: 0,
                };
                let start = y as usize * STRIDE + x as usize / 8;
                let span = (usize::from(pw) + offset as usize).div_ceil(8);
                let dst_bytes = span * usize::from(ph);
                let mut a: Vec<_> = (0usize..STRIDE * 80)
                    .map(|i| i.wrapping_mul(0x9e3779b1).rotate_right(11) as u8)
                    .collect();
                let mut b = a.clone();
                Surface::new(&t, &mut a)
                    .unwrap()
                    .draw_placed_bitmap::<true>(&bits, lx, ly, w, h, two);
                Surface::new(&t, &mut b)
                    .unwrap()
                    .draw_bitmap_at(&bits, lx, ly, w, h, two);
                assert_eq!(a, b, "{label} {orientation} {offset}");
                let slot = bits.len().max(dst_bytes).next_multiple_of(64);
                let mut sources = vec![0; slot * BATCH];
                for record in sources.chunks_exact_mut(slot) {
                    for (byte, value) in record.iter_mut().zip(bits.iter().cycle()) {
                        *byte = *value;
                    }
                }
                for cold in [false, true] {
                    let mut times = [[0u64; SAMPLES]; 4];
                    for s in 0..SAMPLES {
                        for k in 0..4 {
                            let method = (s + k) % 4;
                            if cold {
                                // Evict the source set before each batch. Each draw consumes a fresh slot.
                                std::thread_local! {static EVICT: Vec<u8> = vec![17;64<<20];}
                                EVICT.with(|buf| {
                                    black_box(
                                        buf.iter().step_by(64).fold(0u64, |n, v| n + u64::from(*v)),
                                    )
                                });
                            }
                            let now = Instant::now();
                            for i in 0..BATCH {
                                let at = if cold { i * slot } else { 0 };
                                let src = black_box(&sources[at..at + slot]);
                                let dst = black_box(a.as_mut_slice());
                                if method < 2 {
                                    for j in 0..usize::from(ph) {
                                        let row =
                                            &mut dst[start + j * STRIDE..start + j * STRIDE + span];
                                        let data = &src[j * span..][..span];
                                        if method == 0 {
                                            row.copy_from_slice(data)
                                        } else {
                                            for (b, m) in row.iter_mut().zip(data) {
                                                *b &= !m
                                            }
                                        }
                                    }
                                } else {
                                    let mut surface = Surface::new(&t, dst).unwrap();
                                    if method == 2 {
                                        surface.draw_bitmap_at(src, lx, ly, w, h, two)
                                    } else {
                                        surface.draw_placed_bitmap::<true>(src, lx, ly, w, h, two)
                                    }
                                }
                            }
                            times[method][s] = now.elapsed().as_nanos() as u64 / BATCH as u64;
                            black_box(a.iter().fold(0u64, |n, b| n + u64::from(*b)));
                        }
                    }
                    for t in &mut times {
                        t.sort_unstable();
                    }
                    for (i, name) in ["memcpy", "masked", "scalar", "packed"].iter().enumerate() {
                        println!(
                            "{label},{orientation},{offset},{},{dst_bytes},{},{name},{},{},{:.2}",
                            bits.len(),
                            if cold { "cold" } else { "warm" },
                            times[i][15],
                            times[i][29],
                            times[i][15] as f64 / times[0][15] as f64
                        );
                    }
                }
            }
        }
    }
}

// Four 192-pixel rectangles and one 24-pixel tail occupy the entire 792 x 80 strip.
fn full_strip() {
    let mut dst = [0x96; STRIDE * 80];
    let src: Vec<u8> = (0..STRIDE * 80 * 2).map(|i| (i * 157) as u8).collect();
    let t = GlyphTarget {
        buffer: std::ptr::null_mut(),
        buffer_len: dst.len() as u32,
        width: 792,
        height: 80,
        stride: STRIDE as i32,
        origin_y: 0,
        rows: 80,
        clip: Clip {
            left: 0,
            top: 0,
            right: 792,
            bottom: 80,
        },
        orientation: 3,
        plane: 0,
        absolute: 0,
        strip: 1,
        scanning: 0,
    };
    let mut times = [[0u64; SAMPLES]; 4];
    for s in 0..SAMPLES {
        for k in 0..4 {
            let method = (s + k) % 4;
            let now = Instant::now();
            for _ in 0..BATCH {
                let out = black_box(&mut dst[..]);
                let bits = black_box(&src[..]);
                match method {
                    0 => out.copy_from_slice(&bits[..STRIDE * 80]),
                    1 => {
                        for (b, m) in out.iter_mut().zip(bits) {
                            *b &= !m;
                        }
                    }
                    _ => {
                        let mut surface = Surface::new(&t, out).unwrap();
                        for (i, w) in [192u8, 192, 192, 192, 24].into_iter().enumerate() {
                            let data = &bits[i * 192 * 80 / 4..][..usize::from(w) * 80 / 4];
                            let x = i as i16 * 192;
                            if method == 2 {
                                surface.draw_bitmap_at(data, x, 0, w, 80, true)
                            } else {
                                surface.draw_placed_bitmap::<true>(data, x, 0, w, 80, true)
                            }
                        }
                    }
                }
            }
            times[method][s] = now.elapsed().as_nanos() as u64 / BATCH as u64;
            black_box(dst.iter().map(|b| u64::from(*b)).sum::<u64>());
        }
    }
    for row in &mut times {
        row.sort_unstable();
    }
    for (i, label) in ["memcpy", "masked", "scalar", "packed"].iter().enumerate() {
        println!(
            "full-strip,3,0,15840,7920,warm,{label},{},{},{:.2}",
            times[i][15],
            times[i][29],
            times[i][15] as f64 / times[0][15] as f64
        );
    }
}
