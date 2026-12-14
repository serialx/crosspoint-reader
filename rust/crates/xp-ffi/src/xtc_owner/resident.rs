extern crate alloc;

use super::{services, state, Owner, XpXtcOwnerStorage};
use alloc::{boxed::Box, vec::Vec};
use core::{ptr, slice};
use xp_core::{book_io::xtc_reader, glyph::GlyphTarget, xtc};

const CHUNK: usize = 8192;
const MAX_BYTES: usize = 104544;

pub struct Resident {
    chunks: Vec<Vec<u8>>,
    width: u16,
    height: u16,
    depth: u8,
}

/// # Safety
/// The owner and its HAL file are exclusively borrowed. A non-null generation
/// points to a writable seed, disjoint from the owner, for the source identity.
#[no_mangle]
#[optimize(speed)]
pub unsafe extern "C" fn xp_xtc_resident_load(
    storage: *mut XpXtcOwnerStorage,
    index: u32,
    generation: *mut u32,
) -> *mut Resident {
    let owner = storage.cast::<Owner>();
    let state = state(owner);
    let io = services(owner);
    let (width, height, depth) = (state.width.get(), state.height.get(), state.depth.get());
    let size = xtc::bitmap_size(width, height, depth) as usize;
    if size == 0 {
        state.error.set(xtc::CORRUPTED_HEADER);
        return ptr::null_mut();
    }
    let mut chunks = Vec::new();
    // Panel-size pages admit fragmented heap. Larger source pages retain stock's single allocation.
    let chunk_size = if size > MAX_BYTES { size } else { CHUNK };
    if chunks.try_reserve_exact(size.div_ceil(chunk_size)).is_err() {
        state.error.set(xtc_reader::MEMORY_ERROR);
        return ptr::null_mut();
    }
    let mut memory_failure = false;
    let read = xtc_reader::load_with(state, &io, index, size, |payload| {
        if payload != size {
            return -1;
        }
        for start in (0..size).step_by(chunk_size) {
            let n = chunk_size.min(size - start);
            let mut chunk = Vec::new();
            if chunk.try_reserve_exact(n).is_err() {
                memory_failure = true;
                return -1;
            }
            if (io.read)(io.context, chunk.as_mut_ptr(), n) != n as i32 {
                return -1;
            }
            chunk.set_len(n);
            chunks.push(chunk);
        }
        size as i32
    });
    if read != size {
        if memory_failure {
            state.error.set(xtc_reader::MEMORY_ERROR);
        }
        return ptr::null_mut();
    }
    if let Some(seed) = generation.as_mut() {
        let mut digest = *seed ^ index;
        for byte in width
            .to_le_bytes()
            .into_iter()
            .chain(height.to_le_bytes())
            .chain([depth])
            .chain(chunks.iter().flatten().copied())
        {
            digest = (digest ^ u32::from(byte)).wrapping_mul(16_777_619);
        }
        *seed = digest;
    }
    crate::app::stable_owner::allocate(|p: *mut Resident| {
        p.write(Resident {
            chunks,
            width,
            height,
            depth,
        })
    })
    .map_or_else(
        || {
            state.error.set(xtc_reader::MEMORY_ERROR);
            ptr::null_mut()
        },
        Box::into_raw,
    )
}

/// # Safety
/// The page is resident and alive. The target owns this band's disjoint writable span.
#[no_mangle]
#[optimize(speed)]
pub unsafe extern "C" fn xp_xtc_resident_paint(page: &Resident, t: &GlyphTarget, pass: u8) -> bool {
    if !t.valid() || t.buffer.is_null() || t.strip == 0 || pass > 2 {
        return false;
    }
    let frame = slice::from_raw_parts_mut(t.buffer, t.buffer_len as usize);
    // The large-page buffer is contiguous and may exceed a normal chunk.
    let single = (page.chunks.len() == 1).then(|| page.chunks[0].as_slice());
    xp_ui::boot::xtc_band(
        t,
        frame,
        |i| match single {
            Some(bytes) => bytes[i],
            None => page.chunks[i / CHUNK][i % CHUNK],
        },
        [page.width, page.height],
        page.depth,
        pass,
    )
}

/// # Safety
/// The caller returns one successful load after detaching its display source.
#[no_mangle]
pub unsafe extern "C" fn xp_xtc_resident_drop(page: *mut Resident) {
    drop(Box::from_raw(page));
}
