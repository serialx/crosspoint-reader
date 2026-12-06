//! A complete cache payload stays borrowed by the band painter until detach.
extern crate alloc;
use super::*;
use alloc::vec::Vec;
use xp_core::assets::image::{cache_path, State};
use xp_core::image::frame::Writer;

pub(crate) enum LoadError {
    Unavailable,
    Allocation,
}

pub(crate) struct ResidentImage {
    pixels: Vec<u8>,
    x: i32,
    y: i32,
    width: usize,
    stride: usize,
    pub(crate) bottom: i32,
}

impl ResidentImage {
    pub(crate) fn load(
        path: &[u8],
        x: i32,
        y: i32,
        width: i32,
        height: i32,
    ) -> Result<Self, LoadError> {
        let path = cache_path(path).ok_or(LoadError::Allocation)?;
        let mut file = core::pin::pin!(File {
            storage: FileStorage {
                words: [MaybeUninit::uninit(); if size_of::<usize>() == 4 { 3 } else { 8 }]
            },
            pinned: PhantomPinned,
        });
        let mut io = Physical {
            target: None,
            image: probe_image(&path),
            file: file.as_mut(),
            cache: path.as_ptr(),
            initialized: false,
            dither_images: false,
        };
        io.scalar(FileOp::Init, 0);
        io.initialized = true;
        if !io.open_cache(&path) {
            return Err(LoadError::Unavailable);
        }
        let (w, h) = State::header(&mut io, width, height).ok_or(LoadError::Unavailable)?;
        let stride = w.div_ceil(4);
        let len = stride * h;
        if len > 8192 {
            return Err(LoadError::Unavailable);
        }
        let mut pixels = Vec::new();
        pixels
            .try_reserve_exact(len)
            .map_err(|_| LoadError::Allocation)?;
        pixels.resize(len, 0);
        if io.read(&mut pixels) != len {
            return Err(LoadError::Unavailable);
        }
        Ok(Self {
            pixels,
            x,
            y,
            width: w,
            stride,
            bottom: y + h as i32,
        })
    }

    pub(crate) unsafe fn paint(&self, target: &Target, dither: bool) {
        let g = &target.glyphs;
        if dither && g.plane != 0 {
            return;
        }
        let mut writer = Writer::new(ImageTarget {
            data: g.buffer,
            len: g.buffer_len as usize,
            stride: g.stride,
            origin: g.origin_y,
            rows: g.rows,
            width: g.width,
            height: g.height,
            mode: if dither {
                xp_core::image::frame::MODE_DITHER_BW
            } else {
                g.plane
            },
            orientation: g.orientation,
            absolute: g.absolute,
        });
        for (dy, row) in self.pixels.chunks_exact(self.stride).enumerate() {
            writer.packed_row(self.x, self.y + dy as i32, self.width as i32, row);
        }
    }
}
