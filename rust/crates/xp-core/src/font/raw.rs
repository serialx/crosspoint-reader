//! Borrowed mirrors of EpdFontData.h; layout checked on host and C3.

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Glyph {
    pub width: u8,
    pub height: u8,
    pub advance_x: u16,
    pub left: i16,
    pub top: i16,
    pub data_length: u16,
    pub data_offset: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct BuiltinGlyph {
    pub width: u8,
    pub height: u8,
    pub advance_x: u16,
    pub left: i8,
    pub top: i8,
    pub data_offset: u16,
}
const _: () = assert!(core::mem::size_of::<BuiltinGlyph>() == 8);

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Group {
    pub compressed_offset: u32,
    pub compressed_size: u32,
    pub uncompressed_size: u32,
    pub glyph_count: u16,
    pub first_glyph_index: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Interval {
    pub first: u32,
    pub last: u32,
    pub offset: u32,
}

#[repr(C, packed)]
#[derive(Clone, Copy, Debug)]
pub struct KernClass {
    pub codepoint: u16,
    pub class_id: u8,
}

#[repr(C, packed)]
#[derive(Clone, Copy, Debug)]
pub struct Ligature {
    pub pair: u32,
    pub ligature_cp: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct FontData {
    pub bitmap: *const u8,
    pub glyph: *const Glyph,
    pub intervals: *const Interval,
    pub interval_count: u32,
    pub advance_y: u8,
    pub ascender: i32,
    pub descender: i32,
    pub is2_bit: bool,
    pub compact: bool,
    pub groups: *const Group,
    pub group_count: u16,
    pub glyph_to_group: *const u16,
    pub kern_left_classes: *const KernClass,
    pub kern_right_classes: *const KernClass,
    pub kern_left_codepoints: *const u16,
    pub kern_left_class_ids: *const u8,
    pub kern_right_codepoints: *const u16,
    pub kern_right_class_ids: *const u8,
    pub kern_matrix: *const i8,
    pub kern_row_offsets: *const u16,
    pub kern_sparse_cols: *const u8,
    pub kern_sparse_values: *const i8,
    pub kern_left_entry_count: u16,
    pub kern_right_entry_count: u16,
    pub kern_left_class_count: u8,
    pub kern_right_class_count: u8,
    pub ligature_pairs: *const Ligature,
    pub ligature_pair_count: u32,
    pub glyph_miss_handler:
        Option<unsafe extern "C" fn(*mut core::ffi::c_void, u32) -> *const Glyph>,
    pub glyph_miss_ctx: *mut core::ffi::c_void,
    pub coverage_handler: Option<unsafe extern "C" fn(*mut core::ffi::c_void, u32) -> bool>,
    pub vector_bitmap_handler:
        Option<unsafe extern "C" fn(*mut core::ffi::c_void, *const Glyph) -> *const u8>,
    pub kern_handler: Option<unsafe extern "C" fn(*mut core::ffi::c_void, u32, u32) -> i8>,
}

#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct Advance {
    pub codepoint: u32,
    pub advance_x: u16,
}

#[repr(C, packed)]
#[derive(Clone, Copy, Debug)]
pub struct BmpInterval {
    pub first: u16,
    pub last: u16,
    pub offset: u16,
}

impl FontData {
    /// The address identifies the original record even when its metrics are decoded.
    /// # Safety
    /// The index belongs to this live font table.
    #[inline]
    #[optimize(speed)]
    pub unsafe fn record(&self, index: usize) -> *const core::ffi::c_void {
        if !self.compact {
            unsafe { self.glyph.add(index).cast() }
        } else {
            unsafe { self.glyph.cast::<BuiltinGlyph>().add(index).cast() }
        }
    }

    /// # Safety
    /// This is a live record of this face, or a full glyph from its callback.
    #[inline]
    #[optimize(speed)]
    pub unsafe fn decode(&self, record: *const core::ffi::c_void) -> Glyph {
        if !self.compact {
            return unsafe { record.cast::<Glyph>().read() };
        }
        let g = unsafe { &*record.cast::<BuiltinGlyph>() };
        let pixels = u16::from(g.width) * u16::from(g.height);
        Glyph {
            width: g.width,
            height: g.height,
            advance_x: g.advance_x,
            left: g.left.into(),
            top: g.top.into(),
            data_length: if self.is2_bit {
                pixels.div_ceil(4)
            } else {
                pixels.div_ceil(8)
            },
            data_offset: g.data_offset.into(),
        }
    }

    /// # Safety
    /// The index belongs to this live font table.
    #[inline]
    pub unsafe fn glyph_at(&self, index: usize) -> Glyph {
        unsafe { self.decode(self.record(index)) }
    }
}
