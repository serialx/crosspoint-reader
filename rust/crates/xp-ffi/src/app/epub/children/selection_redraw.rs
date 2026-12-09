//! Capture the displayed span and footer before the selector releases its pages.
use super::*;
use core::ffi::CStr;
use xp_core::glyph::GlyphTarget;
use xp_core::i18n::ids::{STR_BACK, STR_DIR_LEFT, STR_DIR_RIGHT, STR_DONE, STR_LOOKUP, STR_SELECT};
use xp_ui::dictionary::{
    paint,
    selection::{Layout, Painted, State, Word},
};

#[path = "selection_glyphs.rs"]
mod selection_glyphs;
use super::super::selection_bands::{physical_clip, SelectionPage};
pub(super) use selection_glyphs::Glyphs;

pub(in crate::app::epub::children::lookup_bands) struct Selection {
    state: State,
    layout: Layout,
    words: Vec<Word>,
    _text: Vec<u8>,
}

impl Selection {
    unsafe fn capture(state: &State, layout: &Layout, words: &[Word]) -> Option<Self> {
        if layout.touch != 0 || !state.valid(words) {
            return None;
        }
        let (first, last) = state.bounds();
        let span = &words[first..=last];
        let mut text = Vec::new();
        let mut records = Vec::new();
        let size = span.iter().try_fold(0usize, |size, w| {
            if w.text.is_null() {
                return None;
            }
            size.checked_add(CStr::from_ptr(w.text).to_bytes_with_nul().len())
        })?;
        text.try_reserve_exact(size).ok()?;
        records.try_reserve_exact(span.len()).ok()?;
        for &word in span {
            let offset = text.len();
            text.extend_from_slice(CStr::from_ptr(word.text).to_bytes_with_nul());
            records.push(Word {
                text: text.as_ptr().add(offset).cast(),
                ..word
            });
        }
        let mut state = *state;
        state.selected -= first as i32;
        if state.range_start >= 0 {
            state.range_start -= first as i32;
        }
        Some(Self {
            state,
            layout: *layout,
            words: records,
            _text: text,
        })
    }
    pub(super) unsafe fn prepare(
        &self,
        fonts: *const crate::font_registry::Owner,
    ) -> Option<Glyphs> {
        Glyphs::prepare(fonts, &self.words, self.state.page)
    }

    pub(super) unsafe fn paint_words(
        &self,
        glyphs: &Glyphs,
        target: &mut GlyphTarget,
    ) -> Result<(), Error> {
        struct Words<'a> {
            start: *const Word,
            glyphs: &'a Glyphs,
        }
        unsafe extern "C" fn draw(
            ctx: *mut c_void,
            target: *const GlyphTarget,
            word: *const Word,
            x: i32,
            y: i32,
        ) {
            let words = &*ctx.cast::<Words>();
            words
                .glyphs
                .draw(word.offset_from(words.start) as usize, &*target, x, y);
        }
        let mut words = Words {
            start: self.words.as_ptr(),
            glyphs,
        };
        let clip = self.layout.safe;
        let old = target.clip;
        target.clip = xp_core::glyph::Clip {
            left: i32::from(clip.x),
            top: i32::from(clip.y),
            right: i32::from(clip.x) + i32::from(clip.w),
            bottom: i32::from(clip.y) + i32::from(clip.h),
        };
        let result = paint::paint(
            &self.state,
            &self.words,
            &self.layout,
            &Painted::default(),
            target,
            paint::Fonts {
                context: ptr::from_mut(&mut words).cast(),
                word: Some(draw),
            },
            0,
        );
        target.clip = old;
        result
    }

    pub(super) unsafe fn footer(&self, resources: &abi::Resources) -> Result<(), Error> {
        let action = if self.state.range_start < 0 {
            STR_SELECT
        } else if self.state.mode == 0 {
            STR_DONE
        } else {
            STR_LOOKUP
        };
        let labels =
            [STR_BACK, action, STR_DIR_LEFT, STR_DIR_RIGHT].map(|id| resources.translate(id));
        (resources.footer_draw)(labels.as_ptr());
        Ok(())
    }
}

