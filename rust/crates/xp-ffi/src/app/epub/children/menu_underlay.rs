use super::{
    launch::menu_progress,
    list::{BandResources, Drawing, HeaderSample, Presentation},
    menu::Items,
    menu_view::{MenuRows, Toggles},
    owned::{allocate, ListFrame, Menu, Percent},
    percent::Labels,
    physical::Physical,
};
use crate::app::{epub::EpubSession, resources::Text, scene};
use core::{ffi::c_void, ptr};
use xp_core::glyph::GlyphTarget;
use xp_ui::{
    ffi::{Paint, SceneView},
    reader_chrome::{list, menu, runtime::ThemeMode, ListModel},
    scene::{Command, Rect, Refresh, Scene},
};

extern crate alloc;

#[derive(Clone, Copy)]
struct Completed {
    command_count: u16,
    items: Items,
    selected: i32,
    top: i32,
    active: i32,
    menu: menu::State,
    toggles: Toggles,
    header: HeaderSample,
}

#[derive(Clone, Copy)]
pub(in crate::app::epub) struct Visit {
    page: i32,
    pages: i32,
    progress: Option<i32>,
    completed: Option<Completed>,
}

impl Visit {
    pub(super) fn new(
        page: i32,
        pages: i32,
        progress: Option<i32>,
    ) -> Option<alloc::boxed::Box<Self>> {
        unsafe {
            allocate(|out: *mut Self| {
                out.write(Self {
                    page,
                    pages,
                    progress,
                    completed: None,
                })
            })
        }
    }
}

use super::super::state::ChildIntent;

pub(super) fn completed(
    parent: &EpubSession,
    owner: &Menu,
    paint: &Presentation<'_>,
    menu: menu::State,
    toggles: Toggles,
) {
    let list = &paint.frame.next.list;
    let frame = paint.header.map(|header| Completed {
        command_count: paint.list.command_count,
        items: owner.items,
        selected: list.selected,
        top: list.top,
        active: list.active,
        menu,
        toggles,
        header,
    });
    parent.model(|s| {
        if let ChildIntent::Menu(Some(visit)) = &mut s.child {
            visit.completed = frame
        }
    });
}

pub(super) fn obscured(parent: &EpubSession) {
    parent.model(|s| {
        if let ChildIntent::Menu(Some(visit)) = &mut s.child {
            visit.completed = None
        }
    });
}

const INTERVAL: u32 = 0x4000_0000;

struct Layers<'a, 'b> {
    base: Drawing<'a>,
    labels: &'b Labels<'b>,
}
impl Layers<'_, '_> {
    unsafe extern "C" fn label(ctx: *mut c_void, handle: u32) -> *const u8 {
        let layers = unsafe { &*ctx.cast::<Self>() };
        let value = if handle & INTERVAL != 0 {
            layers.labels.text(handle ^ INTERVAL)
        } else {
            layers.base.rows.text(handle)
        };
        value.map_or(ptr::null(), |v| v.data)
    }
    unsafe extern "C" fn valid(ctx: *mut c_void, handle: u32, generation: u32) -> u8 {
        let layers = unsafe { &*ctx.cast::<Self>() };
        if handle & INTERVAL != 0 {
            unsafe {
                Labels::valid(
                    ptr::from_ref(layers.labels).cast_mut().cast(),
                    handle ^ INTERVAL,
                    generation,
                )
            }
        } else {
            unsafe {
                Drawing::valid(
                    ptr::from_ref(&layers.base).cast_mut().cast(),
                    handle,
                    generation,
                )
            }
        }
    }
    unsafe extern "C" fn draw(
        ctx: *mut c_void,
        target: *const GlyphTarget,
        c: *const Command,
        clip: Rect,
    ) {
        let layers = unsafe { &*ctx.cast::<Self>() };
        if unsafe { (*c).resource } & INTERVAL != 0 {
            let mut command = unsafe { *c };
            command.resource ^= INTERVAL;
            unsafe {
                Labels::paint(
                    ptr::from_ref(layers.labels).cast_mut().cast(),
                    target,
                    &command,
                    clip,
                )
            };
        } else {
            unsafe {
                Drawing::paint(
                    ptr::from_ref(&layers.base).cast_mut().cast(),
                    target,
                    c,
                    clip,
                )
            };
        }
    }
}

