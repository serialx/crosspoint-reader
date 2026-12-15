use super::retained::{data, Memory, RetainedConfig};
use super::*;
use xp_display::ssd2677::Ssd2677;
#[repr(C)]
struct State {
    header: Header,
    panel: Ssd2677,
    platform: *const Platform,
    scratch: *mut [u8; 1024],
}
const _: () = assert!(size_of::<State>() <= 16 + 8 * size_of::<*const c_void>());
const _: () = assert!(align_of::<State>() <= align_of::<*const c_void>());
#[inline(always)]
pub(super) unsafe fn dispatch(action: Action<'_>) -> u32 {
    match action {
        Action::Size => size_of::<State>() as u32,
        Action::Align => align_of::<State>() as u32,
        Action::Init {
            storage,
            config,
            options,
        } => {
            if config.width != 800
                || config.height != 480
                || config.variant > 1
                || config.flags != 0
            {
                return INVALID;
            }
            let Some(scratch) = RetainedConfig::get(config, options, 1024) else {
                return INVALID;
            };
            storage.cast::<State>().write(State {
                header: Header::new(SSD2677),
                panel: Ssd2677::new(config.variant == 1, 800, 480),
                platform: options.platform,
                scratch: scratch.cast(),
            });
            OK
        }
        Action::Drop(storage) => {
            let state = storage.cast::<State>();
            (*state).panel.release(&mut Memory((*state).platform));
            core::ptr::drop_in_place(state);
            OK
        }
        Action::Capabilities { storage, mode } => {
            (*storage.cast::<State>()).panel.capabilities(mode)
        }
        Action::Execute {
            storage,
            bus,
            request: r,
            result,
        } => {
            if r.mode > 2 || r.flags & !3 != 0 {
                return INVALID;
            }
            let data = if r.operation == OP_SSD_TEXT {
                None
            } else {
                match data(r, 48000) {
                    Ok(value) => value,
                    Err(status) => return status,
                }
            };
            let state = storage.cast::<State>();
            let panel = &mut (*state).panel;
            let chunk = &mut *(*state).scratch;
            let mut memory = Memory((*state).platform);
            let off = r.flags & FLAG_TURN_OFF != 0;
            match r.operation {
                OP_SSD_TEXT_BEGIN => {
                    let Some(fb) = data else {
                        return INVALID;
                    };
                    if !panel.begin_text(bus, fb, r.arg, chunk) {
                        return OK;
                    }
                }
                OP_SSD_TEXT => {
                    let Some(text) = xp_display::ssd::TextSource::borrow(r.data, r.data_len, 48000)
                    else {
                        return INVALID;
                    };
                    panel.text(bus, text, &mut memory, chunk);
                }
                OP_SSD_TEXT_FAILED => panel.text_failed(),
                OP_SSD_GRAY_PENDING => {
                    if !panel.gray_pending() {
                        return OK;
                    }
                }
                OP_SSD_OVERLAY => {
                    let rect = xp_display::ssd::Overlay {
                        frame: data,
                        x: r.x,
                        y: r.y,
                        width: r.width,
                        height: r.height,
                    };
                    if !panel.overlay(bus, rect, chunk) {
                        return OK;
                    }
                }
                OP_READER_REFRESH => panel.reader(r.arg != 0),
                OP_BACKGROUND => panel.background(r.arg != 0),
                OP_RESYNC => panel.resync(),
                OP_BEGIN => panel.begin(bus, &mut memory),
                OP_SSD2677_INIT => panel.init(bus),
                OP_SSD2677_HISTORY => panel.init_history(&mut memory),
                OP_SLEEP => panel.sleep(bus),
                OP_POWER_OFF_BETWEEN_FRAMES => panel.power_off_between_frames(bus),
                OP_DISPLAY | OP_DISPLAY_START | OP_GRAY_BASE => {
                    if let Some(fb) = data {
                        panel.display(bus, fb, r.mode, off, chunk);
                    }
                }
                OP_DISPLAY_WINDOW => {
                    if let Some(fb) = data {
                        panel.display(bus, fb, 2, off, chunk);
                    }
                }
                OP_GRAY_BEGIN => {
                    if let Some(fb) = data {
                        panel.gray_begin(bus, fb, r.mode, r.arg, off, chunk, &mut memory);
                    }
                }
                OP_GRAY_LSB => {
                    if let Some(fb) = data {
                        panel.gray_lsb(fb, &mut memory);
                    }
                }
                OP_GRAY_MSB => {
                    if let Some(fb) = data {
                        panel.gray_msb(bus, fb, chunk);
                    }
                }
                OP_GRAY_DISPLAY | OP_GRAY_CALIBRATE => {
                    if let Some(fb) = data {
                        panel.gray_display(bus, fb, r.operation != OP_GRAY_CALIBRATE && off, chunk);
                    }
                }
                OP_DISPLAY_FINISH
                | OP_SEED_PREVIOUS
                | OP_GRAY_PRECONDITION
                | OP_GRAY_STRIP
                | OP_GRAY_PREPARE
                | OP_GRAY_CLEANUP
                | OP_GRAY_REVERT
                | OP_SKIP_INITIAL_RESYNC
                | OP_BEGIN_WORK
                | OP_ABORT_POST
                | OP_QUERY
                | OP_MAINTENANCE
                | OP_IDLE
                | OP_COMPLETE_NEXT
                | OP_FULL_COMPLETES
                | OP_ACCENT
                | OP_FAST_CUTOFF
                | OP_HOLD_FULL
                | OP_CUSTOM_LUT => {}
                _ => return UNSUPPORTED,
            }
            if !result.is_null() {
                *result = RESULT_COMMITTED;
            }
            OK
        }
        Action::Extra { .. } => UNSUPPORTED,
    }
}
