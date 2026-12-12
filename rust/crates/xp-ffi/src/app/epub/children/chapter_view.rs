use super::{
    chapters::{Window, ROWS},
    list::{self as drawing, Rows},
    owned::Chapters,
    physical::Physical,
};
use crate::app::{abi, resources::Text};
use core::ffi::c_void;
use xp_core::i18n::ids::{STR_NO_CHAPTERS, STR_SELECT_CHAPTER};
use xp_ui::{
    reader_chrome::{
        list,
        runtime::{RowSlot, ThemeMode},
    },
    scene::Error,
};

// The production implementation borrows the retained session's resource guard.
// False means label storage failed; TOC read failures use the book's normal fallback.
pub(super) trait ChapterBook {
    fn count(&self) -> Option<i32>;
    fn label(&mut self, index: i32, text: &mut Text) -> bool;
}
struct ChapterRows<'a> {
    services: &'a abi::Resources,
    #[cfg(feature = "app-test")]
    physical: &'a Physical,
    book: &'a mut dyn ChapterBook,
    window: &'a mut Window,
    total: i32,
    present: bool,
    font: i32,
}
#[cfg(feature = "app-test")]
unsafe extern "C" fn prewarm_label(context: *const c_void, index: u32) -> abi::Text {
    let window = unsafe { &*context.cast::<Window>() };
    window
        .labels()
        .get(index as usize)
        .map_or(abi::Text::from_terminated(b"\0"), Text::wire)
}
fn chapter_text(
    window: &Window,
    services: &abi::Resources,
    present: bool,
    handle: u32,
) -> Option<abi::Text> {
    match handle {
        list::HEADER => Some(unsafe { services.translate(STR_SELECT_CHAPTER) }),
        list::EMPTY => Some(if present {
            unsafe { services.translate(STR_NO_CHAPTERS) }
        } else {
            abi::Text::from_terminated(b"\0")
        }),
        1..list::HEADER => {
            let (index, slot) = RowSlot::decode(handle)?;
            if slot != RowSlot::Label {
                return None;
            }
            window.label(i32::from(index)).map(Text::wire)
        }
        _ => None,
    }
}
impl Rows for ChapterRows<'_> {
    #[cfg(all(
        feature = "display-uc8253",
        target_os = "none",
        not(feature = "simple-band-compare")
    ))]
    fn present(&self) -> bool {
        self.present
    }
    #[cfg(all(
        feature = "display-uc8253",
        target_os = "none",
        not(feature = "simple-band-compare")
    ))]
    fn replay_labels(&self) -> drawing::ReplayLabels {
        unsafe extern "C" fn label(
            p: *const c_void,
            s: *const c_void,
            h: u32,
            flags: u8,
        ) -> *const u8 {
            drawing::data(chapter_text(
                unsafe { &*p.cast::<Window>() },
                unsafe { &*s.cast::<abi::Resources>() },
                flags & 2 != 0,
                h,
            ))
        }
        drawing::ReplayLabels {
            owner: core::ptr::from_ref(&*self.window).cast(),
            context: core::ptr::from_ref(self.services).cast(),
            text: Some(label),
        }
    }

    fn text(&self, handle: u32) -> Option<abi::Text> {
        chapter_text(self.window, self.services, self.present, handle)
    }
}
impl list::Resources for ChapterRows<'_> {
    fn window(&mut self, first: u16, _: u16) -> Result<(), Error> {
        let before = (self.window.first(), self.window.labels().len());
        if !self
            .window
            .refresh(self.total, i32::from(first), |index, text| {
                self.book.label(index, text)
            })
        {
            return Err(Error::Invalid);
        }
        if before != (self.window.first(), self.window.labels().len()) {
            #[cfg(feature = "app-test")]
            unsafe {
                (self.physical.prewarm_rows)(
                    self.font,
                    (self.window as *const Window).cast(),
                    prewarm_label,
                    self.window.labels().len() as u32,
                )
            };
            #[cfg(not(feature = "app-test"))]
            unsafe {
                prewarm(self.services, self.font, self.window)
            };
        }
        Ok(())
    }
    fn row(&mut self, index: u16) -> Result<list::Row, Error> {
        self.window.label(i32::from(index)).ok_or(Error::Invalid)?;
        Ok(list::Row {
            label: RowSlot::Label.encode(index),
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
impl Chapters {
    /// Entry has exclusive ownership under the parent's resource guard.
    pub(super) unsafe fn enter(
        &self,
        services: &'static abi::Resources,
        physical: &Physical,
    ) -> bool {
        let frame = unsafe { &mut *self.frame.get() };
        frame.list.forget_source();
        if !frame.list.commands.recover(services) {
            return false;
        }
        unsafe { physical.clear_font_cache(services.font_owner) };
        true
    }
    /// Caller holds the render lifetime lock and the book's resource guard.
    #[inline(never)]
    pub(super) unsafe fn render(
        &self,
        services: &'static abi::Resources,
        physical: &Physical,
        book: &mut dyn ChapterBook,
    ) -> Result<u16, Error> {
        let frame = unsafe { &mut *self.frame.get() };
        frame.list.forget_source();
        let total = book.count();
        let Some(count) = u16::try_from(total.unwrap_or(0)).ok() else {
            self.model.with(|model| model.painted(None));
            return Err(Error::Invalid);
        };
        let snapshot = self.model.with(|model| model.state);
        let sampled =
            unsafe { physical.sample_theme(services, &mut frame.list.theme, ThemeMode::List) };
        let mut rows = ChapterRows {
            services,
            #[cfg(feature = "app-test")]
            physical,
            book,
            window: &mut frame.window,
            total: i32::from(count),
            present: total.is_some(),
            font: frame.list.theme.body_font,
        };
        let result = sampled.and_then(|()| unsafe {
            frame.list.paint(
                snapshot,
                list::Screen::Chapters,
                services,
                physical,
                &mut rows,
                count,
                ROWS as u16,
                true,
            )
        });
        self.model
            .with(|model| model.painted(result.as_ref().ok().map(|paint| paint.frame)));
        if let Ok(prepared) = &result {
            unsafe { (services.refresh)(prepared.list.refresh as u8) };
        }
        result.map(|prepared| prepared.list.command_count)
    }
}

#[cfg(all(
    feature = "display-uc8253",
    target_os = "none",
    not(feature = "simple-band-compare")
))]
impl super::menu_underlay::ChapterNavigation {
    #[inline(never)]
    pub(super) unsafe fn rows(&self, delivery: *mut c_void) -> Option<bool> {
        use crate::app::{app, Target};
        let Target::Epub(reader) = app()?.navigation.current()? else {
            return None;
        };
        if !core::ptr::eq(reader.as_ptr(), self.parent) {
            return None;
        }
        // The parent is current and the caller holds the render lock through delivery.
        let parent = unsafe { reader.as_ref() };
        let access = unsafe { parent.borrowed_resources() };
        let mut book = super::chapter_book::GuardedBook(&access);
        let total = book.count()?;
        let mut frame = unsafe {
            super::owned::allocate(|out: *mut super::owned::ChapterFrame| {
                super::owned::ListFrame::initialize(core::ptr::addr_of_mut!((*out).list), 32);
                Window::initialize(core::ptr::addr_of_mut!((*out).window));
            })
        }?;
        let physical = &parent.leaves.child_drawing;
        unsafe {
            physical
                .sample_theme(parent.resources, &mut frame.list.theme, ThemeMode::List)
                .ok()?
        };
        let mut snapshot = xp_ui::reader_chrome::ListModel::new(self.selected);
        snapshot.list.top = self.top;
        snapshot.list.active = self.active;
        snapshot.list.follow = 0;
        let mut rows = ChapterRows {
            services: parent.resources,
            #[cfg(feature = "app-test")]
            physical,
            book: &mut book,
            window: &mut frame.window,
            total,
            present: true,
            font: frame.list.theme.body_font,
        };
        let scene = unsafe {
            frame.list.build_scene(
                snapshot,
                list::Screen::Chapters,
                parent.resources,
                &mut rows,
                total.try_into().ok()?,
                ROWS as u16,
            )
        }
        .ok()?;
        Some(super::menu_underlay::deliver_navigation(
            &frame.list,
            scene.command_count,
            &mut rows,
            parent.resources,
            physical,
            list::Screen::Chapters,
            core::ptr::null(),
            delivery,
        ))
    }
}