#[inline(never)]
pub(super) unsafe fn present(
    parent: &EpubSession,
    physical: &Physical,
    owner: &Percent,
    labels: &Labels<'_>,
    overlay: &SceneView,
    slot: *mut c_void,
    delivery: *mut c_void,
    refresh: impl FnOnce(),
) -> bool {
    let Some(visit) = parent.model(|s| match &s.child {
        ChildIntent::Percent(Some(visit)) => Some(**visit),
        _ => None,
    }) else {
        return false;
    };
    let Some(saved) = &visit.completed else {
        return false;
    };
    let access = unsafe { parent.borrowed_resources() };
    let Some(book) = parent.book(&access) else {
        return false;
    };
    let Some(title) =
        super::super::book::with_book_text(book, super::super::session_book::title, |title| {
            Text::copy(unsafe { title.bytes() }?).ok()
        })
        .flatten()
    else {
        return false;
    };
    let Some(progress) = menu_progress(
        parent.resources,
        visit.page,
        visit.pages,
        visit.progress.unwrap_or(0),
        visit.progress.is_some(),
    ) else {
        return false;
    };
    let Some(mut frame) = (unsafe { allocate(|out| ListFrame::initialize(out, 0)) }) else {
        return false;
    };
    frame.commands = super::commands::Commands::fixed(saved.command_count + overlay.command_count);
    if unsafe { physical.sample_theme(parent.resources, &mut frame.theme, ThemeMode::List) }
        .is_err()
    {
        return false;
    }
    let mut rows = MenuRows {
        owner: None,
        services: parent.resources,
        items: &saved.items,
        title: &title,
        progress: &progress,
        state: saved.menu,
        toggles: saved.toggles,
    };
    let mut snapshot = ListModel::new(saved.selected);
    snapshot.list.top = saved.top;
    snapshot.list.active = saved.active;
    snapshot.list.follow = 0;
    let Ok(base) = (unsafe {
        frame.build_scene(
            snapshot,
            list::Screen::Menu,
            parent.resources,
            &mut rows,
            saved.items.actions().len() as u16,
            19,
        )
    }) else {
        return false;
    };
    let count = usize::from(base.command_count) + usize::from(overlay.command_count);
    let Some(commands) = frame.commands.as_mut_slice().get_mut(..count) else {
        return false;
    };
    let overlay_commands = unsafe {
        core::slice::from_raw_parts(overlay.commands, usize::from(overlay.command_count))
    };
    for (dest, source) in commands[usize::from(base.command_count)..]
        .iter_mut()
        .zip(overlay_commands)
    {
        *dest = *source;
        if dest.resource != 0 {
            dest.resource |= INTERVAL
        }
    }
    let scene = Scene {
        commands,
        text: &[],
        interactions: &[],
        generation: 1,
        refresh: Refresh::None,
    };
    let view = SceneView {
        commands: commands.as_ptr(),
        command_count: commands.len() as u16,
        ..*overlay
    };
    let mut layers = Layers {
        base: Drawing {
            rows: &mut rows,
            services: parent.resources,
            physical,
        },
        labels,
    };
    let paint = Paint {
        context: ptr::from_mut(&mut layers).cast(),
        clear: None,
        text: None,
        resource_valid: Some(Layers::valid),
        resource: Some(Layers::draw),
    };
    let args = BandResources {
        text: Layers::label,
        frozen: &saved.header,
        observed: ptr::null_mut(),
        kind: list::Screen::Menu,
        flags: 0,
        storage: slot,
        labels: super::list::ReplayLabels {
            owner: ptr::from_ref(owner).cast(),
            context: ptr::from_ref(parent).cast(),
            text: None,
        },
        rebuild: Some(replay),
        delivery,
        overlay_count: overlay.command_count,
    };
    let Some(_source) = (unsafe {
        scene::try_bands(
            &scene,
            scene::SimpleScreen::ReaderList,
            ptr::from_ref(&args).cast(),
            core::mem::size_of_val(&args),
            &view,
            &paint,
        )
    }) else {
        return false;
    };
    refresh();
    true
}

// The retained Percent child owns the stock interval commands and labels. Its menu sibling has already exited.
unsafe extern "C" fn replay(
    owner: *const c_void,
    parent: *const c_void,
    count: u16,
    request: *mut c_void,
) -> bool {
    let owner = unsafe { &*owner.cast::<Percent>() };
    let parent = unsafe { &*parent.cast::<EpubSession>() };
    let frame = unsafe { &*owner.frame.get() };
    if usize::from(count) > frame.commands.len() {
        return false;
    }
    let labels = Labels::new(parent.resources, &frame.labels);
    let view = SceneView {
        commands: frame.commands.as_ptr(),
        command_count: count,
        text: ptr::null(),
        interactions: ptr::null(),
        generation: 1,
        text_len: 0,
        interaction_count: 0,
        refresh: Refresh::None as u8,
        reserved: 0,
    };
    unsafe {
        present(
            parent,
            &parent.leaves.child_drawing,
            owner,
            &labels,
            &view,
            ptr::null_mut(),
            request,
            || {},
        )
    }
}
