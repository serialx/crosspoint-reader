//! Gather the definition's visible words before loading any SD glyphs.
use crate::{
    app::abi,
    font_registry::{xp_font_registry_provider, Owner},
    font_runtime::screen::observe,
};
use xp_core::{
    page::{
        render::{self, Canvas, Mode, Text},
        Page,
    },
    textm::{
        native::{needs_bidi_workspace, Engine},
        MeasureMode,
    },
};

struct Words {
    owner: *const Owner,
    engine: Engine,
    valid: bool,
}

impl Canvas for Words {
    fn scanning(&self) -> bool {
        true
    }

    fn font(&mut self, requested: i32, section: i32) -> i32 {
        if requested != section && !self.engine.exists(requested) {
            self.valid = false;
            return section;
        }
        requested
    }

    fn text(&mut self, text: &Text<'_>) {
        if !self.valid || text.bytes.is_empty() || text.bytes[0] == 0 {
            return;
        }
        if needs_bidi_workspace(text.bytes, text.direction) {
            self.valid = false;
            return;
        }
        let font = self.engine.resolve(text.font, text.bytes, text.style);
        if self.engine.is_sd(font) {
            unsafe { observe(self.owner, font, text.style, text.bytes) };
        }
    }

    fn scaled(&mut self, _: i32, _: &[u8], _: u8, _: i32, _: i32, _: i32) {
        // The resident gray plan cannot replay scaled runs.
        self.valid = false;
    }

    // The scan uses the same words, ruby and focus styles independently of their paint positions.
    fn ascent(&self, _: i32) -> i32 {
        0
    }
    fn advance(&self, _: Text<'_>, _: MeasureMode) -> i32 {
        0
    }
    fn top(&self, _: i32, _: u32, _: u8) -> Option<i32> {
        None
    }
    fn end_line(&mut self) {}
    fn rect(&mut self, _: i32, _: i32, _: i32, _: i32, _: bool) {}
    fn image(&mut self, _: u16, _: i32, _: i32, _: bool) {}
}

#[inline(never)]
unsafe fn collect(owner: *const Owner, page: Page<'_>, font: i32) -> bool {
    let provider = xp_font_registry_provider(owner.cast());
    let mut words = Words {
        owner,
        engine: Engine::new(provider),
        valid: true,
    };
    render::page(page, &mut words, font, 0, 0, Mode::All).is_ok() && words.valid
}

pub(in crate::app::epub::children) unsafe fn prepare(
    resources: &abi::Resources,
    bytes: &[u8],
    font: i32,
) -> Option<()> {
    let owner = resources.font_owner.get().cast::<Owner>();
    let page = Page::open(bytes).ok()?;
    let cache = &*(*owner).cache.get();
    if !cache.begin_screen() {
        return None;
    }
    let ready = collect(owner, page, font)
        && cache.seal_screen(|font, mut request| {
            // A pixel-only mini can lack the kerning and ligatures used by a buffered definition.
            request.load_kern_lig = true;
            let style = request.styles.trailing_zeros() as u8;
            if !crate::font_sd::prewarm(owner, font, request).is_some_and(|missed| missed >= 0) {
                return false;
            }
            let Some(face) = crate::font_sd::control(owner).face(font) else {
                return false;
            };
            face.parsed().style(style).is_some_and(|s| {
                (s.header.ligature_pair_count == 0 || s.ligatures_loaded)
                    && (s.header.kern_left_entry_count == 0
                        || s.header.kern_right_entry_count == 0
                        || s.kern_built)
            }) && face.contains_screen_pixels(usize::from(style), request.text.to_bytes())
        });
    cache.end_screen();
    ready.then_some(())
}
