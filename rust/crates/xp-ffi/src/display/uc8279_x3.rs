use super::ultrachip::data;
use super::*;
use xp_display::frame::Source;
use xp_display::ultrachip::x3::Uc8279X3;
#[repr(C)]
struct State {
    header: Header,
    synced_home: u32,
    panel: Uc8279X3,
}
const _: () = assert!(size_of::<State>() <= 20);
const _: () = assert!(align_of::<State>() <= align_of::<*const c_void>());
#[inline(always)]
pub(super) unsafe fn dispatch(action: Action<'_>) -> u32 {
    match action {
        Action::Size => size_of::<State>() as u32,
        Action::Align => align_of::<State>() as u32,
        Action::Init {
            storage, config, ..
        } => {
            if config.width != 792
                || config.height != 528
                || config.flags != 0
                || !config.controller_config.is_null()
            {
                return INVALID;
            }
            storage.cast::<State>().write(State {
                header: Header::new(UC8279_X3),
                synced_home: 0,
                panel: Uc8279X3::new(792, 528),
            });
            OK
        }
        Action::Drop(storage) => {
            core::ptr::drop_in_place(storage.cast::<State>());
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
            let state = storage.cast::<State>();
            if r.operation != OP_QUERY {
                (*state).synced_home = 0;
            }
            let p = &mut (*state).panel;
            let value = match execute(p, bus, r, None) {
                Ok(value) => value,
                Err(error) => return error,
            };
            if !result.is_null() {
                *result = value;
            }
            OK
        }
        Action::Extra { .. } => UNSUPPORTED,
    }
}

fn execute(
    p: &mut Uc8279X3,
    bus: &mut impl xp_display::Bus,
    r: &DisplayRequest,
    source: Option<&mut dyn Source>,
) -> Result<u32, u32> {
    let off = r.flags & FLAG_TURN_OFF != 0;
    let factory = r.flags & FLAG_FACTORY != 0;
    let mut value = RESULT_COMMITTED;
    match r.operation {
        OP_BEGIN => p.begin(bus),
        OP_SLEEP => p.sleep(bus),
        OP_DISPLAY | OP_DISPLAY_WINDOW | OP_DISPLAY_START => {
            let Some(d) = source else {
                return Err(INVALID);
            };
            if r.mode > 2 {
                return Err(INVALID);
            }
            if r.operation == OP_DISPLAY_START {
                p.start(bus, d, r.mode, off)?;
                value |= RESULT_ASYNC;
            } else {
                p.display(
                    bus,
                    d,
                    if r.operation == OP_DISPLAY_WINDOW {
                        2
                    } else {
                        r.mode
                    },
                    off,
                )?;
            }
        }
        OP_DISPLAY_FINISH => {
            let Some(d) = source else {
                return Err(INVALID);
            };
            p.finish(bus, d)?;
        }
        OP_GRAY_BEGIN => {
            if r.mode > 2 || r.arg > 2 {
                return Err(INVALID);
            }
            if r.mode != 2 && source.is_none() {
                return Err(INVALID);
            }
            p.gray_begin(bus, source, r.mode, r.arg, off)?;
        }
        OP_GRAY_BASE => {
            let Some(d) = source else {
                return Err(INVALID);
            };
            if r.mode > 2 {
                return Err(INVALID);
            }
            p.gray_base(bus, d, r.mode, off)?;
        }
        OP_GRAY_PRECONDITION => p.precondition(bus, r.x, r.y, r.width, r.height),
        OP_GRAY_LSB => p.lsb(bus, source)?,
        OP_GRAY_MSB => p.msb(bus, source)?,
        OP_GRAY_STRIP => {
            if r.mode > 1 {
                return Err(INVALID);
            }
            p.strip(
                bus,
                unsafe { data(r, r.height as usize * 99)? },
                r.mode,
                r.y,
                r.height,
            )?;
        }
        OP_GRAY_DISPLAY => p.gray(bus, off, factory),
        OP_GRAY_CALIBRATE => p.gray(bus, false, true),
        OP_GRAY_CLEANUP => p.cleanup(bus, source)?,
        OP_GRAY_REVERT => p.revert(bus),
        OP_RESYNC => p.resync(),
        OP_SKIP_INITIAL_RESYNC => p.skip_initial(),
        OP_SEED_PREVIOUS | OP_GRAY_PREPARE | OP_BACKGROUND | OP_BEGIN_WORK | OP_ABORT_POST
        | OP_QUERY | OP_MAINTENANCE | OP_IDLE | OP_COMPLETE_NEXT | OP_FULL_COMPLETES
        | OP_ACCENT | OP_FAST_CUTOFF | OP_HOLD_FULL | OP_CUSTOM_LUT => {}
        _ => return Err(UNSUPPORTED),
    }
    Ok(value)
}

pub(super) unsafe fn execute_source(
    storage: *mut c_void,
    bus: &mut &DisplayBus,
    request: &DisplayRequest,
    source: &mut DisplaySource,
    home: Option<xp_display::HomeUpdate>,
) -> Result<u32, u32> {
    let state = storage.cast::<State>();
    let previous = core::mem::take(&mut (*state).synced_home);
    if source.width != 792 || source.rows != 80 || request.flags & FLAG_RESIDENT_SOURCE == 0 {
        return Err(INVALID);
    }
    if !matches!(
        request.operation,
        OP_DISPLAY
            | OP_DISPLAY_START
            | OP_DISPLAY_FINISH
            | OP_DISPLAY_WINDOW
            | OP_GRAY_BASE
            | OP_GRAY_BEGIN
            | OP_GRAY_LSB
            | OP_GRAY_MSB
            | OP_GRAY_CLEANUP
    ) {
        return Err(UNSUPPORTED);
    }
    if let Some(h) = home.filter(|h| {
        h.current != 0
            && request.operation == OP_DISPLAY
            && request.mode <= 2
            && request.flags & FLAG_TURN_OFF == 0
    }) {
        (*state)
            .panel
            .display_home(bus, source, request.mode, false, Some((h, previous)))?;
        (*state).synced_home = h.current;
        return Ok(RESULT_COMMITTED);
    }
    execute(&mut (*state).panel, bus, request, Some(source))
}
