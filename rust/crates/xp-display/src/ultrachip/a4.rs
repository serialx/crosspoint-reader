use super::tags::*;
use super::{a4_luts::*, Memory, Plane};
use crate::{constants::*, Bus};

const SCREEN_ON: u16 = 1 << 0;
const GRAY_CONTROLLER: u16 = 1 << 1;
const REDRIVE: u16 = 1 << 2;
const FIRST: u16 = 1 << 3;
const OVERLAY: u16 = 1 << 4;
const BASE_PENDING: u16 = 1 << 5;
const CLEANUP_PAGE: u16 = 1 << 6;
const HISTORY_VALID: u16 = 1 << 7;
const SESSION: u16 = 1 << 8;

const READING: u16 = 1 << 9;
const UI_SHOWN: u16 = 1 << 10;
const DARK: u16 = 1 << 11;
const FULL_TONE: u16 = 1 << 12;
const SIZE: usize = 96 * 552;

pub struct Uc8279cA4 {
    last_refresh: u32,
    vcom: u8,
    flags: u16,
    lsb: Plane,
    msb: Plane,
    base: Plane,
    white: Plane,
    middle: Plane,
    code: Plane,
    light: Plane,
    lighten: Plane,
}

impl Uc8279cA4 {
    fn has(&self, flag: u16) -> bool {
        self.flags & flag != 0
    }
    fn set(&mut self, flag: u16, value: bool) {
        if value {
            self.flags |= flag;
        } else {
            self.flags &= !flag;
        }
    }
    pub const fn new() -> Self {
        Self {
            flags: OVERLAY,
            last_refresh: 0,
            vcom: 0x32,
            code: Plane::new(),
            light: Plane::new(),
            lighten: Plane::new(),
            lsb: Plane::new(),
            msb: Plane::new(),
            base: Plane::new(),
            white: Plane::new(),
            middle: Plane::new(),
        }
    }
    /// # Safety
    /// Use the allocator that supplied this panel's retained planes.
    pub unsafe fn release(&mut self, memory: &mut impl Memory) {
        for plane in [
            &mut self.lsb,
            &mut self.msb,
            &mut self.base,
            &mut self.white,
            &mut self.middle,
            &mut self.code,
            &mut self.light,
            &mut self.lighten,
        ] {
            plane.release(memory);
        }
    }
    pub fn reader(&mut self, enabled: bool) {
        self.set(READING, enabled);
    }
    pub fn full_tone(&mut self, enabled: bool) {
        self.set(FULL_TONE, enabled);
    }
    pub fn background(&mut self, dark: bool) {
        self.set(DARK, dark);
    }
    pub fn idle(&mut self, bus: &mut impl Bus) {
        if self.has(SCREEN_ON)
            && !self.has(BASE_PENDING)
            && bus.clock_ms().wrapping_sub(self.last_refresh) >= 500
        {
            self.power_off(bus);
        }
    }
    pub fn capabilities(&self, mode: u32) -> u32 {
        (if mode == 0 { CAP_OVERLAY } else { CAP_ABSOLUTE }) | CAP_COMBINED | CAP_STRIPS
    }
    fn reset(&mut self, bus: &mut impl Bus) {
        if self.has(SCREEN_ON) {
            self.power_off(bus);
        }
        bus.reset_level(1);
        bus.delay_ms(20);
        bus.reset_level(0);
        bus.delay_ms(10);
        bus.reset_level(1);
        bus.delay_ms(100);
    }
    fn init(&mut self, bus: &mut impl Bus, gray: bool) {
        bus.cmd_data(0, &[0x3f, 0x4a]);
        bus.cmd_data(3, &[0x20]);
        bus.cmd_data(1, &[3, 0, 0x72, 0x72]);
        bus.cmd_data(6, &[0x25, 0x25, 0x3c]);
        bus.cmd_data(0x82, &[self.vcom]);
        bus.cmd_data(0x30, &[0x0f]);
        bus.cmd_data(0x61, &[3, 0, 2, 0x58]);
        bus.cmd_data(0x65, &[0, 0, 0, 0]);
        bus.cmd_data(0xe1, &[2]);
        Self::fill(bus, 0x10, 0xff);
        self.set(SCREEN_ON, false);
        self.on(bus);
        self.set(GRAY_CONTROLLER, gray);
    }
    fn on(&mut self, bus: &mut impl Bus) {
        if !self.has(SCREEN_ON) {
            bus.cmd(4);
            bus.busy_wait(1, TAG_A4_POWER_ON);
            self.set(SCREEN_ON, true);
        }
    }
    fn frame(bus: &mut impl Bus, cmd: u8, data: &[u8], invert: bool) {
        let white = [0xff; 96];
        let mut row = [0; 96];
        bus.cmd(cmd);
        bus.txn_begin();
        for src in data.as_chunks::<96>().0.iter().rev() {
            if invert {
                for (dst, src) in row.iter_mut().zip(src) {
                    *dst = !src;
                }
                bus.txn_write(&row);
            } else {
                bus.txn_write(src);
            }
        }
        for _ in 0..48 {
            bus.txn_write(&white);
        }
        bus.txn_end();
    }
    fn fill(bus: &mut impl Bus, cmd: u8, value: u8) {
        let row = [value; 96];
        bus.cmd(cmd);
        bus.txn_begin();
        for _ in 0..600 {
            bus.txn_write(&row);
        }
        bus.txn_end();
    }
    fn trigger(bus: &mut impl Bus) {
        bus.cmd(0x12);
        bus.busy_wait(1, TAG_A4_REFRESH);
    }
    fn power_off(&mut self, bus: &mut impl Bus) {
        bus.cmd(2);
        bus.busy_wait(1, TAG_A4_POWER_OFF);
        self.set(SCREEN_ON, false);
    }
    fn refresh(&mut self, bus: &mut impl Bus, baseline: Option<&[u8]>, hook: bool) {
        self.on(bus);
        bus.cmd(0x12);
        if !hook || bus.probe(PROBE_A4_IDLE_HOOK, 0) == 0 {
            bus.busy_wait(1, TAG_A4_REFRESH);
        }
        self.last_refresh = bus.clock_ms();
        if let Some(data) = baseline {
            Self::frame(bus, 0x10, data, false);
        }
    }
    pub fn restore_vcom(&self, bus: &mut impl Bus) {
        bus.cmd_data(0x82, &[self.vcom]);
    }
    pub fn set_vcom(&mut self, bus: &mut impl Bus, value: u8) {
        self.vcom = value;
        bus.cmd_data(0x82, &[value]);
    }
    pub fn begin(&mut self, bus: &mut impl Bus) {
        self.set(REDRIVE, false);
        self.set(HISTORY_VALID, false);
        self.set(SESSION, false);
        self.set(BASE_PENDING, false);
        self.reset(bus);
        self.init(bus, false);
        self.set(FIRST, true);
    }
    pub fn display(
        &mut self,
        bus: &mut impl Bus,
        memory: &mut impl Memory,
        data: &[u8],
        mode: u32,
    ) {
        self.display_bw(bus, memory, data, mode, false);
    }
    pub fn display_bw(
        &mut self,
        bus: &mut impl Bus,
        memory: &mut impl Memory,
        data: &[u8],
        mode: u32,
        window: bool,
    ) {
        let after_gray = self.has(HISTORY_VALID);
        // An internal gray-base paint uses the ordinary FAST waveform.
        let hold = (window || !self.has(READING))
            && self.base.0 != data.as_ptr().cast_mut()
            && !self.has(REDRIVE)
            && !after_gray;
        if hold && mode == 2 && !self.has(FIRST | GRAY_CONTROLLER | BASE_PENDING) {
            if let Some(old) = self.base.bytes_mut(SIZE) {
                if old == data {
                    return;
                }
                if !window {
                    let mut changed = false;
                    for (i, (&pixel, previous)) in data.iter().zip(old.iter_mut()).enumerate() {
                        if *previous != pixel
                            && matches!(pixel, 0xaa | 0x55)
                            && ((i % 96 != 0 && data[i - 1] == pixel)
                                || (i % 96 != 95 && data[i + 1] == pixel))
                        {
                            *previous = !pixel;
                            changed = true;
                        }
                    }
                    if changed {
                        Self::frame(bus, 0x10, old, false);
                    }
                }
            }
        }
        self.set(OVERLAY, true);
        self.set(HISTORY_VALID, false);
        self.set(SESSION, false);
        self.set(BASE_PENDING, false);
        if self.has(GRAY_CONTROLLER) {
            self.reset(bus);
            self.init(bus, false);
        }
        self.on(bus);
        let after_ui = self.has(READING) && self.has(UI_SHOWN);
        self.set(UI_SHOWN, !self.has(READING));
        let fast = mode == 2 && !self.has(FIRST);
        bus.cmd_data(0x50, &[if fast { 0xd7 } else { 0x97 }]);
        for (i, row) in (if fast { &FAST } else { &FULL }).iter().enumerate() {
            let mut record = *row;
            if fast && after_ui && matches!(i, 0 | 3) {
                record[1] += 12;
            }
            if fast && self.has(DARK) {
                if i == 4 {
                    record[1] = (record[1] & 0xc0) | 8;
                }
                if i == 3 {
                    record[2] = 0x81;
                }
            }
            if fast && hold {
                if i == 0 {
                    record[1] = 36 + if self.has(DARK) { 1 } else { 0 };
                }
                if i == 4 {
                    record = FAST[1];
                }
            }
            bus.cmd_data(0x20 + i as u8, &record);
        }
        if self.has(FIRST) {
            Self::frame(bus, 0x10, data, false);
            Self::frame(bus, 0x13, data, true);
            self.refresh(bus, None, false);
        }
        if !fast && !self.has(FIRST) {
            Self::frame(bus, 0x10, data, false);
        } else if after_gray && !self.has(FIRST) {
            if let (Some(old), Some(white), Some(middle)) = (
                self.code.bytes_mut(SIZE),
                self.white.bytes(SIZE),
                self.middle.bytes(SIZE),
            ) {
                for i in 0..SIZE {
                    old[i] = white[i] | (middle[i] & !data[i]);
                }
                Self::frame(bus, 0x10, old, false);
            }
        } else if self.has(FIRST) || self.has(REDRIVE) {
            Self::frame(bus, 0x10, data, true);
            self.set(FIRST, false);
        }
        Self::frame(bus, 0x13, data, false);
        self.refresh(bus, Some(data), false);
        let n = SIZE;
        self.base.ensure(memory, n, true);
        if data.as_ptr() != self.base.0 {
            if let Some(base) = self.base.bytes_mut(n) {
                base.copy_from_slice(data);
            }
        }
        self.set(REDRIVE, false);
    }
    // Internal baseline rendering borrows one owned plane while mutating state.
    fn display_base(&mut self, bus: &mut impl Bus, memory: &mut impl Memory, clean: bool) {
        if self.base.present() {
            let ptr = self.base.0;
            let data = unsafe { core::slice::from_raw_parts(ptr, SIZE) };
            self.display(
                bus,
                memory,
                data,
                if clean || self.has(CLEANUP_PAGE) {
                    1
                } else {
                    2
                },
            );
        }
    }
    pub fn gray_begin(
        &mut self,
        bus: &mut impl Bus,
        memory: &mut impl Memory,
        data: Option<&[u8]>,
        mode: u32,
        fallback: u32,
    ) {
        self.set(OVERLAY, mode == 0);
        if !self.has(OVERLAY) {
            return;
        }
        let Some(data) = data else { return };
        self.base.ensure(memory, SIZE, true);
        if let Some(base) = self.base.bytes_mut(SIZE) {
            base.copy_from_slice(data);
            self.set(BASE_PENDING, true);
            self.set(CLEANUP_PAGE, fallback != 2);
        } else {
            self.display(bus, memory, data, fallback);
            bus.probe(PROBE_A4_IDLE_HOOK, 1);
        }
    }
    pub fn copy(
        &mut self,
        memory: &mut impl Memory,
        data: Option<&[u8]>,
        plane: u32,
        y: u16,
        rows: u16,
    ) {
        let Some(data) = data else {
            return;
        };
        if rows == 0 || y as u32 + rows as u32 > 552u32 {
            return;
        }
        let n = SIZE;
        let stride = 96;
        let dst = if plane == 0 {
            &mut self.lsb
        } else {
            &mut self.msb
        };
        dst.ensure(memory, n, true);
        if let Some(dst) = dst.bytes_mut(n) {
            dst[y as usize * stride..(y as usize + rows as usize) * stride].copy_from_slice(data);
        }
    }
    fn send_codes(bus: &mut impl Bus, codes: &[u8]) {
        bus.cmd(0x13);
        bus.txn_begin();
        for chunk in codes.chunks(4096) {
            bus.txn_write(chunk);
        }
        Self::pad_hold(bus);
        bus.txn_end();
    }
    fn pad_hold(bus: &mut impl Bus) {
        for _ in 0..48 {
            bus.txn_write(&[0; 96]);
        }
    }
    fn gray_lut(bus: &mut impl Bus, black: bool, clear: bool) {
        for i in 0..5 {
            let mut record = [0; 49];
            record[..14].copy_from_slice(&GRAY3[if i == 3 { 2 } else { i }]);
            match i {
                2 if !black => record[1] = 0x4e,
                3 => {
                    // Move five frames from hold to white drive.
                    record[9] = record[8] + record[9] - 5;
                    record[8] = 0x85;
                }
                4 if !clear => record[2] = 0x90,
                _ => {}
            }
            bus.cmd_data(0x20 + i as u8, &record);
        }
    }
    fn show_gray3(&mut self, bus: &mut impl Bus, inverted: bool, two: bool) {
        if !self.has(SESSION) {
            self.reset(bus);
            self.init(bus, true);
        } else {
            self.on(bus);
        }
        let (Some(base), Some(gray), Some(dark), Some(white), Some(middle), Some(code)) = (
            self.base.bytes(SIZE),
            self.msb.bytes(SIZE),
            self.lsb.bytes(SIZE),
            self.white.bytes_mut(SIZE),
            self.middle.bytes_mut(SIZE),
            self.code.bytes_mut(SIZE),
        ) else {
            return;
        };
        let mut light = self.light.bytes_mut(SIZE);
        let mut lighten = self.lighten.bytes_mut(SIZE);
        let (mut black, mut clear, mut extra) = (0, 0, 0);
        bus.cmd(0x10);
        bus.txn_begin();
        // Keep history in framebuffer order and stage the second plane in wire order.
        for (wire, y) in (0..552).rev().enumerate() {
            let mut high = [0; 96];
            for (x, h) in high.iter_mut().enumerate() {
                let i = y * 96 + x;
                let at = wire * 96 + x;
                let g = gray[i];
                let w = if inverted {
                    !(base[i] | g)
                } else {
                    base[i] & !g
                };
                let b = !(w | g);
                let l = if two { g & !dark[i] } else { 0 };
                let was_light = light.as_ref().map_or(0, |p| p[i]);
                let new_gray = (g & !middle[i]) | (g & !l & was_light);
                let to_white = w & !white[i];
                *h = to_white | b;
                code[at] = to_white | new_gray;
                black |= b;
                clear |= to_white;
                if let Some(p) = light.as_mut() {
                    p[i] = l;
                }
                if let Some(p) = lighten.as_mut() {
                    p[at] = l & !was_light;
                    extra |= p[at];
                }
                white[i] = w;
                middle[i] = g;
            }
            bus.txn_write(&high);
        }
        Self::pad_hold(bus);
        bus.txn_end();
        Self::send_codes(bus, code);
        bus.cmd_data(0x50, &[0]);
        Self::gray_lut(bus, black != 0, clear != 0);
        self.refresh(bus, None, true);
        if extra != 0 {
            if let Some(mask) = self.lighten.bytes(SIZE) {
                Self::fill(bus, 0x10, 0);
                Self::send_codes(bus, mask);
                // Two white frames and four settle frames.
                for (i, phase) in [6, 0, 0, 0x82, 0].into_iter().enumerate() {
                    let mut row = [0; 49];
                    if phase != 0 {
                        row[..7].copy_from_slice(&[1, phase, 0, 0, 0, 1, 1]);
                    }
                    bus.cmd_data(0x20 + i as u8, &row);
                }
                self.refresh(bus, None, false);
            }
        }
        self.set(HISTORY_VALID | SESSION | REDRIVE, true);
        self.set(FIRST | UI_SHOWN, false);
    }
    pub fn can_window(&self) -> bool {
        self.has(HISTORY_VALID) && self.has(SESSION) && !self.has(BASE_PENDING)
    }
    pub fn window(&mut self, bus: &mut impl Bus, data: &[u8], rect: [u16; 4]) -> bool {
        let [x, y, w, h] = rect.map(usize::from);
        if !self.can_window()
            || data.len() != SIZE
            || w == 0
            || h == 0
            || x + w > 768
            || y + h > 552
        {
            return false;
        }
        self.on(bus);
        let (Some(white), Some(middle), Some(code)) = (
            self.white.bytes_mut(SIZE),
            self.middle.bytes_mut(SIZE),
            self.code.bytes_mut(SIZE),
        ) else {
            return false;
        };
        let mut light = self.light.bytes_mut(SIZE);
        let (mut black, mut clear) = (0, 0);
        bus.cmd(0x10);
        bus.txn_begin();
        code.fill(0);
        for (wire, row) in (0..552).rev().enumerate() {
            let mut high = [0; 96];
            if (y..y + h).contains(&row) {
                let last = (x + w - 1) / 8;
                for byte in x / 8..=last {
                    let mut mask = 0xff;
                    if byte == x / 8 {
                        mask >>= x % 8;
                    }
                    if byte == last {
                        mask &= 0xff << (7 - (x + w - 1) % 8);
                    }
                    let i = row * 96 + byte;
                    let w = data[i] & mask;
                    let to_white = w & !white[i];
                    let to_black = !data[i] & mask & (white[i] | middle[i]);
                    high[byte] = to_black | to_white;
                    code[wire * 96 + byte] = to_white;
                    black |= to_black;
                    clear |= to_white;
                    white[i] = (white[i] & !mask) | w;
                    middle[i] &= !mask;
                    if let Some(p) = light.as_mut() {
                        p[i] &= !mask;
                    }
                }
            }
            bus.txn_write(&high);
        }
        Self::pad_hold(bus);
        bus.txn_end();
        if black | clear != 0 {
            Self::send_codes(bus, code);
            Self::gray_lut(bus, black != 0, clear != 0);
            self.refresh(bus, None, false);
        }
        true
    }
    pub fn gray(&mut self, bus: &mut impl Bus, memory: &mut impl Memory) {
        let overlay = self.has(OVERLAY);
        self.set(OVERLAY, true);
        let n = SIZE;
        if overlay {
            if self.lsb.present() && self.msb.present() && self.base.present() {
                self.white.ensure(memory, n, true);
                self.middle.ensure(memory, n, true);
                self.code.ensure(memory, n, true);
            }
            if !self.lsb.present()
                || !self.msb.present()
                || !self.base.present()
                || !self.white.present()
                || !self.middle.present()
                || !self.code.present()
            {
                if self.has(BASE_PENDING) {
                    self.display_base(bus, memory, false);
                }
                return;
            }
            if self.has(FULL_TONE) {
                self.light.ensure(memory, n, true);
                self.lighten.ensure(memory, n, true);
            }
            let two = self.has(FULL_TONE) && self.light.present() && self.lighten.present();
            if !two {
                if let (Some(g), Some(dark)) = (self.msb.bytes_mut(n), self.lsb.bytes(n)) {
                    for i in 0..n {
                        g[i] &= !dark[i];
                    }
                }
            }
            if !self.has(HISTORY_VALID) {
                if self.has(BASE_PENDING) {
                    self.display_base(bus, memory, true);
                }
                self.set(CLEANUP_PAGE, false);
                if let (Some(dst), Some(src)) = (self.white.bytes_mut(n), self.base.bytes(n)) {
                    dst.copy_from_slice(src);
                }
                if let Some(dst) = self.middle.bytes_mut(n) {
                    dst.fill(0);
                }
                if let Some(light) = self.light.bytes_mut(n) {
                    light.fill(0);
                }
            }
            if self.has(CLEANUP_PAGE) {
                self.show_gray3(bus, true, two);
            }
            self.show_gray3(bus, false, two);
            if self.has(CLEANUP_PAGE) {
                self.show_gray3(bus, false, two);
            }
            self.set(BASE_PENDING, false);
            self.set(CLEANUP_PAGE, false);
            return;
        }
        if !self.lsb.present() || !self.msb.present() {
            return;
        }
        self.set(HISTORY_VALID, false);
        self.set(SESSION, false);
        self.preclear_four_gray(bus);
        self.reset(bus);
        self.init(bus, true);
        if let Some(data) = self.msb.bytes(n) {
            Self::frame(bus, 0x10, data, false);
        }
        if let Some(data) = self.lsb.bytes(n) {
            Self::frame(bus, 0x13, data, false);
        }
        self.set(FIRST, false);
        for (i, row) in GRAY.iter().enumerate() {
            let mut record = *row;
            match i {
                1 => {
                    record[15] = 0x86;
                    record[17] = 0x86;
                }
                2 => {
                    record[9] = 0x83;
                    record[11] = 0x81;
                }
                3 => record[9] = 0x83,
                _ => {}
            }
            bus.cmd_data(0x20 + i as u8, &record);
        }
        Self::trigger(bus);
        Self::fill(bus, 0x10, 0xff);
        self.power_off(bus);
        self.set(REDRIVE, true);
    }
    fn preclear_four_gray(&mut self, bus: &mut impl Bus) {
        if self.has(GRAY_CONTROLLER) {
            self.reset(bus);
            self.init(bus, false);
        }
        self.on(bus);
        bus.cmd_data(0x50, &[0x97]);
        for (i, source) in FULL.iter().enumerate() {
            let mut record = *source;
            for group in record.chunks_exact_mut(7) {
                for count in &mut group[1..=4] {
                    *count = (*count & 0xc0) | ((*count & 0x3f).div_ceil(2));
                }
            }
            bus.cmd_data(0x20 + i as u8, &record);
        }
        Self::fill(bus, 0x13, 0);
        // The pre-clear pair shares one power-on interval and one DTM2 upload.
        Self::trigger(bus);
        self.refresh(bus, None, false);
    }
    pub fn cleanup(&mut self, bus: &mut impl Bus, memory: &mut impl Memory) {
        if self.has(BASE_PENDING) && self.base.present() {
            self.display_base(bus, memory, false);
            bus.probe(PROBE_A4_IDLE_HOOK, 1);
        }
        self.set(BASE_PENDING, false);
    }
    pub fn sleep(&mut self, bus: &mut impl Bus) {
        if self.has(SCREEN_ON) {
            self.power_off(bus);
        }
        bus.cmd_data(7, &[0xa5]);
    }
}

impl Default for Uc8279cA4 {
    fn default() -> Self {
        Self::new()
    }
}
