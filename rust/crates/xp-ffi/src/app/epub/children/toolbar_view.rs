pub(in crate::app::epub) type ToolbarPaint<'a> =
    dyn FnMut(&xp_ui::ffi::SceneView, &xp_ui::ffi::Paint) -> bool + 'a;

use super::{
    list as drawing,
    owned::{Toolbar, ToolbarFrame, ToolbarRow},
    physical::Physical,
};
use crate::app::abi;
use core::{
    ffi::{c_void, CStr},
    fmt::Write,
};
use xp_core::glyph::GlyphTarget;
use xp_ui::{
    ffi::{Paint, SceneView},
    reader_chrome::{hits, list, toolbar},
    scene::{Arena, Command, Error, Rect, Refresh},
};

// Borrowed Rust render inputs, never retained by the toolbar or sent through C.
pub(super) struct Content<'a> {
    pub(super) panel: bool,
    pub(super) dense: bool,
    pub(super) active_tool: i32,
    pub(super) progress_permille: i32,
    pub(super) chapter: Option<&'a CStr>,
    pub(super) page_info: Option<&'a CStr>,
    pub(super) panel_title: Option<&'a CStr>,
    pub(super) count: i32,
    pub(super) selected: i32,
}
struct Rows<'a, 'b> {
    services: &'a abi::Resources,
    content: &'a Content<'b>,
    fill: &'a mut dyn FnMut(i32, &mut ToolbarRow) -> bool,
    rows: &'a mut [ToolbarRow; 16],
    first: &'a mut u16,
    count: &'a mut u16,
    indicator: &'a mut [u8; 16],
}
impl Rows<'_, '_> {
    fn text(&self, handle: u32) -> Option<abi::Text> {
        let label = match handle {
            list::TITLE => self.content.chapter,
            list::PROGRESS => self.content.page_info,
            list::HEADER => self.content.panel_title,
            toolbar::PAGE => {
                return Some(abi::Text::from_terminated(
                    &self.indicator[..=self.indicator.iter().position(|b| *b == 0)?],
                ))
            }
            1..list::HEADER => {
                let index = u16::try_from((handle - 1) / 2).ok()?;
                let row = self.row_ref(index).ok()?;
                return Some(if (handle - 1).is_multiple_of(2) {
                    row.label.wire()
                } else {
                    row.value.wire()
                });
            }
            _ => None,
        }?;
        Some(abi::Text::from_terminated(label.to_bytes_with_nul()))
    }
    fn row_ref(&self, index: u16) -> Result<&ToolbarRow, Error> {
        let offset = index
            .checked_sub(*self.first)
            .filter(|offset| *offset < *self.count)
            .ok_or(Error::Invalid)?;
        Ok(&self.rows[usize::from(offset)])
    }
}
impl list::Resources for Rows<'_, '_> {
    fn window(&mut self, first: u16, count: u16) -> Result<(), Error> {
        *self.count = 0;
        if usize::from(count) > self.rows.len()
            || i32::from(first) + i32::from(count) > self.content.count
        {
            return Err(Error::Invalid);
        }
        for index in 0..usize::from(count) {
            if !(self.fill)(i32::from(first) + index as i32, &mut self.rows[index]) {
                return Err(Error::Invalid);
            }
        }
        *self.first = first;
        *self.count = count;
        Ok(())
    }
    fn row(&mut self, index: u16) -> Result<list::Row, Error> {
        let row = self.row_ref(index)?;
        let base = u32::from(index) * 2 + 1;
        Ok(list::Row {
            label: base,
            value: if row.value.is_empty() { 0 } else { base + 1 },
            toggle: u8::from(row.toggle),
            checked: u8::from(row.checked),
            ..Default::default()
        })
    }
    fn width(&mut self, handle: u32, font: i32, style: u8) -> Result<i32, Error> {
        drawing::width(self.services, self.text(handle), font, style)
    }
    fn height(
        &mut self,
        handle: u32,
        font: i32,
        style: u8,
        lines: u8,
        width: i16,
    ) -> Result<i32, Error> {
        drawing::height(self.services, self.text(handle), font, style, lines, width)
    }
    fn line(&mut self, font: i32) -> Result<i32, Error> {
        drawing::line(self.services, font)
    }
}
struct Drawing<'a, 'b, 'c> {
    rows: &'a Rows<'b, 'c>,
    physical: &'a Physical,
    #[cfg(all(
        feature = "display-uc8253",
        target_os = "none",
        not(feature = "reader-strips"),
        not(feature = "app-test")
    ))]
    spare: &'a mut [Command],
    #[cfg(all(
        feature = "display-uc8253",
        target_os = "none",
        not(feature = "reader-strips"),
        not(feature = "app-test")
    ))]
    layout: (&'a xp_ui::model::ListState, &'a list::Theme),
}
impl Drawing<'_, '_, '_> {
    unsafe extern "C" fn valid(context: *mut c_void, handle: u32, generation: u32) -> u8 {
        let this = unsafe { &*context.cast::<Self>() };
        u8::from(
            generation == 1
                && ((toolbar::CONTENTS..=toolbar::NEXT).contains(&handle)
                    || this.rows.text(handle).is_some()),
        )
    }
    unsafe extern "C" fn paint(
        context: *mut c_void,
        _: *const GlyphTarget,
        command: *const Command,
        clip: Rect,
    ) {
        let this = unsafe { &*context.cast::<Self>() };
        let command = unsafe { &*command };
        if command.kind == xp_ui::scene::Kind::Bitmap as u8 {
            unsafe { (this.physical.toolbar_icon)(command.resource, command.rect, clip) };
        } else if let Some(text) = this.rows.text(command.resource) {
            unsafe { (this.rows.services.text_draw)(command, clip, text) };
        }
    }
}
#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "reader-strips"),
    not(feature = "app-test")
))]
#[no_mangle]
unsafe extern "C" fn xp_epub_toolbar_spare(
    drawing: &mut Drawing<'_, '_, '_>,
    bytes: &mut usize,
    labels: &mut *const c_void,
) -> *mut u8 {
    *labels = core::ptr::from_ref(drawing.rows).cast();
    *bytes = core::mem::size_of_val(drawing.spare);
    drawing.spare.as_mut_ptr().cast()
}

