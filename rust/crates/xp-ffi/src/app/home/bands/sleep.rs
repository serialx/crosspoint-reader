use super::*;
use crate::app::{abi, resources::Text};
use core::ffi::CStr;

#[derive(Clone, Copy)]
#[repr(u8)]
enum Kind {
    Cover,
    Icon,
    Mask,
    Placeholder,
    Ribbon,
}

#[repr(C)]
struct Art {
    services: *const abi::Resources,
    value: i32,
    kind: Kind,
}

#[no_mangle]
unsafe extern "C" fn xp_app_home_sleep_operand(
    ctx: *mut c_void,
    cmd: *const Command,
    leaf: *mut Leaf,
    art: *mut Art,
) -> u8 {
    let bindings = unsafe { &*ctx.cast::<Bindings>() };
    let frame = unsafe { &*bindings.source.cast::<PaintContext>() };
    let (kind, value) = match Resource::decode(unsafe { (*cmd).resource }) {
        Some(Resource::Cover(i)) => {
            let Some(base) = frame.state.covers.get(usize::from(i)) else {
                return 0;
            };
            unsafe {
                (*leaf).text = base.wire().data.cast();
            }
            (Kind::Cover, view::thumbnail_height(frame.state.layout))
        }
        Some(Resource::MenuIcon(i)) => {
            let Some(&key) = frame.state.texts.keys.get(usize::from(i)) else {
                return 0;
            };
            let Some(&icon) = [0, 1, 2, 3, 3, 4, 5].get(usize::from(key)) else {
                return 0;
            };
            (Kind::Icon, icon)
        }
        Some(Resource::CoverIcon) => (Kind::Icon, 6),
        Some(Resource::MaskCorners) => (Kind::Mask, 0),
        Some(Resource::Placeholder) => (Kind::Placeholder, 0),
        Some(Resource::Ribbon) => (Kind::Ribbon, 0),
        _ => return unsafe { xp_app_home_band_resource(ctx, cmd, leaf) },
    };
    unsafe {
        art.write(Art {
            services: frame.services,
            kind,
            value,
        })
    };
    3
}

unsafe extern "C" fn paint_art(
    owner: *mut c_void,
    _: *const GlyphTarget,
    c: *const Command,
    _: Rect,
) {
    let art = unsafe { &*owner.cast::<Art>() };
    let services = unsafe { &*art.services };
    let rect = unsafe { (*c).rect };
    match art.kind {
        Kind::Icon => unsafe { (services.icon_draw)(art.value as u8, rect) },
        Kind::Mask => unsafe { (services.rounded_mask)(rect, 18, 2) },
        Kind::Placeholder => unsafe { (services.placeholder_draw)(rect) },
        _ => {}
    }
}

type Stamp = unsafe extern "C" fn(*mut c_void, *mut c_void, Draw) -> bool;

#[no_mangle]
unsafe extern "C" fn xp_app_home_sleep_stamp(
    saved: *const Art,
    base: *const c_char,
    screen: Rect,
    c: *const Command,
    ctx: *mut c_void,
    stamp: Stamp,
) -> bool {
    let art = unsafe { &*saved };
    let services = unsafe { &*art.services };
    match art.kind {
        Kind::Cover => {
            if base.is_null() {
                return false;
            }
            let Ok(base) = Text::copy(unsafe { CStr::from_ptr(base) }.to_bytes()) else {
                return false;
            };
            let Some(path) = home_books::thumbnail(services, &base, art.value) else {
                return false;
            };
            let Some(mut bitmap) = Bitmap::open(services, &path) else {
                return false;
            };
            let Some(mut cover) = Thumbnail::load(&mut bitmap, unsafe { (*c).rect }, screen) else {
                return false;
            };
            unsafe { stamp(ctx, ptr::from_mut(&mut cover).cast(), paint_cover) }
        }
        Kind::Ribbon => unsafe { stamp(ctx, ptr::null_mut(), ribbon) },
        _ => unsafe { stamp(ctx, saved.cast_mut().cast(), paint_art) },
    }
}
