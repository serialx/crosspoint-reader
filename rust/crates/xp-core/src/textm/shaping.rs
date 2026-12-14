//! Visual stream encoded by EpdFont/ShapingTokens.h. Only the next glyph
//! inherits a position. Source text in these planes is escaped before shaping.
// Without the visual rewriter, raw input can contain any scalar value.
pub fn glyph(cp: u32) -> Option<u32> {
    if !cfg!(feature = "complex-shaping") {
        return None;
    }
    (0xf0000..=0xfdfff).contains(&cp).then(|| cp - 0xf0000)
}

pub fn position(cp: u32) -> bool {
    cfg!(feature = "complex-shaping") && matches!(cp, 0xfe000..=0xffffd | 0x100000..=0x10ffff)
}

#[derive(Default)]
pub(super) struct Pending {
    pub advance: Option<i32>,
    pub dx: i32,
    pub dy: i32,
}

impl Pending {
    #[optimize(speed)]
    pub fn consume(&mut self, cp: u32) -> bool {
        if !cfg!(feature = "complex-shaping") {
            return false;
        }
        match cp {
            0xfe000..=0xffffd => self.advance = Some((cp - 0xfe000) as i32),
            0x100000..=0x10ffff => {
                self.dx = i32::from((cp >> 8) as i8);
                self.dy = i32::from(cp as i8);
            }
            _ => return false,
        }
        true
    }
}

#[cfg(feature = "complex-shaping")]
pub(super) fn rewrite<T>(
    provider: &super::native::Provider,
    id: i32,
    style: u8,
    text: &[u8],
    f: impl FnOnce(&[u8]) -> T,
) -> T {
    use core::mem::MaybeUninit;
    extern "Rust" {
        fn xp_shape_visual(
            provider: &super::native::Provider,
            id: i32,
            style: u8,
            text: &[u8],
            storage: *mut usize,
            length: &mut usize,
        ) -> *const u8;
    }
    extern "C" {
        fn xp_native_shape_drop(storage: *mut usize);
    }
    let mut storage = [MaybeUninit::<usize>::uninit(); 8];
    let raw = storage.as_mut_ptr().cast();
    let mut len = 0;
    // The native string is constructed in aligned storage, stays pinned through
    // the callback, and is destroyed before the visual workspace is returned.
    unsafe {
        let data = xp_shape_visual(provider, id, style, text, raw, &mut len);
        let result = f(core::slice::from_raw_parts(data, len));
        xp_native_shape_drop(raw);
        result
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    #[cfg(feature = "complex-shaping")]
    use crate::textm::{advance_stream, MeasureMode};
    use crate::textm::{draw, FontFace, Glyph};
    struct TestFace(bool);
    impl FontFace for TestFace {
        fn glyph(&mut self, cp: u32, _: u8) -> Option<Glyph> {
            assert!(glyph(cp).is_some() || cp == 65);
            Some(Glyph {
                advance: 160,
                ..Glyph::default()
            })
        }
        fn has_codepoint(&self, cp: u32, _: u8) -> bool {
            cp != 0x301
        }
        fn kerning(&mut self, _: u32, _: u32, _: u8) -> i8 {
            panic!("already positioned")
        }
        fn ligature(&self, _: u32, _: u32, _: u8) -> u32 {
            0
        }
        fn has_advance_table(&self) -> bool {
            self.0
        }
        fn resolve_style(&self, _: u8) -> u8 {
            0
        }
        fn advance(&self, _: u32, _: u8) -> u16 {
            panic!("positioned advance")
        }
        fn ascender(&self, _: u8) -> i32 {
            9
        }
        fn line_height(&self) -> u8 {
            12
        }
    }
    #[cfg(not(feature = "complex-shaping"))]
    #[test]
    fn unshaped_scalars_are_not_visual_tokens() {
        assert_eq!(glyph(0xf0000), None);
        assert!(!position(0xfe000));
        assert!(!Pending::default().consume(0x10ffff));
    }
    #[cfg(feature = "complex-shaping")]
    #[test]
    fn positioned_glyphs_override_advances_and_suppress_pair_spacing() {
        let run = [0xfe048, 0xf0012, 0xfe000, 0x10fe03, 0xf0013];
        for table in [false, true] {
            for mode in [MeasureMode::Layout, MeasureMode::Render] {
                assert_eq!(
                    advance_stream(&mut TestFace(table), run.into_iter(), 0, 4, mode, |_| false),
                    5
                );
            }
        }
        let mut seen = 0;
        draw::walk(
            &mut TestFace(false),
            run.into_iter(),
            0,
            4,
            false,
            &mut |p| {
                assert_eq!((p.x, p.y), [(0, 0), (3, 3)][seen]);
                seen += 1;
            },
        );
        assert_eq!(seen, 2);
    }
    #[test]
    fn missing_marks_do_not_draw_the_replacement_character() {
        for rotated in [false, true] {
            let mut seen = 0;
            draw::walk(
                &mut TestFace(false),
                [65, 0x301].into_iter(),
                0,
                0,
                rotated,
                &mut |_| seen += 1,
            );
            assert_eq!(seen, 1);
        }
    }
}
