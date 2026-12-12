extern crate alloc;
use crate::ui_plan::{plan_columns, Plan};

#[derive(Default)]
pub(crate) struct History {
    columns: Option<alloc::boxed::Box<[u32; 99]>>,
    generation: u32,
}

#[derive(Default)]
pub(crate) struct Visit {
    screen: u8,
    history: History,
}

impl Visit {
    pub(crate) fn screen(&mut self, screen: u8) -> &mut History {
        if self.screen != screen {
            self.history = History::default();
            self.screen = screen;
        }
        &mut self.history
    }
}

#[repr(C)]
pub(super) struct Window {
    previous: u32,
    current: u32,
    first: u16,
    end: u16,
}

// The prepared presentation holds the render lock and freezes all operands.
#[no_mangle]
unsafe extern "C" fn xp_app_column_damage(
    history: Option<&mut History>,
    screen: u8,
    plan: Option<&Plan>,
    seed: u32,
    pixels: Option<&[u32; 99]>,
    out: &mut Window,
) {
    let history = match history {
        Some(history) => history,
        None => {
            let Some(app) = super::app() else { return };
            (&mut *app.list_history.get()).screen(screen)
        }
    };
    let mut records = [0; 99];
    let columns = if let Some(plan) = plan {
        if !plan_columns(plan, seed, &mut records) {
            return;
        }
        &records
    } else if let Some(pixels) = pixels {
        pixels
    } else {
        return;
    };
    let mut first = 99;
    let mut end = 0;
    if let Some(previous) = history.columns.as_mut() {
        for (i, (old, new)) in previous.iter().zip(columns).enumerate() {
            if old != new {
                first = first.min(i.saturating_sub(1));
                end = (i + 2).min(99);
            }
        }
        **previous = *columns;
    } else {
        history.columns = super::stable_owner::allocate(|p: *mut [u32; 99]| p.write(*columns));
        if history.columns.is_none() {
            return;
        }
    }
    let previous = history.generation;
    // IDs span all visits, including frames prepared but never presented.
    use core::sync::atomic::{AtomicU32, Ordering};
    static NEXT: AtomicU32 = AtomicU32::new(1);
    history.generation = NEXT.load(Ordering::Relaxed);
    NEXT.store(history.generation.wrapping_add(1).max(1), Ordering::Relaxed);
    *out = Window {
        previous,
        current: history.generation,
        first: first as u16,
        end: end as u16,
    };
}
