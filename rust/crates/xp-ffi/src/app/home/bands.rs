extern crate alloc;
use super::{
    home_books, view, Bitmap, Command, GlyphTarget, Home, Paint, PaintContext, Rect, Resource,
    SceneView,
};
use crate::app::column_damage::History;
use crate::{font_registry::Owner, ui_plan::files};
use core::{
    ffi::{c_char, c_void},
    ptr::{self, NonNull},
};

mod navigation;
mod sleep;
pub(super) use navigation::handoff;

#[repr(C)]
struct Leaf {
    text: *const c_char,
    labels: [*const c_char; 4],
}

extern "C" {
    fn xp_native_home_band_prepare(
        scene: *const SceneView,
        resources: *const Paint,
        owner: *const c_void,
        receipt: *mut Command,
        history: *mut c_void,
        cut: *mut Command,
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

pub(super) struct Metrics(*const Owner);

impl Metrics {
    pub(super) fn previous(&self, commands: &[Command]) -> Command {
        let epoch =
            unsafe { (*(*self.0).registry.generation).load(core::sync::atomic::Ordering::Acquire) };
        commands
            .first()
            .filter(|c| c.generation != 0 && c.generation == epoch)
            .copied()
            .unwrap_or_default()
    }
    pub(super) fn begin(home: &Home) -> Option<Self> {
        // The render lock covers menu fitting, recording and binding.
        unsafe {
            let owner = home.services.font_owner.get().cast();
            files::xp_font_files_begin(owner).then(|| Self(owner))
        }
    }
}

impl Drop for Metrics {
    fn drop(&mut self) {
        unsafe { files::xp_font_files_cancel(self.0) }
    }
}

struct Bindings {
    live: bool,
    source: *mut c_void,
}

pub(super) struct Presentation {
    native: NonNull<c_void>,
}

impl Drop for Presentation {
    fn drop(&mut self) {
        unsafe { xp_native_home_band_release(self.native.as_ptr()) };
    }
}

// Native recording resolves every resource before returning.
fn resources(bindings: &mut Bindings) -> Paint {
    Paint {
        context: ptr::from_mut(bindings).cast(),
        resource_valid: Some(valid),
        resource: None,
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
    receipt: *mut Command,
    history: &mut History,
    cut: *mut Command,
) -> Option<Presentation> {
    let mut bindings = Bindings {
        source: original.context,
        live: true,
    };
    let native = NonNull::new(unsafe {
        xp_native_home_band_prepare(
            scene,
            &resources(&mut bindings),
            ptr::from_ref(home).cast(),
            receipt,
            ptr::from_mut(history).cast(),
            cut,
        )
    })?;
    Some(Presentation { native })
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
    if usize::from(count) > frame.commands.len() {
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
    let mut bindings = Bindings {
        source: ptr::from_mut(&mut context).cast(),
        live: !detached,
    };
    unsafe { xp_native_home_band_replay(replay, &scene, &resources(&mut bindings)) }
}

unsafe extern "C" fn valid(ctx: *mut c_void, handle: u32, generation: u32) -> u8 {
    unsafe { PaintContext::valid((*ctx.cast::<Bindings>()).source, handle, generation) }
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
