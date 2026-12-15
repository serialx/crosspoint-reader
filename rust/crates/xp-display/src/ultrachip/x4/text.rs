//! The SDK owns the PSRAM composition workspace. Only this panel drives the bus.
use super::*;
use core::ffi::c_void;

#[repr(C)]
pub struct TextComposer {
    ctx: *mut c_void,
    allocate: unsafe extern "C" fn(*mut c_void) -> bool,
    invalidate: unsafe extern "C" fn(*mut c_void),
    begin: unsafe extern "C" fn(*mut c_void, *const u8, bool, bool),
    stage: unsafe extern "C" fn(*mut c_void, u8, *const u8, u16, u16) -> *const u8,
    compose: unsafe extern "C" fn(*mut c_void, u8, *mut Selectors) -> bool,
    finish: unsafe extern "C" fn(*mut c_void),
    base: unsafe extern "C" fn(*mut c_void) -> *const u8,
    ink: unsafe extern "C" fn(*mut c_void) -> *const u8,
    image: *const [u8; 254],
}

#[repr(C)]
#[derive(Default)]
struct Selectors {
    low: *const u8,
    high: *const u8,
    profile: *const u8,
    voltage: u8,
    clean: bool,
}

#[derive(PartialEq, Eq, Clone, Copy)]
pub(super) enum Page {
    Disabled,
    Empty,
    Staging,
    Shown,
}

