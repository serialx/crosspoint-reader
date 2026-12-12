// Link the production Rust writers to the host models of the S3 kernels.
#[path = "../../rust/crates/xp-core/src/image/accelerated.rs"]
mod accelerated;
#[path = "../../rust/crates/xp-core/src/image/frame.rs"]
mod frame;
use frame::{Target, Writer};
use std::vec::Vec;

fn compare(width: usize, orientation: u8, mode: u8, absolute: u8) {
    let mut reference = [0xa5; 11 * 80];
    let mut levels = reference;
    let mut replay = reference;
    let target = Target {
        data: reference.as_mut_ptr(),
        len: reference.len(),
        stride: 11,
        width: 88,
        height: 80,
        origin: 0,
        rows: 80,
        orientation,
        mode,
        absolute,
    };
    let mut writer = unsafe { Writer::new(target) };
    let out = Target {
        data: levels.as_mut_ptr(),
        ..target
    };
    let out = unsafe { Writer::new(out) };
    let stride = width.div_ceil(4);
    let mut pixels = vec![0; stride * 23];
    let mut batch = accelerated::Levels::default();
    for (i, packed) in pixels.chunks_exact_mut(stride).enumerate() {
        let y = 5 + i as i32;
        let line = batch.row(&out, 3, y, width as i32).unwrap();
        for (x, gray) in line.iter_mut().enumerate() {
            *gray = (x * 79 + i * 23) as u8;
            packed[x / 4] |= frame::dither(*gray, x as i32 + 3, y) << (6 - 2 * (x % 4));
        }
        accelerated::dither(line, 3, y);
        writer.packed_row(3, y, width as i32, packed);
    }
    batch.flush(&out, 3, width as i32);
    let cache = Target {
        data: replay.as_mut_ptr(),
        ..target
    };
    assert!(unsafe { accelerated::replay(&cache, 3, 5, width, &pixels) });
    assert_eq!(reference, levels);
    assert_eq!(reference, replay);
}

fn main() {
    for width in 1..=77 {
        for orientation in [0, 2] {
            for mode in 0..=2 {
                for absolute in 0..=1 {
                    compare(width, orientation, mode, absolute);
                }
            }
        }
    }
    let mut gray = [0; 3];
    accelerated::rgb(&[255, 0, 0, 0, 255, 0, 0, 0, 255], &mut gray);
    assert_eq!(gray, [76, 149, 28]);
}
