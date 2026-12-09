//! Identities of the illustrations in the last completed reader page. The render lock owns this descriptor.
use super::*;

pub(crate) enum Fingerprints {
    Empty,
    One(u32),
    Several(Vec<u32>),
}

impl Fingerprints {
    pub(crate) fn collect(
        count: usize,
        mut at: impl FnMut(usize) -> Result<u32, LoadError>,
    ) -> Result<Self, LoadError> {
        match count {
            0 => Ok(Self::Empty),
            1 => Ok(Self::One(at(0)?)),
            _ => {
                let mut values = Vec::new();
                values
                    .try_reserve_exact(count)
                    .map_err(|_| LoadError::Allocation)?;
                for index in 0..count {
                    values.push(at(index)?);
                }
                Ok(Self::Several(values))
            }
        }
    }

    pub(crate) fn single(&self) -> u32 {
        match self {
            Self::One(value) => *value,
            _ => 0,
        }
    }
}

#[cfg(target_os = "none")]
#[repr(C)]
struct ReaderImages {
    reader: *mut c_void,
    values: *mut u32,
    count: u32,
    layout: u32,
    committed_peer: [u8; 32],
}

#[cfg(target_os = "none")]
extern "C" {
    fn xp_native_reader_images() -> *mut ReaderImages;
}

// The caller holds the render lock and has already admitted this reader's registry.
#[cfg(target_os = "none")]
pub(crate) unsafe fn committed_peer() -> Option<*mut [u8; 32]> {
    let registry = xp_native_reader_images().as_mut()?;
    Some(&raw mut registry.committed_peer)
}

pub(crate) fn publish_peer(_peer: Option<[u8; 32]>) {
    #[cfg(target_os = "none")]
    if let Some(value) = _peer {
        unsafe {
            if let Some(slot) = committed_peer() {
                slot.write(value);
            }
        }
    }
}

// The reader owns the array on a multiple-image page. The scalar lives in ImageReceipt.
pub(crate) fn publish(layout: u32, values: Fingerprints) {
    #[cfg(target_os = "none")]
    unsafe {
        let Some(record) = xp_native_reader_images().as_mut() else {
            return;
        };
        if !record.values.is_null() {
            drop(alloc::boxed::Box::from_raw(ptr::slice_from_raw_parts_mut(
                record.values,
                record.count as usize,
            )));
        }
        record.layout = layout;
        record.values = ptr::null_mut();
        record.count = 0;
        if let Fingerprints::Several(values) = values {
            record.count = values.len() as u32;
            record.values = alloc::boxed::Box::into_raw(values.into_boxed_slice()).cast();
        }
    }
    #[cfg(not(target_os = "none"))]
    let _ = (layout, values);
}

pub(super) fn expected(
    layout: u32,
    index: usize,
    count: usize,
    single: Option<u32>,
) -> Option<u32> {
    if count == 1 && single.is_some() {
        return single;
    }
    #[cfg(target_os = "none")]
    unsafe {
        let record = xp_native_reader_images().as_ref()?;
        if count == 1 {
            return crate::app::reader_image_fingerprint(record.reader, layout);
        }
        if layout == record.layout && count == record.count as usize && index < count {
            return Some(*record.values.add(index));
        }
    }
    #[cfg(not(target_os = "none"))]
    let _ = (layout, index);
    None
}
