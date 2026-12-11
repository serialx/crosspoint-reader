//! Native page placements owned by a Text Settings or Details presentation.
use crate::ui_plan::Plan;
use xp_core::glyph::Clip;
use xp_ui::scene::Rect;

#[no_mangle]
pub unsafe extern "C" fn xp_ui_plan_page_source(
    plan: &mut Plan,
    data: *const u8,
    length: usize,
    font: i32,
    x: i32,
    y: i32,
    bounds: Rect,
    clip: Clip,
    orientation: u8,
) -> bool {
    #[cfg(feature = "reader-strips")]
    return false;
    #[cfg(not(feature = "reader-strips"))]
    {
        use crate::page_render::gray::{self, OwnedGlyphs};
        use crate::ui_plan::{self, Signature};
        use xp_core::glyph::GlyphTarget;
        unsafe fn paint(p: *mut (), t: &GlyphTarget, bytes: &mut [u8]) {
            (*p.cast::<OwnedGlyphs>()).paint_into(t, bytes);
        }
        unsafe fn signature(p: *const (), hash: &mut Signature) {
            (*p.cast::<OwnedGlyphs>()).signature(hash);
        }
        if data.is_null() || length > isize::MAX as usize {
            return false;
        }
        let Some(app) = super::app() else {
            return false;
        };
        let Some(target) = gray::snapshot() else {
            return false;
        };
        let charge = gray::PLAN_BYTES + 8;
        if !ui_plan::xp_ui_plan_workspace(plan, charge + size_of::<OwnedGlyphs>() + 8) {
            return false;
        }
        let Some(glyphs) = OwnedGlyphs::prepare(
            app.resources,
            core::slice::from_raw_parts(data, length),
            font,
            x,
            y,
            target.fonts,
            0,
        ) else {
            return false;
        };
        let Some(owned) = super::stable_owner::allocate(|out: *mut OwnedGlyphs| out.write(glyphs))
        else {
            return false;
        };
        if plan
            .layer(owned, charge, bounds, clip, orientation, paint, signature)
            .is_none()
        {
            ui_plan::xp_ui_plan_refuse(plan);
            return false;
        }
        true
    }
}
