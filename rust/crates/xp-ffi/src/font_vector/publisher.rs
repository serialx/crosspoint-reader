//! Open-book font lifetime. The CSS owner lends normalized face indices and
//! the ZIP owner fills a checked PSRAM slice. No path or archive handle escapes.
use super::*;

const MAX_BYTES: usize = 4 * 1024 * 1024;
const HEADROOM: usize = 512 * 1024;
const SLOTS: usize = 5; // Three word fonts, a block font and a drop cap.

#[derive(Clone, Copy)]
pub(crate) struct Reader {
    pub context: *mut c_void,
    pub size: unsafe fn(*mut c_void, usize) -> usize,
    pub read: unsafe fn(*mut c_void, usize, &mut [u8]) -> bool,
    pub fallback: unsafe fn(*mut c_void, u8) -> i32,
}

struct Embedded {
    hash: u32,
    indices: [Option<usize>; 4],
    attempted: bool,
    bytes: [(*mut u8, usize); 4],
}

impl Embedded {
    unsafe fn sources(&self) -> [Source<'static>; 4] {
        self.bytes.map(|(data, size)| {
            if data.is_null() {
                Source::Missing
            } else {
                Source::Resident(slice::from_raw_parts(data, size))
            }
        })
    }
    unsafe fn read(&mut self, reader: Reader) {
        if self.attempted {
            return;
        }
        self.attempted = true;
        for (dest, index) in self.bytes.iter_mut().zip(self.indices) {
            let Some(index) = index else {
                continue;
            };
            let size = (reader.size)(reader.context, index);
            if !(1..=MAX_BYTES).contains(&size) || Heap.largest_psram() < size + HEADROOM {
                continue;
            }
            let data = xp_native_sd_allocate(size, 3);
            if data.is_null() {
                continue;
            }
            ptr::write_bytes(data, 0, size);
            if (reader.read)(reader.context, index, slice::from_raw_parts_mut(data, size)) {
                *dest = (data, size);
            } else {
                xp_native_sd_free(data, true);
            }
        }
    }
}

#[derive(Clone, Copy)]
struct Loaded {
    handle: Handle,
    family: usize,
    fallback: i32,
}

const EMPTY: Loaded = Loaded {
    handle: Handle::EMPTY,
    family: 0,
    fallback: 0,
};
struct Book {
    reader: Reader,
    families: Array<Embedded>,
    loaded: [Loaded; SLOTS],
    clock: u32,
}

fn font_id(hash: u32, points: u8) -> i32 {
    let value = hash
        .to_le_bytes()
        .into_iter()
        .chain([points])
        .fold(2166136261u32, |h, b| {
            (h ^ u32::from(b)).wrapping_mul(16777619)
        });
    let id = (value ^ 0x424b4600) as i32;
    if id == 0 {
        1
    } else {
        id
    }
}

/// # Safety
/// The serialized book and its callbacks outlive close(). Each index is the
/// position of a normalized @font-face in the same immutable CSS table.
pub(crate) unsafe fn open(owner: *const Owner, reader: Reader, faces: &[(u32, u8)]) -> bool {
    close(owner);
    if faces.is_empty() {
        return true;
    }
    let book = xp_native_sd_allocate(mem::size_of::<Book>(), 0).cast::<Book>();
    if book.is_null() {
        return false;
    }
    book.write(Book {
        reader,
        families: Array::new(),
        loaded: [EMPTY; SLOTS],
        clock: 0,
    });
    (*state(owner)).book = book.cast();
    let families = &mut (*book).families;
    for (index, &(hash, role)) in faces.iter().enumerate() {
        if role > 3 {
            continue;
        }
        let pos = match families.values().iter().position(|f| f.hash == hash) {
            Some(i) => i,
            None => {
                let i = families.values().len();
                let new = Embedded {
                    hash,
                    indices: [None; 4],
                    attempted: false,
                    bytes: [(ptr::null_mut(), 0); 4],
                };
                if families.push(new, &METADATA).is_err() {
                    close(owner);
                    return false;
                }
                i
            }
        };
        families.values_mut()[pos].indices[role as usize].get_or_insert(index);
    }
    for family in families.values_mut() {
        if let Some(i) = family.indices.iter().position(Option::is_some) {
            family.indices.swap(0, i);
        }
    }
    true
}

