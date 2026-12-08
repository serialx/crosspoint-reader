//! Capture the displayed span and footer before the selector releases its pages.
use super::*;
use core::ffi::CStr;
use xp_core::glyph::GlyphTarget;
use xp_core::i18n::ids::{STR_BACK, STR_DIR_LEFT, STR_DIR_RIGHT, STR_DONE, STR_LOOKUP, STR_SELECT};
use xp_ui::dictionary::{
    paint,
    selection::{Layout, Painted, State, Word},
};

type DrawWord = unsafe extern "C" fn(*mut c_void, *const GlyphTarget, *const Word, i32, i32);

pub(in crate::app::epub::children::lookup_bands) struct Selection {
    state: State,
    layout: Layout,
    words: Vec<Word>,
    _text: Vec<u8>,
    draw_word: DrawWord,
}

impl Selection {
    unsafe fn capture(
        state: &State,
        layout: &Layout,
        words: &[Word],
        draw_word: DrawWord,
    ) -> Option<Self> {
        if layout.touch != 0 || !state.valid(words) {
            return None;
        }
        let (first, last) = state.bounds();
        let span = &words[first..=last];
        let mut text = Vec::new();
        let mut records = Vec::new();
        let size = span.iter().try_fold(0usize, |size, w| {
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
            draw_word,
        })
    }
    pub(super) unsafe fn paint(&mut self, resources: &abi::Resources) -> Result<(), Error> {
        let mut target = gray::snapshot().ok_or(Error::Invalid)?.glyphs;
        let clip = self.layout.safe;
        target.clip = xp_core::glyph::Clip {
            left: i32::from(clip.x),
            top: i32::from(clip.y),
            right: i32::from(clip.x) + i32::from(clip.w),
            bottom: i32::from(clip.y) + i32::from(clip.h),
        };
        paint::paint(
            &self.state,
            &self.words,
            &self.layout,
            &Painted::default(),
            &target,
            paint::Fonts {
                context: ptr::null_mut(),
                word: Some(self.draw_word),
            },
            0,
        )?;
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

#[no_mangle]
unsafe extern "C" fn xp_dictionary_capture_words(
    page: &super::super::selection_bands::SelectionPage,
    state: &State,
    layout: &Layout,
    input: *const Word,
    count: usize,
    draw_word: DrawWord,
    repeat: bool,
    first_page: &mut abi::Text,
) -> *mut c_void {
    let mut capture = || {
        let selection = Selection::capture(
            state,
            layout,
            slice::from_raw_parts(input, count),
            draw_word,
        )?;
        let clip = super::super::selection_bands::physical_clip(
            page.clip,
            gray::snapshot()?.glyphs.orientation,
        )?;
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
    };
    capture().map_or(ptr::null_mut(), |owner| Box::into_raw(owner).cast())
}