#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "reader-strips"),
    not(feature = "app-test")
))]
#[no_mangle]
unsafe extern "C" fn xp_epub_toolbar_text(rows: &Rows<'_, '_>, handle: u32) -> *const u8 {
    rows.text(handle)
        .map_or(core::ptr::null(), |text| text.data)
}

struct Indicator<'a> {
    bytes: &'a mut [u8; 16],
    used: usize,
}
impl Write for Indicator<'_> {
    fn write_str(&mut self, text: &str) -> core::fmt::Result {
        let end = self.used + text.len();
        if end >= self.bytes.len() {
            return Err(core::fmt::Error);
        }
        self.bytes[self.used..end].copy_from_slice(text.as_bytes());
        self.bytes[end] = 0;
        self.used = end;
        Ok(())
    }
}
impl Toolbar {
    /// Caller holds the render lifetime lock and the parent's resource guard.
    #[inline(never)]
    pub(super) unsafe fn render(
        &self,
        services: &'static abi::Resources,
        physical: &Physical,
        content: &Content<'_>,
        fill: &mut dyn FnMut(i32, &mut ToolbarRow) -> bool,
        paint_scene: &mut ToolbarPaint<'_>,
    ) -> Result<u16, Error> {
        #[cfg(all(
            feature = "display-uc8253",
            target_os = "none",
            not(feature = "reader-strips"),
            not(feature = "app-test")
        ))]
        unsafe {
            self.forget_command_source()
        };
        let result = unsafe { self.paint(services, physical, content, fill, paint_scene, None) };
        if result.is_err() {
            self.model.with(|model| {
                model.ready = false;
                model.contact = Default::default();
            });
        }
        result
    }
    unsafe fn paint(
        &self,
        services: &'static abi::Resources,
        physical: &Physical,
        content: &Content<'_>,
        fill: &mut dyn FnMut(i32, &mut ToolbarRow) -> bool,
        paint_scene: &mut ToolbarPaint<'_>,
        previous_theme: Option<&list::Theme>,
    ) -> Result<u16, Error> {
        let count = u16::try_from(content.count.max(0)).map_err(|_| Error::Invalid)?;
        let mut state = self.model.with(|model| model.navigation);
        state.selected = content
            .selected
            .clamp(-1, (content.count.max(0) - 1).max(-1));
        state.active = -1;
        state.follow = u8::from(previous_theme.is_none() && state.selected >= 0);
        let frame = unsafe { &mut *self.frame.get() };
        let ToolbarFrame {
            commands,
            theme,
            rows,
            first,
            count: window_count,
            page_indicator,
            next,
            next_hits,
        } = frame;
        if let Some(saved) = previous_theme {
            *theme = *saved;
        } else {
            unsafe {
                physical.sample_theme(
                    services,
                    theme,
                    xp_ui::reader_chrome::runtime::ThemeMode::Toolbar,
                )
            }?;
        }
        if !commands.recover(services) {
            return Err(Error::Capacity);
        }
        let model = toolbar::Model {
            panel: u8::from(content.panel),
            dense_rows: u8::from(content.dense),
            active_tool: content.active_tool,
            progress_permille: content.progress_permille,
            chapter_title: if content.chapter.is_some() {
                list::TITLE
            } else {
                0
            },
            page_info: if content.page_info.is_some() {
                list::PROGRESS
            } else {
                0
            },
            panel_title: if content.panel_title.is_some() {
                list::HEADER
            } else {
                0
            },
            ..Default::default()
        };
        let mut rows = Rows {
            services,
            content,
            fill,
            rows,
            first,
            count: window_count,
            indicator: page_indicator,
        };
        'capacity: loop {
            *next = state;
            for pass in 0..4 {
                *next_hits = hits::Layout::new(6, 1);
                let mut arena = Arena::with_hit_sink(commands.as_mut_slice(), next_hits)?;
                *next = match toolbar::view(
                    &mut arena, *next, model, *theme, &mut rows, count, 16, 1,
                ) {
                    Ok(next) => next,
                    Err(Error::Capacity) if commands.grow(services) => continue 'capacity,
                    Err(error) => return Err(error),
                };
                if next.follow != 0 && content.panel && pass < 3 {
                    continue;
                }
                let scene = arena.finish(Refresh::None, 1)?;
                let page_rows = if next.drawn > 0 {
                    next.drawn
                } else {
                    next.visible
                }
                .max(1);
                rows.indicator.fill(0);
                let mut indicator = Indicator {
                    bytes: rows.indicator,
                    used: 0,
                };
                write!(
                    indicator,
                    "{}/{}",
                    next.top / page_rows + 1,
                    (content.count.max(0) + page_rows - 1) / page_rows
                )
                .map_err(|_| Error::Invalid)?;
                let command_count = scene.commands.len();
                #[cfg(not(all(
                    feature = "display-uc8253",
                    target_os = "none",
                    not(feature = "reader-strips"),
                    not(feature = "app-test")
                )))]
                let command_ptr = scene.commands.as_ptr();
                #[cfg(all(
                    feature = "display-uc8253",
                    target_os = "none",
                    not(feature = "reader-strips"),
                    not(feature = "app-test")
                ))]
                let (command_ptr, spare) = {
                    let (used, rest) = commands.as_mut_slice().split_at_mut(command_count);
                    (used.as_ptr(), rest)
                };
                let view = SceneView {
                    commands: command_ptr,
                    text: core::ptr::null(),
                    interactions: core::ptr::null(),
                    generation: 1,
                    command_count: command_count as u16,
                    text_len: 0,
                    interaction_count: 0,
                    refresh: Refresh::None as u8,
                    reserved: 0,
                };
                let mut drawing = Drawing {
                    rows: &rows,
                    physical,
                    #[cfg(all(
                        feature = "display-uc8253",
                        target_os = "none",
                        not(feature = "reader-strips"),
                        not(feature = "app-test")
                    ))]
                    spare,
                    #[cfg(all(
                        feature = "display-uc8253",
                        target_os = "none",
                        not(feature = "reader-strips"),
                        not(feature = "app-test")
                    ))]
                    layout: (next, theme),
                };
                let paint = Paint {
                    context: (&mut drawing as *mut Drawing<'_, '_, '_>).cast(),
                    clear: None,
                    text: None,
                    resource_valid: Some(Drawing::valid),
                    resource: Some(Drawing::paint),
                };
                if !paint_scene(&view, &paint) {
                    return Err(Error::Invalid);
                }
                self.publish(next, *next_hits);
                return Ok(view.command_count);
            }
            return Err(Error::Invalid);
        }
    }
}

