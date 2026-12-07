use super::abi;
use xp_ui::ffi::{Paint, SceneView};

/// The render lock keeps the current target and resource bindings live for this call.
pub(super) unsafe fn paint(
    _services: &abi::Resources,
    scene: *const SceneView,
    resources: *const Paint,
) -> u8 {
    // Historical owner fixtures observe scene publication through their frozen adapter.
    #[cfg(any(test, feature = "app-test"))]
    return unsafe { (_services.paint_scene)(scene, resources) };
    #[cfg(not(any(test, feature = "app-test")))]
    unsafe {
        paint_current(scene, resources)
    }
}

#[derive(Clone, Copy)]
#[repr(u8)]
pub(super) enum SimpleScreen {
    Keyboard,
    SettingsRoot,
    NetworkModes,
    Dialog,
    Wifi,
    Qr,
    ReaderList,
}

pub(super) struct Painted<'a> {
    _scene: core::marker::PhantomData<&'a xp_ui::scene::Scene<'a>>,
    #[cfg(all(
        feature = "display-uc8253",
        target_os = "none",
        not(feature = "simple-band-compare")
    ))]
    native: Option<core::ptr::NonNull<core::ffi::c_void>>,
}

#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "simple-band-compare")
))]
extern "C" {
    fn xp_native_simple_band_prepare(
        screen: SimpleScreen,
        value: *const u8,
        length: usize,
        view: *const SceneView,
        resources: *const Paint,
    ) -> *mut core::ffi::c_void;
    fn xp_native_simple_band_release(owner: *mut core::ffi::c_void);
}

#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "simple-band-compare")
))]
impl Drop for Painted<'_> {
    fn drop(&mut self) {
        if let Some(native) = self.native {
            unsafe { xp_native_simple_band_release(native.as_ptr()) }
        }
    }
}

#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "simple-band-compare")
))]
#[inline(always)]
pub(super) unsafe fn try_bands<'a>(
    _scene: &xp_ui::scene::Scene<'a>,
    screen: SimpleScreen,
    value: *const u8,
    length: usize,
    view: &SceneView,
    resources: &Paint,
) -> Option<Painted<'a>> {
    let native = core::ptr::NonNull::new(unsafe {
        xp_native_simple_band_prepare(screen, value, length, view, resources)
    })?;
    Some(Painted {
        _scene: core::marker::PhantomData,
        native: Some(native),
    })
}

impl Painted<'_> {
    pub(super) fn buffered() -> Self {
        Self {
            _scene: core::marker::PhantomData,
            #[cfg(all(
                feature = "display-uc8253",
                target_os = "none",
                not(feature = "simple-band-compare")
            ))]
            native: None,
        }
    }
}

/// The prepared native leaves own their pixels. Only the scene arrays are borrowed by the driver.
#[inline(always)]
pub(super) unsafe fn present<'a>(
    services: &abi::Resources,
    screen: SimpleScreen,
    title: *const u8,
    scene: &'a xp_ui::scene::Scene<'_>,
    resources: &Paint,
    _refresh: xp_ui::scene::Refresh,
) -> Option<Painted<'a>> {
    let view = SceneView {
        commands: scene.commands.as_ptr(),
        text: scene.text.as_ptr(),
        interactions: scene.interactions.as_ptr(),
        generation: scene.generation,
        command_count: scene.commands.len() as u16,
        text_len: scene.text.len() as u16,
        interaction_count: scene.interactions.len() as u16,
        refresh: scene.refresh as u8,
        reserved: 0,
    };
    #[cfg(all(
        feature = "display-uc8253",
        target_os = "none",
        not(feature = "simple-band-compare")
    ))]
    if _refresh != xp_ui::scene::Refresh::None {
        if let Some(native) = unsafe { try_bands(scene, screen, title, 0, &view, resources) } {
            return Some(native);
        }
    }
    (unsafe { simple_screen(services, screen, title, &view, resources) } != 0)
        .then(Painted::buffered)
}

/// Each owner keeps the scene, text and native resources alive until painting returns.
#[inline(always)]
pub(super) unsafe fn simple_screen(
    services: &abi::Resources,
    screen: SimpleScreen,
    keyboard_title: *const u8,
    scene: &SceneView,
    resources: &Paint,
) -> u8 {
    #[cfg(all(
        feature = "simple-band-compare",
        any(
            all(feature = "display-uc8253", target_os = "none"),
            feature = "app-test"
        )
    ))]
    if let Some(result) = unsafe { simple::try_paint(screen, keyboard_title, scene, resources) } {
        return result;
    }
    #[cfg(not(all(
        feature = "simple-band-compare",
        any(
            all(feature = "display-uc8253", target_os = "none"),
            feature = "app-test"
        )
    )))]
    let _ = (screen, keyboard_title);
    unsafe { paint(services, scene, resources) }
}

/// # Safety
/// The current renderer, scene and resources obey the synchronous scene loan contract.
pub(crate) unsafe fn paint_current(scene: *const SceneView, resources: *const Paint) -> u8 {
    let mut target = core::mem::MaybeUninit::uninit();
    let mut paint = core::mem::MaybeUninit::uninit();
    unsafe {
        let cache_bound = crate::page_render::direct::xp_native_render_target(
            target.as_mut_ptr(),
            paint.as_mut_ptr(),
        );
        let target = target.assume_init_mut();
        if cache_bound != 0 && !target.fonts.is_null() {
            target.glyphs.scanning = crate::font_runtime::scanning(target.fonts);
        }
        xp_ui::ffi::render(scene, &target.glyphs, paint.as_ptr(), resources)
    }
}

#[cfg(feature = "app-test")]
#[no_mangle]
/// # Safety
/// Same synchronous scene loans as paint_current.
pub unsafe extern "C" fn xp_app_test_scene_paint(
    scene: *const SceneView,
    resources: *const Paint,
) -> u8 {
    unsafe { paint_current(scene, resources) }
}

#[cfg(all(feature = "app-test", feature = "simple-band-compare"))]
#[no_mangle]
/// # Safety
/// All pointers must refer to the same live owner for the entire synchronous paint.
pub unsafe extern "C" fn xp_app_test_simple_screen(
    services: *const abi::Resources,
    screen: u8,
    title: *const u8,
    scene: *const SceneView,
    resources: *const Paint,
) -> u8 {
    let screen = match screen {
        0 => SimpleScreen::Keyboard,
        1 => SimpleScreen::SettingsRoot,
        2 => SimpleScreen::NetworkModes,
        3 => SimpleScreen::Dialog,
        _ => return 0,
    };
    unsafe { simple_screen(&*services, screen, title, &*scene, &*resources) }
}

#[cfg(all(
    feature = "simple-band-compare",
    any(
        all(feature = "display-uc8253", target_os = "none"),
        feature = "app-test"
    )
))]
mod simple;
