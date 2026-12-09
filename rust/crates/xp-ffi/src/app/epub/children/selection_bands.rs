//! A word selector builds its absolute page and selection before a FAST refresh.
use super::*;
use xp_ui::scene::Rect;

#[repr(C)]
pub struct SelectionPage {
    pub(super) bytes: *const u8,
    pub(super) len: usize,
    pub(super) font: i32,
    pub(super) x: i32,
    pub(super) y: i32,
    pub(super) clip: Rect,
}

pub(super) fn physical_clip(clip: Rect, orientation: u8) -> Option<[usize; 4]> {
    let (x, y, w, h) = (
        usize::try_from(clip.x).ok()?,
        usize::try_from(clip.y).ok()?,
        usize::try_from(clip.w).ok()?,
        usize::try_from(clip.h).ok()?,
    );
    let (width, height) = if orientation & 1 == 0 {
        (HEIGHT, WIDTH)
    } else {
        (WIDTH, HEIGHT)
    };
    if x + w > width || y + h > height {
        return None;
    }
    Some(match orientation {
        0 => [y, HEIGHT - x - w, y + h, HEIGHT - x],
        1 => [WIDTH - x - w, HEIGHT - y - h, WIDTH - x, HEIGHT - y],
        2 => [WIDTH - y - h, x, WIDTH - y, x + w],
        3 => [x, y, x + w, y + h],
        _ => return None,
    })
}