#[cfg(test)]
#[path = "toolbar_view/tests.rs"]
mod tests;

#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "reader-strips"),
    not(feature = "app-test")
))]
impl Toolbar {
    unsafe fn forget_command_source(&self) {
        let commands = (&mut *self.frame.get()).commands.as_mut_slice();
        crate::app::scene::forget_command_source((commands.as_ptr(), commands.len()));
    }
}

#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "reader-strips"),
    not(feature = "app-test")
))]
impl Drop for Toolbar {
    fn drop(&mut self) {
        unsafe { self.forget_command_source() };
    }
}

#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "reader-strips"),
    not(feature = "app-test")
))]
mod baseline {
    extern crate alloc;
    use super::*;
    use crate::app::{resources::Text, stable_owner::allocate};
    use alloc::{boxed::Box, vec::Vec};
    use xp_ui::model::ListState;

    struct SavedToolbar {
        layout: ListState,
        theme: list::Theme,
        model: toolbar::Model,
        title: [Text; 3],
        count: i32,
        first: u16,
        rows: Vec<ToolbarRow>,
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_toolbar_operands(
        drawing: &Drawing<'_, '_, '_>,
    ) -> *mut SavedToolbar {
        let capture = || {
            let data = drawing.rows;
            let c = data.content;
            let copy = |text: Option<&CStr>| Text::copy(text.map_or(&[][..], CStr::to_bytes)).ok();
            let title = [copy(c.chapter)?, copy(c.page_info)?, copy(c.panel_title)?];
            let mut rows = Vec::new();
            rows.try_reserve_exact(usize::from(*data.count)).ok()?;
            for row in data.rows.get(..usize::from(*data.count))? {
                rows.push(ToolbarRow {
                    label: Text::copy(row.label.bytes()).ok()?,
                    value: Text::copy(row.value.bytes()).ok()?,
                    toggle: row.toggle,
                    checked: row.checked,
                });
            }
            let model = toolbar::Model {
                panel: c.panel.into(),
                dense_rows: c.dense.into(),
                active_tool: c.active_tool,
                progress_permille: c.progress_permille,
                chapter_title: c.chapter.is_some().into(),
                page_info: c.page_info.is_some().into(),
                panel_title: c.panel_title.is_some().into(),
                ..Default::default()
            };
            allocate(|out: *mut SavedToolbar| {
                out.write(SavedToolbar {
                    layout: *drawing.layout.0,
                    theme: *drawing.layout.1,
                    model,
                    title,
                    count: c.count,
                    first: *data.first,
                    rows,
                });
            })
        };
        capture().map_or(core::ptr::null_mut(), Box::into_raw)
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_toolbar_reopen(
        saved: &SavedToolbar,
        ctx: *mut c_void,
        draw: unsafe extern "C" fn(*mut c_void, &SceneView, &Paint) -> bool,
    ) -> bool {
        let Some(app) = crate::app::app() else {
            return false;
        };
        let Some(physical) = app.child_drawing else {
            return false;
        };
        let Some(toolbar) = Toolbar::try_new(app.runtime) else {
            return false;
        };
        toolbar.model.with(|s| s.navigation = saved.layout);
        let title = |index: usize, present: u32| {
            (present != 0).then(|| CStr::from_ptr(saved.title[index].wire().data.cast()))
        };
        let m = &saved.model;
        let content = Content {
            panel: m.panel != 0,
            dense: m.dense_rows != 0,
            active_tool: m.active_tool,
            progress_permille: m.progress_permille,
            chapter: title(0, m.chapter_title),
            page_info: title(1, m.page_info),
            panel_title: title(2, m.panel_title),
            count: saved.count,
            selected: saved.layout.selected,
        };
        toolbar
            .paint(
                app.resources,
                physical,
                &content,
                &mut |index, dest| {
                    let Some(row) = index
                        .checked_sub(i32::from(saved.first))
                        .and_then(|i| saved.rows.get(i as usize))
                    else {
                        return false;
                    };
                    dest.toggle = row.toggle;
                    dest.checked = row.checked;
                    dest.label.assign(row.label.bytes()).is_ok()
                        && dest.value.assign(row.value.bytes()).is_ok()
                },
                &mut |scene, paint| draw(ctx, scene, paint),
                Some(&saved.theme),
            )
            .is_ok()
    }

    #[no_mangle]
    unsafe extern "C" fn xp_epub_toolbar_operands_release(saved: *mut SavedToolbar) {
        drop(Box::from_raw(saved));
    }
}
