//! Freeze the selected words' glyph placements before the panel owns the SPI bus.
use super::Vec;
use crate::font_registry::{self, Owner};
use core::{ffi::CStr, mem::MaybeUninit, slice};
use xp_core::{
    font::raw::{FontData, Glyph},
    glyph::{BitmapSource, Draw, GlyphTarget, Kind, Surface},
    textm::{
        draw::Placement,
        native::{Codepoints, DrawingFace},
    },
};
use xp_ui::dictionary::selection::Word;

struct Shape {
    font: i32,
    style: u8,
    codepoint: u32,
    glyph: Glyph,
    two_bit: u8,
    solid: u8,
    start: usize,
    len: usize,
}

struct Position {
    x: i32,
    y: i32,
    shape: usize,
    num: u8,
    den: u8,
}

#[derive(Default)]
pub(in super::super) struct Glyphs {
    ends: Vec<usize>,
    placements: Vec<Position>,
    shapes: Vec<Shape>,
    bits: Vec<u8>,
}

impl Glyphs {
    pub(in super::super) unsafe fn prepare(
        owner: *const Owner,
        words: &[Word],
        page: i32,
    ) -> Option<Self> {
        let mut runs = Self::default();
        runs.ends.try_reserve_exact(words.len()).ok()?;
        let provider = font_registry::xp_font_registry_provider(owner.cast());
        for word in words {
            if i32::from(word.pageOffset) == page {
                let text = CStr::from_ptr(word.text).to_bytes();
                let font = crate::textm::xp_native_resolve(
                    &provider,
                    word.fontId,
                    text.as_ptr(),
                    text.len(),
                    word.style,
                );
                let regular = Owner::data(owner, font, 0).as_ref()?;
                let mut baseline = regular.ascender;
                if font != word.fontId {
                    let original = Owner::data(owner, word.fontId, 0).as_ref()?;
                    baseline += (i32::from(original.advance_y) - i32::from(regular.advance_y)) / 2;
                }
                xp_core::textm::native::with_font_visual(
                    &provider,
                    font,
                    word.style,
                    text,
                    -1,
                    |visual| {
                        if font != word.fontId {
                            crate::font_sd::resident(
                                owner,
                                font,
                                word.style,
                                visual.as_ptr(),
                                visual.len(),
                                false,
                            );
                        }
                        let slot = Owner::slot(owner, font, word.style);
                        if slot.is_null() || (*slot).is_null() {
                            return None;
                        }
                        let mut source = MaybeUninit::uninit();
                        font_registry::xp_font_registry_source(owner, *slot, source.as_mut_ptr());
                        let mut source = source.assume_init();
                        let mut face = DrawingFace::new(slot, &provider, font);
                        let mut ok = Some(());
                        xp_core::textm::draw::walk(
                            &mut face,
                            Codepoints(visual),
                            word.style,
                            word.characterSpacing,
                            false,
                            &mut |p| {
                                if ok.is_some() {
                                    ok = runs.place(
                                        owner,
                                        slot,
                                        &mut source,
                                        font,
                                        word.style,
                                        baseline,
                                        p,
                                    );
                                }
                            },
                        );
                        ok
                    },
                )?;
            }
            runs.ends.push(runs.placements.len());
        }
        Some(runs)
    }

    #[allow(clippy::too_many_arguments)]
    unsafe fn place(
        &mut self,
        owner: *const Owner,
        slot: *const *const FontData,
        source: &mut BitmapSource,
        font: i32,
        style: u8,
        baseline: i32,
        p: Placement,
    ) -> Option<()> {
        let index = self
            .shapes
            .iter()
            .position(|s| (s.font, s.style, s.codepoint) == (font, style, p.codepoint));
        let index = match index {
            Some(i) => i,
            None => {
                let mut draw = Draw {
                    glyph: core::mem::zeroed(),
                    x: 0,
                    y: 0,
                    ascender: 0,
                    scale_num: i32::from(p.scale_num),
                    scale_den: i32::from(p.scale_den),
                    scale256: 256,
                    kind: if p.scale_num == p.scale_den {
                        Kind::Normal
                    } else {
                        Kind::Coverage
                    } as u8,
                    two_bit: 0,
                    state: 1,
                    solid: 0,
                };
                let bitmap = if let Some(bitmap) = source.resolve_record(p.glyph) {
                    draw.glyph = (*source.font).decode(p.glyph);
                    draw.two_bit = (*source.font).is2_bit.into();
                    bitmap
                } else {
                    crate::font_runtime::miss(owner, slot, p.codepoint, p.glyph, &mut draw, source)
                };
                if bitmap.data.is_null() && draw.solid == 0 {
                    return Some(());
                }
                let required = (usize::from(draw.glyph.width)
                    * usize::from(draw.glyph.height)
                    * (1 + usize::from(draw.two_bit)))
                .div_ceil(8);
                if draw.solid == 0 && (bitmap.len as usize) < required {
                    return None;
                }
                let start = self.bits.len();
                if bitmap.len != 0 {
                    self.bits.try_reserve(bitmap.len as usize).ok()?;
                    self.bits
                        .extend_from_slice(slice::from_raw_parts(bitmap.data, bitmap.len as usize));
                }
                self.shapes.try_reserve(1).ok()?;
                let i = self.shapes.len();
                self.shapes.push(Shape {
                    font,
                    style,
                    codepoint: p.codepoint,
                    glyph: draw.glyph,
                    two_bit: draw.two_bit,
                    solid: draw.solid,
                    start,
                    len: bitmap.len as usize,
                });
                i
            }
        };
        self.placements.try_reserve(1).ok()?;
        self.placements.push(Position {
            x: p.x,
            y: p.y + baseline,
            shape: index,
            num: p.scale_num,
            den: p.scale_den,
        });
        Some(())
    }

    pub(in super::super) unsafe fn draw(&self, index: usize, target: &GlyphTarget, x: i32, y: i32) {
        let start = if index == 0 { 0 } else { self.ends[index - 1] };
        let pixels = slice::from_raw_parts_mut(target.buffer, target.buffer_len as usize);
        let mut surface = Surface::from_validated(target, pixels);
        for p in &self.placements[start..self.ends[index]] {
            let s = &self.shapes[p.shape];
            surface.draw(
                &self.bits[s.start..s.start + s.len],
                &Draw {
                    glyph: s.glyph,
                    x: x + p.x,
                    y: y + p.y,
                    ascender: 0,
                    scale_num: i32::from(p.num),
                    scale_den: i32::from(p.den),
                    scale256: 256,
                    kind: if p.num == p.den {
                        Kind::Normal
                    } else {
                        Kind::Coverage
                    } as u8,
                    two_bit: s.two_bit,
                    state: 1,
                    solid: s.solid,
                },
            );
        }
    }
}