#[cfg(not(feature = "app-test"))]
unsafe fn prewarm(services: &abi::Resources, font: i32, window: &Window) {
    let owner = services
        .font_owner
        .get()
        .cast::<crate::font_registry::Owner>();
    if (*owner).registry.fallback(font) == 0 {
        return;
    }
    let provider = crate::font_registry::xp_font_registry_provider(owner.cast());
    let mut fallback = font;
    for text in window.labels() {
        if text.is_empty() {
            continue;
        }
        let bytes = text.bytes();
        let len = bytes
            .iter()
            .position(|&byte| byte == 0)
            .unwrap_or(bytes.len());
        let text = text.wire();
        fallback = crate::textm::xp_native_resolve(&provider, font, text.data, len, 0);
        if fallback != font {
            break;
        }
    }
    if fallback == font || crate::font_sd::control(owner).face(fallback).is_none() {
        return;
    }
    unsafe extern "C" fn row(context: *const c_void, index: u32) -> *const u8 {
        let window = &*context.cast::<Window>();
        window
            .labels()
            .get(index as usize)
            .map_or(c"…".as_ptr().cast(), |text| text.wire().data)
    }
    crate::font_sd::xp_sd_font_prewarm(
        owner,
        fallback,
        row,
        (window as *const Window).cast(),
        window.labels().len() as u32 + 1,
        1,
        0,
        0,
        1,
    );
}
