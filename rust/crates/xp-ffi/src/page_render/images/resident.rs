//! A complete cache payload stays borrowed by the band painter until detach.
extern crate alloc;
use super::*;
use alloc::vec::Vec;
use xp_core::assets::image::{cache_path, State};
use xp_core::image::frame::Writer;

#[derive(Clone, Copy)]
pub(crate) struct Placement<'a> {
    pub(crate) on_screen: bool,
    pub(crate) path: &'a [u8],
    pub(crate) source: &'a [u8],
    pub(crate) x: i32,
    pub(crate) y: i32,
    pub(crate) width: i32,
    pub(crate) height: i32,
}

impl<'a> Placement<'a> {
    #[inline(never)]
    pub(crate) fn read_page(arena: &'a [u8], left: i32, top: i32) -> Result<Vec<Self>, LoadError> {
        let page = xp_core::page::Page::open(arena).map_err(|_| LoadError::Unavailable)?;
        let target =
            unsafe { crate::page_render::gray::snapshot() }.ok_or(LoadError::Unavailable)?;
        let (w, h) = if target.glyphs.orientation & 1 == 0 {
            (528, 792)
        } else {
            (792, 528)
        };
        let mut placements = Vec::new();
        for index in 0..page.element_count() {
            let element = page.element(index).map_err(|_| LoadError::Unavailable)?;
            if element.tag().map_err(|_| LoadError::Unavailable)? != 2 {
                continue;
            }
            let (path, source, width, height) =
                element.image().map_err(|_| LoadError::Unavailable)?;
            let (x, y) = element.position().map_err(|_| LoadError::Unavailable)?;
            let (x, y) = (left + i32::from(x), top + i32::from(y));
            let (width, height) = (i32::from(width), i32::from(height));
            if width <= 0 || height <= 0 {
                return Err(LoadError::Unavailable);
            }
            placements
                .try_reserve(1)
                .map_err(|_| LoadError::Allocation)?;
            placements.push(Placement {
                on_screen: x >= 0 && y >= 0 && x + width <= w && y + height <= h,
                path,
                source,
                x,
                y,
                width,
                height,
            });
        }
        if placements.is_empty() {
            return Err(LoadError::Unavailable);
        }
        Ok(placements)
    }

    #[inline(never)]
    pub(crate) fn decode_missing(placements: &[Self]) -> Result<(), LoadError> {
        let mut target =
            unsafe { crate::page_render::gray::snapshot() }.ok_or(LoadError::Unavailable)?;
        for p in placements {
            if p.on_screen && unsafe { super::needs_decode(p.path, p.width, p.height) } {
                unsafe { p.decode(&mut target)? };
            }
        }
        Ok(())
    }

    pub(crate) unsafe fn placeholder(&self, target: &Target) {
        super::placeholder(target, self.x, self.y, self.width, self.height);
    }

    // The ordinary asset owner retains failed paths. No target pixels are needed for cache creation.
    #[inline(never)]
    pub(crate) unsafe fn decode(&self, target: &mut Target) -> Result<(), LoadError> {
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
            target: Some(target),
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
            shortage: false,
            retry_shortage: true,
            dither_images: false,
            write_cache: true,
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
        if io.shortage {
            Err(LoadError::Allocation)
        } else {
            Ok(())
        }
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
    #[inline(never)]
    pub(crate) fn load_page(
        placements: &[Placement<'_>],
        max_bytes: usize,
    ) -> Result<Vec<Self>, LoadError> {
        let mut images = Vec::new();
        images
            .try_reserve_exact(placements.len())
            .map_err(|_| LoadError::Allocation)?;
        let mut remaining = max_bytes;
        for p in placements {
            let image = ResidentImage::load(p, remaining)?;
            remaining -= image.payload_bytes();
            images.push(image);
        }
        Ok(images)
    }

    pub(crate) fn generation(images: &[Self]) -> u32 {
        let mut hash = 2166136261u32;
        for image in images {
            for value in [image.width as u32, image.bottom as u32, image.stride as u32] {
                hash = (hash ^ value).wrapping_mul(16_777_619);
            }
            for chunk in &image.chunks {
                for byte in chunk {
                    hash = (hash ^ u32::from(*byte)).wrapping_mul(16_777_619);
                }
            }
        }
        hash
    }

    fn payload_bytes(&self) -> usize {
        self.stride * (self.bottom - self.y) as usize
    }

    fn load(placement: &Placement<'_>, remaining: usize) -> Result<Self, LoadError> {
        let Placement {
            path,
            x,
            y,
            width,
            height,
            ..
        } = *placement;
        if !placement.on_screen {
            // The asset renderer skips an image extending beyond the logical screen.
            return Ok(Self {
                chunks: Vec::new(),
                x,
                y,
                width: 0,
                stride: 0,
                rows_per_chunk: 0,
                bottom: y,
            });
        }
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
            shortage: false,
            retry_shortage: true,
            dither_images: false,
            write_cache: true,
        };
        io.scalar(FileOp::Init, 0);
        io.initialized = true;
        if !io.open_cache(&path) {
            return Err(LoadError::Unavailable);
        }
        let (w, h) = State::header(&mut io, width, height).ok_or(LoadError::Unavailable)?;
        let stride = w.div_ceil(4);
        if stride > 198 || h > 793 || stride * h > remaining {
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
        super::preserve_polarity(
            target,
            self.x,
            self.y,
            self.width as i32,
            self.bottom - self.y,
        );
    }
}
