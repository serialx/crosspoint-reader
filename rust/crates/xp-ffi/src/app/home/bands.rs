use super::{
    home_books, view, Bitmap, Command, GlyphTarget, Paint, PaintContext, Rect, Resource, SceneView,
};
use crate::app::{
    home_thumbnail::Thumbnail,
    stable_owner::{self, StableOwner},
};
use core::{
    ffi::{c_char, c_void},
    ptr::{self, NonNull},
};

type Draw = unsafe extern "C" fn(*mut c_void, *const GlyphTarget, *const Command, Rect);
#[repr(C)]
struct Leaf {
    text: *const c_char,
    labels: [*const c_char; 4],
    owner: *mut c_void,
    paint: Option<Draw>,
}

extern "C" {
    fn xp_native_home_band_prepare(scene: *const SceneView, resources: *const Paint)
        -> *mut c_void;
    fn xp_native_home_band_release(owner: *mut c_void);
}

struct Bindings {
    source: *mut c_void,
    covers: [Option<Thumbnail>; 3],
}

pub(super) struct Presentation {
    native: NonNull<c_void>,
    _bindings: StableOwner<Bindings>,
}

impl Drop for Presentation {
    fn drop(&mut self) {
        unsafe { xp_native_home_band_release(self.native.as_ptr()) };
    }
}

/// The scene and its PaintContext are held by the render task through detach.
pub(super) unsafe fn prepare(scene: &SceneView, original: &Paint) -> Option<Presentation> {
    let bindings = unsafe {
        stable_owner::allocate(|out: *mut Bindings| {
            ptr::addr_of_mut!((*out).source).write(original.context);
            let covers = ptr::addr_of_mut!((*out).covers).cast::<Option<Thumbnail>>();
            for i in 0..3 {
                covers.add(i).write(None);
            }
        })
    }?;
    let bindings = StableOwner::from(bindings);
    let resources = Paint {
        context: bindings.pointer().as_ptr().cast(),
        resource_valid: Some(valid),
        resource: Some(forward),
        text: None,
        clear: None,
    };
    let native = NonNull::new(unsafe { xp_native_home_band_prepare(scene, &resources) })?;
    Some(Presentation {
        native,
        _bindings: bindings,
    })
}

unsafe extern "C" fn forward(
    ctx: *mut c_void,
    target: *const GlyphTarget,
    c: *const Command,
    clip: Rect,
) {
    unsafe { PaintContext::paint((*ctx.cast::<Bindings>()).source, target, c, clip) }
}

unsafe extern "C" fn valid(ctx: *mut c_void, handle: u32, generation: u32) -> u8 {
    unsafe { PaintContext::valid((*ctx.cast::<Bindings>()).source, handle, generation) }
}

unsafe extern "C" fn paint_cover(
    ctx: *mut c_void,
    target: *const GlyphTarget,
    _: *const Command,
    _: Rect,
) {
    unsafe { (&*ctx.cast::<Thumbnail>()).paint(&*target) }
}

#[no_mangle]
unsafe extern "C" fn xp_app_home_band_resource(
    ctx: *mut c_void,
    c: *const Command,
    leaf: *mut Leaf,
) -> u8 {
    let bindings = unsafe { &mut *ctx.cast::<Bindings>() };
    let frame = unsafe { &mut *bindings.source.cast::<PaintContext>() };
    let command = unsafe { &*c };
    let out = unsafe { &mut *leaf };
    match Resource::decode(command.resource) {
        Some(Resource::Text(id)) => {
            let Some(text) = frame.text(id) else { return 0 };
            out.text = text.data.cast();
            1
        }
        Some(Resource::Header) => {
            out.text = if frame.state.layout.continue_in_menu != 0 {
                frame
                    .identities
                    .first()
                    .map_or(ptr::null(), |b| b.title.wire().data.cast())
            } else {
                ptr::null()
            };
            2
        }
        Some(Resource::Cover(i)) => {
            let i = i as usize;
            let Some(path) = home_books::thumbnail(
                frame.services,
                &frame.state.covers[i],
                view::thumbnail_height(frame.state.layout),
            ) else {
                return 0;
            };
            let Some(mut bitmap) = Bitmap::open(frame.services, &path) else {
                return 0;
            };
            let Some(cover) = Thumbnail::load(&mut bitmap, command.rect, frame.state.layout.screen)
            else {
                return 0;
            };
            out.owner = ptr::from_mut(bindings.covers[i].insert(cover)).cast();
            out.paint = Some(paint_cover);
            3
        }
        Some(Resource::Footer) => {
            out.labels = frame.footer_labels().map(|t| t.data.cast());
            4
        }
        Some(Resource::Ribbon) => {
            out.paint = Some(ribbon);
            3
        }
        Some(
            Resource::MenuIcon(_)
            | Resource::MaskCorners
            | Resource::Placeholder
            | Resource::CoverIcon,
        ) => {
            out.owner = bindings.source;
            // For very narrow art the native 18px corner mask can extend past the tile.
            out.paint = if matches!(
                Resource::decode(command.resource),
                Some(Resource::MaskCorners)
            ) && (command.rect.w < 18 || command.rect.h < 18)
            {
                Some(PaintContext::paint)
            } else {
                Some(bounded_resource)
            };
            3
        }
        _ => 0,
    }
}

// The native icon, placeholder and corner mask stay inside their command rectangle.
unsafe extern "C" fn bounded_resource(
    ctx: *mut c_void,
    target: *const GlyphTarget,
    command: *const Command,
    clip: Rect,
) {
    let r = unsafe { (*command).rect };
    let (x, y) = (i32::from(r.x), i32::from(r.y));
    if r.w > 0
        && r.h > 0
        && unsafe { &*target }.intersects_strip(
            x,
            y,
            x + i32::from(r.w) - 1,
            y + i32::from(r.h) - 1,
        )
    {
        unsafe {
            PaintContext::paint(ctx, target, command, clip);
        }
    }
}

// The five-vertex ribbon uses the same inclusive scanline crossings as GfxRenderer::fillPolygon.
unsafe extern "C" fn ribbon(
    _: *mut c_void,
    target: *const GlyphTarget,
    command: *const Command,
    _: Rect,
) {
    let c = unsafe { &*command };
    let t = unsafe { &*target };
    let bytes = unsafe { core::slice::from_raw_parts_mut(t.buffer, t.buffer_len as usize) };
    let Some(mut surface) = xp_core::glyph::Surface::new(t, bytes) else {
        return;
    };
    let r = c.rect;
    let (x, y, w, h) = (
        i32::from(r.x),
        i32::from(r.y),
        i32::from(r.w),
        i32::from(r.h),
    );
    let points = [
        (x, y),
        (x + w, y),
        (x + w, y + h),
        (x + w / 2, y + h - h / 3),
        (x, y + h),
    ];
    for row in y + 1..=y + h {
        let mut cross = [0; 5];
        let mut used = 0;
        let mut prior = points[4];
        for here in points {
            if (here.1 < row && prior.1 >= row) || (prior.1 < row && here.1 >= row) {
                cross[used] = here.0 + (row - here.1) * (prior.0 - here.0) / (prior.1 - here.1);
                used += 1;
            }
            prior = here;
        }
        cross[..used].sort_unstable();
        for pair in cross[..used].chunks_exact(2) {
            surface.fill(pair[0], row, pair[1] - pair[0] + 1, 1, c.paint != 1);
        }
    }
}