impl X4 {
    // The C3 band build has no PSRAM composer. Make this constant across
    // the FFI boundary so the text and packet uploads are removed at link time.
    #[inline]
    pub(super) fn composer(&self) -> Option<&'static TextComposer> {
        if cfg!(all(feature = "ssd1677-resident", target_arch = "riscv32")) {
            None
        } else {
            self.composer
        }
    }

    /// # Safety
    /// The SDK keeps this table and its context alive and exclusive to the panel.
    /// Planes cover 48000 initialized bytes until the next mutating callback.
    /// Profiles cover five 42/49-byte rows, image covers 254 bytes or is null.
    pub unsafe fn bind_text(&mut self, composer: &'static TextComposer) {
        self.composer = Some(composer);
    }
    pub fn reader(&mut self, reading: bool) {
        self.reading = reading;
    }
    pub fn text_pending(&self) -> bool {
        self.composer().is_some() && self.pending_text
    }
    pub(super) fn text_enabled(&self) -> bool {
        self.composer().is_some() && self.reading && self.page != Page::Disabled
    }
    pub(super) fn reset_text(&mut self) {
        self.pending_text = false;
        self.restore_owed = false;
        self.page = match self.composer() {
            Some(c) if unsafe { (c.allocate)(c.ctx) } => Page::Empty,
            _ => Page::Disabled,
        };
    }
    pub(super) fn invalidate_text(&mut self) {
        if let Some(c) = self.composer() {
            unsafe { (c.invalidate)(c.ctx) };
            if self.page != Page::Disabled {
                self.page = Page::Empty;
            }
        }
    }
    pub(super) fn restore_text(&mut self, bus: &mut impl Bus, fast: bool) {
        if !core::mem::take(&mut self.restore_owed) || !fast || self.has(STATE_NEED_FULL) {
            return;
        }
        if let Some(c) = self.composer() {
            Self::wait(bus, TAG_UC8179_GRAY_BASE_READY);
            let ink = unsafe { core::slice::from_raw_parts((c.ink)(c.ctx), self.size()) };
            self.buffered_plane(bus, 0x10, ink, None, true);
            self.set(STATE_OLD_VALID, true);
        }
    }
    pub(super) fn mono_mode(&mut self, bus: &mut impl Bus, mode: u32) -> u32 {
        if self.composer().is_none() {
            return mode;
        }
        let leaving = if self.is8179() {
            self.restore_owed
        } else {
            self.page == Page::Shown
        };
        let mode = if mode == 2 && leaving && !self.reading {
            1
        } else {
            mode
        };
        self.restore_text(bus, mode == 2);
        mode
    }
    pub(super) fn begin_text(
        &mut self,
        bus: &mut impl Bus,
        data: Option<&mut impl Image>,
        fallback: u32,
    ) -> Result<(), u32> {
        let Some(c) = self.composer() else {
            return Err(INVALID);
        };
        let Some(data) = data.filter(|d| !d.resident() && d.bytes().len() == self.size()) else {
            return Err(INVALID);
        };
        if self.is8179() {
            self.restore_bw(bus);
            self.set(STATE_DIRECT_PASS, false);
            self.direct_planes = 0;
        }
        let full = fallback != 2 || self.has(STATE_NEED_FULL);
        let clean = full && !self.has(STATE_NEED_FULL) && self.page == Page::Shown;
        if full && !clean {
            self.display(bus, data, fallback, false)?;
        }
        self.set(STATE_ABSOLUTE_INPUT, false);
        unsafe { (c.begin)(c.ctx, data.bytes().as_ptr(), clean, full && !clean) };
        self.page = Page::Staging;
        Ok(())
    }
    pub fn strip(
        &mut self,
        bus: &mut impl Bus,
        plane: u8,
        data: Option<&[u8]>,
        y: u16,
        rows: u16,
    ) -> Result<(), u32> {
        let Some(c) = self.composer() else {
            return Ok(());
        };
        if plane > 1 || data.is_some_and(|d| d.len() != usize::from(rows) * 100) {
            return Err(INVALID);
        }
        let ptr = unsafe {
            (c.stage)(
                c.ctx,
                plane,
                data.map_or(core::ptr::null(), |d| d.as_ptr()),
                y,
                rows,
            )
        };
        if !ptr.is_null() && self.page != Page::Staging {
            let mut full = unsafe { core::slice::from_raw_parts(ptr, self.size()) };
            if plane == 0 {
                self.lsb(bus, Some(&mut full))?;
            } else {
                self.msb(bus, Some(&mut full))?;
            }
        }
        Ok(())
    }
    pub(super) fn display_text(&mut self, bus: &mut impl Bus, off: bool) -> Result<(), u32> {
        let Some(c) = self.composer() else {
            return Err(INVALID);
        };
        let mut s = Selectors::default();
        self.restore_owed = false;
        if !unsafe { (c.compose)(c.ctx, self.vcom, &mut s) } {
            self.invalidate_text();
            self.set(STATE_NEED_FULL, true);
            return Ok(());
        }
        let low = unsafe { core::slice::from_raw_parts(s.low, self.size()) };
        let high = unsafe { core::slice::from_raw_parts(s.high, self.size()) };
        let len = if self.is8179() { 42 } else { 49 };
        let lut = unsafe { core::slice::from_raw_parts(s.profile, 5 * len) };
        Self::wait(
            bus,
            self.tag(TAG_UC8179_GRAY_READY, TAG_UC8279_X4_GRAY_BASE_READY),
        );
        if self.is8179() {
            self.buffered_plane(bus, 0x10, low, None, false);
            self.buffered_plane(bus, 0x13, high, None, false);
        }
        Self::bytes(bus, 0, &[self.config.psr0, self.psr1()]);
        Self::bytes(bus, 3, &[self.pfs()]);
        Self::bytes(bus, 0xe1, &[2]);
        if !self.is8179() {
            bus.cmd(0x2a);
            bus.data_span(&[0; 3]);
        }
        for (i, row) in lut.chunks_exact(len).enumerate() {
            bus.cmd(0x20 + i as u8);
            bus.data_span(row);
        }
        if self.is8179() {
            Self::bytes(bus, 0x50, &[0x29, 7]);
        } else {
            Self::bytes(bus, 0x50, &[if s.clean { 0x97 } else { 0xd7 }]);
            self.buffered_plane(bus, 0x10, low, None, false);
            bus.cmd(0x11);
            self.buffered_plane(bus, 0x13, high, None, false);
            bus.cmd(0x11);
        }
        self.on(bus, self.tag(TAG_UC8179_GRAY_PON, TAG_UC8279_X4_GRAY_PON));
        Self::bytes(bus, 0x82, &[s.voltage]);
        self.default_voltage = s.voltage == self.vcom;
        if !self.is8179() {
            Self::bytes(bus, 0, &[self.config.psr0, self.psr1()]);
        }
        bus.cmd(0x12);
        unsafe { (c.finish)(c.ctx) };
        self.page = Page::Shown;
        self.set(STATE_GRAY_ONCE | STATE_REDRIVE, true);
        self.set(STATE_NEED_FULL | STATE_OLD_VALID | STATE_SYNCED, false);
        self.pending_text = true;
        if off {
            self.finish_text(bus);
            self.off(bus, self.tag(TAG_UC8179_POF, TAG_UC8279_X4_GRAY_POF));
        }
        Ok(())
    }
    pub fn finish_text(&mut self, bus: &mut impl Bus) {
        if !self.text_pending() {
            return;
        }
        self.pending_text = false;
        bus.refresh_wait(self.tag(TAG_UC8179_DRF, TAG_UC8279_X4_DRF));
        if bus.busy_level() == 0 {
            self.invalidate_text();
            self.restore_owed = false;
            self.set(STATE_NEED_FULL, true);
        }
    }
    pub(super) fn cleanup_text(
        &mut self,
        bus: &mut impl Bus,
        data: Option<&mut impl Image>,
    ) -> Result<bool, u32> {
        if !self.is8179() || self.page != Page::Shown {
            self.finish_text(bus);
        }
        let Some(c) = self.composer() else {
            return Ok(false);
        };
        match self.page {
            Page::Disabled | Page::Empty => return Ok(false),
            Page::Staging => {
                if let Some(data) = data {
                    self.display(bus, data, 2, true)?;
                } else {
                    let mut base =
                        unsafe { core::slice::from_raw_parts((c.base)(c.ctx), self.size()) };
                    self.display(bus, &mut base, 2, true)?;
                }
            }
            Page::Shown if self.is8179() => self.restore_owed = true,
            Page::Shown => {
                let ink = unsafe { core::slice::from_raw_parts((c.ink)(c.ctx), self.size()) };
                self.buffered_plane(bus, 0x10, ink, None, true);
                self.buffered_plane(bus, 0x13, ink, None, true);
                self.set(STATE_OLD_VALID, true);
            }
        }
        Ok(true)
    }
    pub(super) fn packet(&self) -> Option<&'static [u8; 254]> {
        if !matches!(self.variant, 2 | 3 | 0x67..=0x69) {
            return None;
        }
        unsafe { self.composer()?.image.as_ref() }
    }
}