pub(crate) unsafe fn close(owner: *const Owner) {
    let book = (*state(owner)).book.cast::<Book>();
    if book.is_null() {
        return;
    }
    (*state(owner)).book = ptr::null_mut();
    for item in (*book).loaded {
        if item.handle.id != 0 {
            (*owner.cast_mut()).registry.remove(item.handle.id);
            free(item.handle.face);
        }
    }
    for f in (*book).families.values() {
        for (data, _) in f.bytes {
            if !data.is_null() {
                xp_native_sd_free(data, true);
            }
        }
    }
    (*book).families.release(&METADATA);
    xp_native_sd_free(book.cast(), false);
}

pub(crate) unsafe fn handles<'a>(s: *const State) -> impl Iterator<Item = Handle> + 'a {
    (*s).book
        .cast::<Book>()
        .as_ref()
        .into_iter()
        .flat_map(|b| b.loaded.iter().map(|item| item.handle))
}

pub(super) unsafe fn sources(s: *const State, id: i32) -> Option<[Source<'static>; 4]> {
    let book = (*s).book.cast::<Book>().as_ref()?;
    let entry = book.loaded.iter().find(|e| e.handle.id == id && id != 0)?;
    Some(book.families.values()[entry.family].sources())
}

pub(crate) unsafe fn fallback(owner: *const Owner, id: i32) -> Option<i32> {
    let book = (*state(owner)).book.cast::<Book>().as_ref()?;
    book.loaded
        .iter()
        .find(|item| item.handle.id == id && id != 0)
        .map(|item| item.fallback)
}

unsafe fn load(owner: *const Owner, family: usize, points: u8) -> i32 {
    let book = (*state(owner)).book.cast::<Book>();
    let reader = (*book).reader;
    let id = font_id((*book).families.values()[family].hash, points);
    let fallback = (reader.fallback)(reader.context, points);
    (*book).clock = (*book).clock.wrapping_add(1);
    let now = (*book).clock;
    if let Some(item) = (*book).loaded.iter_mut().find(|i| i.handle.id == id) {
        item.handle.used = now;
        item.fallback = fallback;
        return id;
    }
    if (*owner).registry.contains(id) {
        return 0;
    }
    let f = &mut (*book).families.values_mut()[family];
    f.read(reader);
    if f.bytes[0].0.is_null() {
        return 0;
    }
    let bytes = f.sources();
    let index = (*book)
        .loaded
        .iter()
        .enumerate()
        .min_by_key(|(_, i)| i.handle.used)
        .unwrap()
        .0;
    let old = mem::replace(&mut (*book).loaded[index], EMPTY);
    if old.handle.id != 0 {
        (*owner.cast_mut()).registry.remove(old.handle.id);
        free(old.handle.face);
    }
    let Some(mut handle) = register(
        owner,
        id,
        points,
        64 * 1024,
        512,
        false,
        bytes,
        ptr::null_mut(),
    ) else {
        return 0;
    };
    handle.used = now;
    (*book).loaded[index] = Loaded {
        handle,
        family,
        fallback,
    };
    id
}

pub(crate) unsafe fn resolve(owner: *const Owner, family: u32, reader_size: u8, scale: f32) -> i32 {
    let Some(book) = (*state(owner)).book.cast::<Book>().as_ref() else {
        return 0;
    };
    let Some(index) = book.families.values().iter().position(|f| f.hash == family) else {
        return 0;
    };
    let size = ((f32::from(reader_size) * scale + 0.5) as u8).clamp(6, 72);
    load(owner, index, size)
}

pub(super) unsafe fn identify(owner: *const Owner, id: i32) -> Option<(usize, u8)> {
    let book = (*state(owner)).book.cast::<Book>().as_ref()?;
    book.families
        .values()
        .iter()
        .enumerate()
        .find_map(|(index, f)| {
            (6..=72)
                .find(|&p| font_id(f.hash, p) == id)
                .map(|size| (index, size))
        })
}

pub(super) unsafe fn ensure(owner: *const Owner, id: i32) -> bool {
    identify(owner, id).is_some_and(|(index, size)| load(owner, index, size) != 0)
}

#[cfg(not(feature = "app-test"))]
pub(super) unsafe fn companion_id(owner: *const Owner, id: i32) -> Option<i32> {
    let (index, points) = identify(owner, id)?;
    let book = (*state(owner)).book.cast::<Book>().as_ref()?;
    let size = ((f32::from(points) * 0.8 + 0.5) as u8).clamp(6, 72);
    Some(font_id(book.families.values().get(index)?.hash, size))
}
pub(super) unsafe fn variant(owner: *const Owner, id: i32, scale: f32) -> Option<i32> {
    let (index, points) = identify(owner, id)?;
    let size = ((f32::from(points) * scale + 0.5) as u8).clamp(6, 72);
    Some(load(owner, index, size))
}
