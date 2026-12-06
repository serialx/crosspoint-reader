//! A complete cache payload stays borrowed by the band painter until detach.
extern crate alloc;
use super::*;
use alloc::vec::Vec;
use xp_core::assets::image::{cache_path, State};
use xp_core::image::frame::Writer;

#[derive(Clone, Copy)]
pub(crate) struct Placement<'a> {
    pub(crate) path: &'a [u8],
    pub(crate) source: &'a [u8],
    pub(crate) x: i32,
    pub(crate) y: i32,
    pub(crate) width: i32,
    pub(crate) height: i32,
}

impl Placement<'_> {
    pub(crate) unsafe fn placeholder(&self, target: &Target) {
        super::placeholder(target, self.x, self.y, self.width, self.height);
    }

    // The ordinary asset owner retains failed paths. No target pixels are needed for cache creation.
    #[inline(never)]
    pub(crate) unsafe fn decode(&self, mut target: Target) {
        let t = &mut target.glyphs;
        let (screen_width, screen_height) = if t.orientation & 1 == 0 {
            (t.height, t.width)
        } else {
            (t.width, t.height)
        };
        t.buffer = core::ptr::NonNull::<u8>::dangling().as_ptr();
        t.buffer_len = 0;
        t.rows = 0;
        let mut file = core::pin::pin!(File {
            storage: FileStorage {
                words: [MaybeUninit::uninit(); if size_of::<usize>() == 4 { 3 } else { 8 }],
            },
            pinned: PhantomPinned,
        });
        let mut io = Physical {
            target: Some(&target),
            image: Image {
                path: self.path.as_ptr(),
                path_len: self.path.len(),
                source: self.source.as_ptr(),
                source_len: self.source.len(),
                x: self.x,
                y: self.y,
                width: self.width,
                height: self.height,
            },
            file: file.as_mut(),
            cache: c"".as_ptr().cast(),
            initialized: false,
            dither_images: false,
        };
        io.scalar(FileOp::Init, 0);
        io.initialized = true;
        crate::assets::render_image(
            self.path,
            Config {
                x: self.x,
                y: self.y,
                width: self.width,
                height: self.height,
                screen_width,
                screen_height,
                scanning: false,
                intersects: true,
            },
            &mut io,
        );
    }
}

pub(crate) enum LoadError {
    Unavailable,
    Allocation,
}

pub(crate) struct ResidentImage {
    chunks: Vec<Vec<u8>>,
    x: i32,
    y: i32,
    width: usize,
    stride: usize,
    rows_per_chunk: usize,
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
        if stride > 198 || h > 793 || stride * h > 104_544 {
            return Err(LoadError::Unavailable);
        }
        // Keep rows whole, and fit the observed 14,324-byte largest JPEG free block.
        let rows_per_chunk = 8192 / stride;
        let mut chunks = Vec::new();
        chunks
            .try_reserve_exact(h.div_ceil(rows_per_chunk))
            .map_err(|_| LoadError::Allocation)?;
        for row in (0..h).step_by(rows_per_chunk) {
            let len = (h - row).min(rows_per_chunk) * stride;
            let mut bytes = Vec::new();
            bytes
                .try_reserve_exact(len)
                .map_err(|_| LoadError::Allocation)?;
            bytes.resize(len, 0);
            if io.read(&mut bytes) != len {
                return Err(LoadError::Unavailable);
            }
            chunks.push(bytes);
        }
        Ok(Self {
            chunks,
            x,
            y,
            width: w,
            stride,
            rows_per_chunk,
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
        for (i, chunk) in self.chunks.iter().enumerate() {
            let y = self.y + (i * self.rows_per_chunk) as i32;
            for (dy, row) in chunk.chunks_exact(self.stride).enumerate() {
                writer.packed_row(self.x, y + dy as i32, self.width as i32, row);
            }
        }
    }
}
