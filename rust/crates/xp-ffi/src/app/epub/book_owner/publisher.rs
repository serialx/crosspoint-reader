//! The font registry borrows this open book until ReaderBook::close.
use super::{queries::items, File, ReaderBook, Text, Vec};
use crate::font_vector::publisher;
use core::{ffi::c_void, ptr::NonNull};

impl ReaderBook {
    fn publisher_faces(&mut self) -> Option<Vec<(u32, u8)>> {
        let mut path = Text::default();
        path.assign_parts(&[self.cache_path.bytes(), b"/css_fonts.cache"])
            .ok()?;
        if unsafe { (self.resources.path_exists)(path.wire()) } == 0 {
            return None;
        }
        let file = File::open(self.cache.file.leaves, &path, c"CSS")?;
        let mut header = [0; 2];
        if !file.read(&mut header)
            || header[0] != xp_core::css::CACHE_VERSION
            || !(1..=32).contains(&header[1])
        {
            return None;
        }
        let count = usize::from(header[1]);
        let mut faces = Vec::new();
        faces.try_reserve_exact(count).ok()?;
        let mut paths = Vec::new();
        paths.try_reserve_exact(count).ok()?;
        let mut href = [0; 255];
        for _ in 0..count {
            let mut record = [0; 6];
            if !file.read(&mut record) || record[4] > 3 || record[5] == 0 {
                return None;
            }
            let bytes = &mut href[..usize::from(record[5])];
            if !file.read(bytes) {
                return None;
            }
            let family = u32::from_le_bytes(record[..4].try_into().ok()?);
            let path = items(self).normalize(bytes)?;
            if family != 0 && !path.is_empty() {
                faces.push((family, record[4]));
                paths.push(path);
            }
        }
        self.publisher_paths = paths;
        Some(faces)
    }

    pub(in crate::app::epub) unsafe fn open_publisher(raw: NonNull<c_void>) {
        let book = unsafe { &mut *raw.cast::<Self>().as_ptr() };
        let Some(faces) = book.publisher_faces() else {
            return;
        };
        if faces.is_empty() {
            return;
        }
        let owner = book.resources.font_owner.get().cast();
        let reader = publisher::Reader {
            context: raw.as_ptr(),
            size,
            read,
            fallback,
        };
        if !unsafe { publisher::open(owner, reader, &faces) } {
            book.publisher_paths = Vec::new();
        }
    }
}

unsafe fn size(raw: *mut c_void, index: usize) -> usize {
    let book = unsafe { &*raw.cast::<ReaderBook>() };
    book.publisher_paths
        .get(index)
        .and_then(|path| items(book).size(path))
        .unwrap_or(0) as usize
}

unsafe fn read(raw: *mut c_void, index: usize, output: &mut [u8]) -> bool {
    let book = unsafe { &*raw.cast::<ReaderBook>() };
    let Some(path) = book.publisher_paths.get(index) else {
        return false;
    };
    unsafe extern "C" fn append(raw: *mut c_void, bytes: *const u8, len: usize) -> u8 {
        let remaining = unsafe { &mut *raw.cast::<&mut [u8]>() };
        if len > remaining.len() {
            return 0;
        }
        if len != 0 {
            let (head, tail) = core::mem::take(remaining).split_at_mut(len);
            unsafe { core::ptr::copy_nonoverlapping(bytes, head.as_mut_ptr(), len) };
            *remaining = tail;
        }
        1
    }
    let mut remaining = output;
    unsafe {
        items(book).stream(
            path,
            1024,
            false,
            append,
            core::ptr::addr_of_mut!(remaining).cast(),
        ) && remaining.is_empty()
    }
}

unsafe fn fallback(raw: *mut c_void, points: u8) -> i32 {
    let book = unsafe { &*raw.cast::<ReaderBook>() };
    let owner = book.resources.font_owner;
    let leaves = book.cache.file.leaves;
    let settings = unsafe { leaves.settings(owner, true) };
    let scale = f32::from(points) / f32::from(settings.font_size.max(1));
    let id = unsafe {
        crate::font_sd::catalog::variant(owner.get().cast(), settings.font, scale)
            .unwrap_or_else(|| leaves.font_variant(owner, settings.font, scale))
    };
    if id == 0 {
        settings.font
    } else {
        id
    }
}
