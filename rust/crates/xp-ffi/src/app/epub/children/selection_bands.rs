//! A word selector builds its absolute page and selection before a FAST refresh.
use super::*;
use xp_ui::scene::{Error, Rect};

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

#[repr(C)]
pub struct WordScenes {
    context: *mut c_void,
    incremental: u8,
    paint: unsafe extern "C" fn(*mut c_void, u8) -> bool,
    commit: unsafe extern "C" fn(*mut c_void),
}

impl WordScenes {
    unsafe fn phase(&self, phase: u8) -> Result<(), Error> {
        (self.paint)(self.context, phase)
            .then_some(())
            .ok_or(Error::Invalid)
    }
}

// Confirm the stock delta produces the absolute scene on this exact page before using it as the next backdrop.
unsafe fn absolute_result(
    frame: &mut Frame<'_>,
    scratch: &Buffer,
    expected: &[Vec<MaskByte>; 7],
    resources: &'static abi::Resources,
) -> Option<bool> {
    let reference = Buffer::allocate(resources, abi::MEMORY_DEFAULT, BYTES)?;
    for (band, mask) in expected.iter().enumerate() {
        let first = band * ROWS;
        let rows = ROWS.min(HEIGHT - first);
        let len = rows * STRIDE;
        if !frame.raster_body(scratch.as_ptr(), first, rows) {
            return None;
        }
        ptr::copy_nonoverlapping(scratch.as_ptr(), reference.as_ptr(), len);
        let left = slice::from_raw_parts_mut(scratch.as_ptr(), len);
        let right = slice::from_raw_parts_mut(reference.as_ptr(), len);
        Frame::overlay(left, &frame.popup[band]);
        Frame::overlay(right, mask);
        if left != right {
            return Some(false);
        }
    }
    Some(true)
}

// The facade, word array, scene resources and render lock last through the synchronous refresh.
#[no_mangle]
pub unsafe extern "C" fn xp_dictionary_words_present(
    page: &SelectionPage,
    scenes: &WordScenes,
    absolute_backdrop: &mut u8,
) -> bool {
    unsafe fn present(
        page: &SelectionPage,
        scenes: &WordScenes,
        absolute_backdrop: &mut u8,
    ) -> Option<()> {
        let app = crate::app::app()?;
        let (resources, leaves) = (app.resources, app.epub);
        if leaves.query(Query::IsUc8253) == 0
            || leaves.query(Query::Inverted) != 0
            || leaves.query(Query::IsBw) == 0
        {
            return None;
        }
        let (mirror, length) = leaves.framebuffer();
        if mirror.is_null() || length != HEIGHT * STRIDE {
            return None;
        }
        let scratch = Buffer::allocate(resources, abi::MEMORY_DEFAULT, BYTES)?;
        let clip = physical_clip(page.clip, gray::snapshot()?.glyphs.orientation)?;
        let mut frame = Frame {
            leaves,
            body: None,
            images: Vec::new(),
            header: None,
            body_clip: Some(clip),
            popup: Default::default(),
            scratch: scratch.as_ptr(),
            mirrored: 0,
            mirror,
        };
        let bytes = slice::from_raw_parts(page.bytes, page.len);
        let _scan = Scan::builtin(leaves, resources, Some((bytes, page.font, page.x, page.y)))?;
        let pixels = PixelCheck::begin(resources.font_owner.get().cast())?;
        frame.freeze_overlay(|| scenes.phase(0), &scratch, resources)?;
        let absolute = if scenes.incremental != 0 {
            let absolute = core::mem::take(&mut frame.popup);
            frame.freeze_overlay(
                || {
                    scenes.phase(1)?;
                    scenes.phase(2)
                },
                &scratch,
                resources,
            )?;
            Some(absolute)
        } else {
            None
        };
        let fonts = resources.font_owner.get().cast();
        let lease = FontReadLease::acquire(fonts)?;
        frame.prepare_page(resources, bytes, page.font, page.x, page.y)?;
        pixels.finish()?;
        let _pin = lease.into_presentation();
        let reproducible = match absolute {
            Some(mask) => absolute_result(&mut frame, &scratch, &mask, resources)?,
            None => true,
        };
        if !reproducible {
            return refused(leaves, b"Band refusal: word selection history");
        }
        *absolute_backdrop = 1;
        transfer(
            &mut frame,
            &scratch,
            b"Band refusal: source-install (words)",
            || (scenes.commit)(scenes.context),
        )
    }
    *absolute_backdrop = 0;
    !page.bytes.is_null() && present(page, scenes, absolute_backdrop).is_some()
}
