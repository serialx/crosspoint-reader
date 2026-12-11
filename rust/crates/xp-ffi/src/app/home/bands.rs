extern crate alloc;
use super::{
    home_books, view, Bitmap, Command, GlyphTarget, Home, Paint, PaintContext, Rect, Resource,
    SceneView,
};
use crate::app::{
    home_thumbnail::Thumbnail,
    stable_owner::{self, StableOwner},
};
use core::{
    ffi::{c_char, c_void},
    ptr::{self, NonNull},
};

mod navigation;
mod sleep;
pub(super) use navigation::handoff;

type Draw = unsafe extern "C" fn(*mut c_void, *const GlyphTarget, *const Command, Rect);
#[repr(C)]
struct Leaf {
    text: *const c_char,
    labels: [*const c_char; 4],
    owner: *mut c_void,
    paint: Option<Draw>,
    inside: u8,
}

extern "C" {
    fn xp_native_home_band_prepare(
        scene: *const SceneView,
        resources: *const Paint,
        owner: *const c_void,
        unused: *mut Command,
        history: *mut c_void,
    ) -> *mut c_void;
    fn xp_native_home_restore_cover_underlay(owner: *const c_void);
    fn xp_native_home_band_forget(owner: *const c_void);
    fn xp_native_home_band_replay(
        replay: *mut c_void,
        scene: *const SceneView,
        resources: *const Paint,
    ) -> u8;
    fn xp_native_home_band_release(owner: *mut c_void);
}

struct Bindings {
    live_scene: *const SceneView,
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
fn bindings(source: *mut c_void, live_scene: *const SceneView) -> Option<StableOwner<Bindings>> {
    let bindings = unsafe {
        stable_owner::allocate(|out: *mut Bindings| {
            ptr::addr_of_mut!((*out).live_scene).write(live_scene);
            ptr::addr_of_mut!((*out).source).write(source);
            let covers = ptr::addr_of_mut!((*out).covers).cast::<Option<Thumbnail>>();
            for i in 0..3 {
                covers.add(i).write(None);
            }
        })
    }?;
    Some(StableOwner::from(bindings))
}

fn resources(bindings: &StableOwner<Bindings>) -> Paint {
    Paint {
        context: bindings.pointer().as_ptr().cast(),
        resource_valid: Some(valid),
        resource: Some(forward),
        text: None,
        clear: None,
    }
}

pub(super) fn restore_cover_underlay(home: &Home) {
    unsafe { xp_native_home_restore_cover_underlay(ptr::from_ref(home).cast()) };
}

pub(super) fn forget(home: &Home) {
    unsafe { xp_native_home_band_forget(ptr::from_ref(home).cast()) };
}

pub(super) unsafe fn prepare(
    scene: &SceneView,
    original: &Paint,
    home: &Home,
    unused: *mut Command,
    history: &mut History,
) -> Option<Presentation> {
    let bindings = bindings(original.context, scene)?;
    let native = NonNull::new(unsafe {
        xp_native_home_band_prepare(
            scene,
            &resources(&bindings),
            ptr::from_ref(home).cast(),
            unused,
            ptr::from_mut(history).cast(),
        )
    })?;
    Some(Presentation {
        native,
        _bindings: bindings,
    })
}

/// The render lock holds the Home visit and its last command arena throughout this callback.
#[no_mangle]
unsafe extern "C" fn xp_app_home_band_replay(
    owner: *const Home,
    count: u16,
    replay: *mut c_void,
    detached: bool,
) -> u8 {
    let home = unsafe { &*owner };
    if detached {
        home.release_masks();
    }
    let frame = unsafe { &mut *home.render.get() };
    if usize::from(count) >= frame.commands.len() {
        return 0;
    }
    let scene = SceneView {
        commands: frame.commands.as_ptr(),
        text: ptr::null(),
        interactions: ptr::null(),
        generation: 1,
        command_count: count,
        text_len: 0,
        interaction_count: 0,
        refresh: 0,
        reserved: 0,
    };
    let mut context = PaintContext {
        state: &mut frame.paint,
        identities: unsafe { &*home.identities.get() },
        services: home.services,
    };
    let Some(bindings) = bindings(ptr::from_mut(&mut context).cast(), ptr::null()) else {
        return 0;
    };
    unsafe { xp_native_home_band_replay(replay, &scene, &resources(&bindings)) }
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
            let screen = frame.state.layout.screen;
            let masks = &mut frame.state.masks;
            let cover = if let Some(scene) = unsafe { bindings.live_scene.as_ref() } {
                let commands =
                    core::slice::from_raw_parts(scene.commands, scene.command_count.into());
                masks.reserve(commands, super::masks::Order::Logical);
                if let Some((bounds, bits)) = masks.get(i, command.rect, screen) {
                    Thumbnail::copy_mask(bounds, bits)
                } else {
                    Bitmap::open(frame.services, masks.path(i)).and_then(|mut bitmap| {
                        let thumb = Thumbnail::load(&mut bitmap, command.rect, screen)?;
                        let (bounds, bits) = thumb.mask();
                        masks.save(i, command.rect, screen, bounds, bits);
                        Some(thumb)
                    })
                }
            } else {
                home_books::thumbnail(
                    frame.services,
                    &frame.state.covers[i],
                    view::thumbnail_height(frame.state.layout),
                )
                .and_then(|path| Bitmap::open(frame.services, &path))
                .and_then(|mut bitmap| Thumbnail::load(&mut bitmap, command.rect, screen))
            };
            let Some(cover) = cover else { return 0 };
            out.owner = ptr::from_mut(bindings.covers[i].insert(cover)).cast();
            out.paint = Some(paint_cover);
            out.inside = 1;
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
                out.inside = 1;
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
    ribbon_spans(c.rect, |x, y, w| surface.fill(x, y, w, 1, c.paint != 1));
}

fn ribbon_spans(r: Rect, mut emit: impl FnMut(i32, i32, i32)) {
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
            emit(pair[0], row, pair[1] - pair[0] + 1);
        }
    }
}

#[derive(Default)]
pub(super) struct History {
    columns: Option<alloc::boxed::Box<[u32; 99]>>,
    generation: u32,
}

#[repr(C)]
struct Window {
    previous: u32,
    current: u32,
    first: u16,
    end: u16,
}

// The prepared Home presentation holds the render lock and freezes all operands.
#[no_mangle]
unsafe extern "C" fn xp_app_home_damage(
    history: *mut c_void,
    columns: &[u32; 99],
    out: &mut Window,
) {
    let history = &mut *history.cast::<History>();
    let mut first = 99;
    let mut end = 0;
    if let Some(previous) = history.columns.as_mut() {
        for (i, (old, new)) in previous.iter().zip(columns).enumerate() {
            if old != new {
                first = first.min(i.saturating_sub(1));
                end = (i + 2).min(99);
            }
        }
        **previous = *columns;
    } else {
        history.columns = stable_owner::allocate(|p: *mut [u32; 99]| p.write(*columns));
        if history.columns.is_none() {
            return;
        }
    }
    let previous = history.generation;
    // IDs span Home visits, including frames prepared but never presented.
    use core::sync::atomic::{AtomicU32, Ordering};
    static NEXT: AtomicU32 = AtomicU32::new(1);
    history.generation = NEXT.load(Ordering::Relaxed);
    NEXT.store(history.generation.wrapping_add(1).max(1), Ordering::Relaxed);
    *out = Window {
        previous,
        current: history.generation,
        first: first as u16,
        end: end as u16,
    };
}