unsafe fn capture(
    page: &SelectionPage,
    state: &State,
    layout: &Layout,
    words: &[Word],
    repeat: bool,
    first_page: &mut abi::Text,
) -> Option<Box<Rows>> {
    let selection = Selection::capture(state, layout, words)?;
    let clip = physical_clip(page.clip, gray::snapshot()?.glyphs.orientation)?;
    let recipe = Recipe {
        page: None,
        font: page.font,
        x: page.x,
        y: page.y,
        clip: Some(clip),
        decoration: Decoration::Words(selection),
    };
    Rows::new(
        recipe,
        Some(slice::from_raw_parts(page.bytes, page.len)),
        repeat,
        first_page,
    )
}

#[no_mangle]
unsafe extern "C" fn xp_dictionary_capture_words(
    page: &SelectionPage,
    state: &State,
    layout: &Layout,
    input: *const Word,
    count: usize,
    repeat: bool,
    first_page: &mut abi::Text,
) -> *mut c_void {
    capture(
        page,
        state,
        layout,
        slice::from_raw_parts(input, count),
        repeat,
        first_page,
    )
    .map_or(ptr::null_mut(), |rows| Box::into_raw(rows).cast())
}

#[repr(C)]
struct Presentation<'a> {
    context: *mut c_void,
    state: &'a State,
    layout: &'a Layout,
    words: *const Word,
    count: usize,
    commit: unsafe extern "C" fn(*mut c_void),
}

struct Wire<'a> {
    rows: &'a mut Rows,
    scratch: *mut u8,
    inverted: bool,
}

unsafe extern "C" fn feed(ctx: *mut c_void, buf: *mut u8, first: u16, rows: u16) -> u32 {
    let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
    let w = &mut *ctx.cast::<Wire>();
    if buf != w.scratch || xp_dictionary_rows_band(w.rows, first.into(), rows.into()) != buf {
        crate::app::epub::render_resources::renderer::source_lost()
    }
    if w.inverted {
        for b in slice::from_raw_parts_mut(buf, usize::from(rows) * panel_geometry.stride) {
            *b = !*b;
        }
    }
    0
}

#[inline(never)]
unsafe fn present(page: &SelectionPage, presentation: &Presentation) -> Option<()> {
    let panel_geometry = crate::app::epub::band_geometry::BandGeometry::current();
    let leaves = crate::app::app()?.epub;
    if leaves.query(Query::UsesBandPath) == 0
        || leaves.query(Query::IsBw) == 0
        || page.bytes.is_null()
    {
        return None;
    }
    let mut first_page = abi::Text::from_bytes(b"");
    let mut rows = capture(
        page,
        presentation.state,
        presentation.layout,
        slice::from_raw_parts(presentation.words, presentation.count),
        false,
        &mut first_page,
    )?;
    rows.prepare(Some(slice::from_raw_parts(page.bytes, page.len)))?;
    let scratch = rows.pixels.as_ref()?.scratch.as_ptr();
    let last = panel_geometry.first();
    if xp_dictionary_rows_band(
        &mut rows,
        last as i32,
        (panel_geometry.height - last) as i32,
    )
    .is_null()
    {
        return refused(leaves, b"Band refusal: lookup band");
    }
    let mut wire = Wire {
        rows: &mut rows,
        scratch,
        inverted: leaves.query(Query::Inverted) != 0,
    };
    let mut source = DisplaySource {
        struct_size: core::mem::size_of::<DisplaySource>() as u32,
        ctx: ptr::from_mut(&mut wire).cast(),
        scratch,
        capacity: (panel_geometry.stride * ROWS) as u32,
        rows: ROWS as u16,
        width: panel_geometry.width as u16,
        paint: Some(feed),
    };
    if !leaves.source(&mut source) {
        return refused(leaves, b"Band refusal: source-install (words)");
    }
    (presentation.commit)(presentation.context);
    if !leaves.source(ptr::null_mut()) {
        crate::app::epub::render_resources::renderer::source_lost();
    }
    Some(())
}
#[no_mangle]
unsafe extern "C" fn xp_dictionary_words_present(
    page: &SelectionPage,
    presentation: &Presentation,
) -> bool {
    present(page, presentation).is_some()
}
