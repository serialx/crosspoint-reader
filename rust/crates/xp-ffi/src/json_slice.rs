//! Native borrowers retain the complete input unchanged while using these views.
use crate::json::Value;
use core::{ffi::c_void, slice};
use xp_core::json::reader::{self, Kind};

#[repr(C)]
#[derive(Clone, Copy)]
pub struct View {
    data: *const u8,
    len: usize,
    kind: u32,
}

impl View {
    pub(super) fn new(v: Value<'_>) -> Self {
        Self {
            data: v.bytes.as_ptr(),
            len: v.bytes.len(),
            kind: if v.bytes.is_empty() {
                0
            } else {
                crate::json::Span::kind(v.kind) | ((v.legacy_strings as u32) << 31)
            },
        }
    }

    pub(super) unsafe fn value<'a>(self) -> Value<'a> {
        let kind = match self.kind & 0x7fff_ffff {
            1 => Kind::Object,
            2 => Kind::Array,
            3 => Kind::String,
            4 => Kind::Number,
            5 => Kind::Bool(true),
            6 => Kind::Bool(false),
            _ => Kind::Null,
        };
        let bytes = if self.len == 0 {
            &[]
        } else {
            slice::from_raw_parts(self.data, self.len)
        };
        Value {
            kind,
            bytes,
            legacy_strings: self.kind >> 31 != 0,
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn xp_json_slice_document(
    data: *const u8,
    len: usize,
    root: &mut View,
) -> bool {
    if data.is_null() {
        return false;
    }
    let Ok(value) = Value::parse(slice::from_raw_parts(data, len), reader::MAX_DEPTH) else {
        return false;
    };
    *root = View::new(value);
    true
}

#[no_mangle]
pub unsafe extern "C" fn xp_json_slice_member(parent: View, key: *const u8, len: usize) -> View {
    View::new(parent.value().member(slice::from_raw_parts(key, len)))
}

#[no_mangle]
pub unsafe extern "C" fn xp_json_slice_next(
    parent: View,
    cursor: &mut usize,
    value: &mut View,
) -> bool {
    let arr = parent.value();
    if arr.kind != Kind::Array {
        return false;
    }
    let Some(mut rest) = arr.bytes.get((*cursor).max(1)..) else {
        return false;
    };
    let Some(item) = arr.take_value(&mut rest) else {
        return false;
    };
    *cursor = arr.bytes.len() - rest.len();
    *value = View::new(item);
    true
}

#[no_mangle]
pub unsafe extern "C" fn xp_json_slice_integer(view: View, out: &mut i64) -> bool {
    let Some(n) = view.value().integer() else {
        return false;
    };
    *out = n;
    true
}

#[no_mangle]
pub unsafe extern "C" fn xp_json_slice_text(
    view: View,
    ctx: *mut c_void,
    append: unsafe extern "C" fn(*mut c_void, *const u8, usize),
) {
    let _ = view.value().cstring(|p| append(ctx, p.as_ptr(), p.len()));
}

#[no_mangle]
pub unsafe extern "C" fn xp_json_slice_count(parent: View) -> usize {
    let v = parent.value();
    match v.kind {
        Kind::Object => {
            let mut count = 0;
            let _ = v.unique_members(|_, _| {
                count += 1;
                Ok(())
            });
            count
        }
        Kind::Array => v.elements().count(),
        _ => 0,
    }
}

#[no_mangle]
pub unsafe extern "C" fn xp_json_slice_pair(
    parent: View,
    cursor: &mut usize,
    key_out: &mut View,
    value_out: &mut View,
) -> bool {
    let object = parent.value();
    if object.kind != Kind::Object {
        return false;
    }
    while let Some(mut rest) = object.bytes.get((*cursor).max(1)..) {
        let (Some(key), Some(mut value)) =
            (object.take_value(&mut rest), object.take_value(&mut rest))
        else {
            return false;
        };
        *cursor = object.bytes.len() - rest.len();
        let mut seen = false;
        for (other, candidate) in object.members() {
            if other.bytes.as_ptr() == key.bytes.as_ptr() {
                continue;
            }
            if key.same_key(other) != Ok(true) {
                continue;
            }
            if other.bytes.as_ptr() < key.bytes.as_ptr() {
                seen = true;
                break;
            }
            value = candidate;
        }
        if !seen {
            *key_out = View::new(key);
            *value_out = View::new(value);
            return true;
        }
    }
    false
}

/// # Safety
/// The license is readable for len bytes. The SDK supplies its own depth cap.
#[no_mangle]
pub unsafe extern "C" fn xp_json_license_document(
    data: *const u8,
    len: usize,
    depth: usize,
) -> bool {
    if data.is_null() {
        return false;
    }
    let raw = slice::from_raw_parts(data, len);
    reader::sdk_document(
        reader::SliceLexer::new(raw),
        depth,
        &mut crate::json::Select::default(),
    )
    .is_ok()
}

/// # Safety
/// The input is readable for len bytes. The synchronous sink copies each span.
#[no_mangle]
pub unsafe extern "C" fn xp_json_write_string(
    data: *const u8,
    len: usize,
    ctx: *mut c_void,
    append: unsafe extern "C" fn(*mut c_void, *const u8, usize),
) {
    let raw = if len == 0 {
        &[]
    } else {
        slice::from_raw_parts(data, len)
    };
    let _ = xp_core::json::write_string(raw, |p| {
        append(ctx, p.as_ptr(), p.len());
        Ok::<_, core::convert::Infallible>(())
    });
}
