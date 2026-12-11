//! Decoded artwork owned by a live Home visit. Plans always receive their own copy.
use super::{view, Command, Rect, Resource, Text, Vec};

#[derive(Clone, Copy, PartialEq, Eq)]
pub(super) enum Order {
    Native,
    Logical,
}

const LIMIT: usize = 24_576;

#[derive(Default)]
struct Slot {
    path: Text,
    info: view::Cover,
    mask: Option<Mask>,
}

#[derive(Clone, Copy)]
struct Mask {
    slot: Rect,
    clip: Rect,
    bounds: Rect,
    start: usize,
    end: usize,
}

#[derive(Default)]
pub(super) struct Masks {
    slots: [Slot; 3],
    pixels: Vec<u8>,
    geometry: Option<(Rect, u8, u8)>,
    attempted: bool,
    order: Option<Order>,
}

impl Masks {
    pub(super) fn prepare(&mut self, screen: Rect, theme: u8, orientation: u8) {
        let geometry = Some((screen, theme, orientation));
        if self.geometry != geometry {
            *self = Self::default();
            self.geometry = geometry;
        }
    }

    pub(super) fn info(&self, index: usize, path: &Text) -> Option<view::Cover> {
        let slot = &self.slots[index];
        (slot.path.bytes() == path.bytes() && slot.info.status == 2).then_some(slot.info)
    }

    pub(super) fn identify(&mut self, index: usize, path: Text, info: view::Cover) {
        if self.slots[index].mask.is_some() {
            self.evict_pixels();
        }
        self.slots[index] = Slot {
            path,
            info,
            mask: None,
        };
    }

    fn evict_pixels(&mut self) {
        self.pixels = Vec::new();
        self.attempted = false;
        for slot in &mut self.slots {
            slot.mask = None;
        }
    }

    // A plan refused under memory pressure gets one retry without retained pixels.
    pub(super) fn release_for_retry(&mut self) -> bool {
        if self.pixels.capacity() == 0 {
            return false;
        }
        self.evict_pixels();
        self.attempted = true;
        true
    }

    pub(super) fn reserve(&mut self, commands: &[Command], order: Order) {
        if self.order != Some(order) {
            self.evict_pixels();
            self.order = Some(order);
        }
        if self.attempted {
            return;
        }
        let Some((screen, _, orientation)) = self.geometry else {
            return;
        };
        let mut total = 0;
        for command in commands {
            let Some(Resource::Cover(index)) = Resource::decode(command.resource) else {
                continue;
            };
            let Some(slot) = self.slots.get(usize::from(index)) else {
                continue;
            };
            let info = slot.info;
            let bytes = super::super::home_thumbnail::mask_bytes(
                info,
                command.rect,
                screen,
                (order == Order::Native).then_some(orientation),
            );
            if bytes <= LIMIT - total {
                total += bytes;
            }
        }
        if total > 0 {
            self.attempted = true;
            let _ = self.pixels.try_reserve_exact(total);
        }
    }

    pub(super) fn get(&self, index: usize, slot: Rect, clip: Rect) -> Option<(Rect, &[u8])> {
        let mask = self.slots[index].mask?;
        (mask.slot == slot && mask.clip == clip)
            .then(|| (mask.bounds, &self.pixels[mask.start..mask.end]))
    }

    pub(super) fn path(&self, index: usize) -> &Text {
        &self.slots[index].path
    }

    pub(super) fn save(&mut self, index: usize, slot: Rect, clip: Rect, bounds: Rect, bits: &[u8]) {
        if let Some(old) = self.slots[index].mask.take() {
            self.pixels.drain(old.start..old.end);
            let removed = old.end - old.start;
            for mask in self.slots.iter_mut().filter_map(|slot| slot.mask.as_mut()) {
                if mask.start >= old.end {
                    mask.start -= removed;
                    mask.end -= removed;
                }
            }
        }
        let start = self.pixels.len();
        if bits.len() > self.pixels.capacity().min(LIMIT) - start {
            return;
        }
        self.pixels.extend_from_slice(bits);
        self.slots[index].mask = Some(Mask {
            slot,
            clip,
            bounds,
            start,
            end: self.pixels.len(),
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn cover(size: i16) -> (view::Cover, Command) {
        let rect = Rect {
            x: 0,
            y: 0,
            w: size,
            h: size,
        };
        (
            view::Cover {
                width: size.into(),
                height: size.into(),
                status: 2,
            },
            Command {
                rect,
                resource: Resource::Cover(0).encode(),
                ..Command::default()
            },
        )
    }

    #[test]
    fn reload_and_geometry_invalidate_same_size_art() {
        let (info, command) = cover(8);
        let rect = command.rect;
        let path = || Text::copy(b"/thumb.bmp").unwrap();
        let mut masks = Masks::default();
        masks.prepare(rect, 2, 0);
        masks.identify(0, path(), info);
        masks.reserve(&[command], Order::Native);
        masks.save(0, rect, rect, rect, &[1; 8]);
        assert!(masks.info(0, &Text::copy(b"/other.bmp").unwrap()).is_none());
        assert_eq!(masks.get(0, rect, rect).unwrap().1, &[1; 8]);
        assert!(masks.get(0, rect, Rect { w: 7, ..rect }).is_none());
        assert!(masks.get(0, Rect { w: 7, ..rect }, rect).is_none());
        masks.identify(0, path(), info);
        assert!(masks.get(0, rect, rect).is_none());
        masks.reserve(&[command], Order::Native);
        masks.save(0, rect, rect, rect, &[2; 8]);
        assert_eq!(masks.get(0, rect, rect).unwrap().1, &[2; 8]);
        masks.prepare(rect, 2, 1);
        assert_eq!(masks.pixels.capacity(), 0);
        assert!(masks.info(0, &path()).is_none());
    }

    #[test]
    fn changing_one_clip_keeps_the_other_slots() {
        let (info, command) = cover(8);
        let rect = command.rect;
        let mut other = command;
        other.resource = Resource::Cover(1).encode();
        let mut masks = Masks::default();
        masks.prepare(rect, 0, 0);
        for i in 0..2 {
            masks.identify(i, Text::copy(b"/shared.bmp").unwrap(), info);
        }
        masks.reserve(&[command, other], Order::Native);
        masks.save(0, rect, rect, rect, &[1; 8]);
        masks.save(1, rect, rect, rect, &[2; 8]);
        let clip = Rect { h: 7, ..rect };
        masks.save(0, rect, clip, clip, &[3; 7]);
        assert!(masks.get(0, rect, rect).is_none());
        assert_eq!(masks.get(1, rect, rect).unwrap().1, &[2; 8]);
        assert_eq!(masks.get(0, rect, clip).unwrap().1, &[3; 7]);
        assert!(masks.release_for_retry());
        assert!(masks.get(1, rect, rect).is_none());
        masks.reserve(&[command, other], Order::Native);
        assert_eq!(masks.pixels.capacity(), 0);
    }

    #[test]
    fn failed_reservation_leaves_the_original_decode_available() {
        let (info, command) = cover(16);
        let mut masks = Masks::default();
        masks.prepare(command.rect, 0, 0);
        masks.identify(0, Text::copy(b"/thumb").unwrap(), info);
        let probe = crate::app::home_test_allocator::Probe::new(
            core::alloc::Layout::array::<u8>(32).unwrap(),
        );
        probe.fail_next();
        masks.reserve(&[command], Order::Native);
        masks.save(0, command.rect, command.rect, command.rect, &[3; 32]);
        masks.reserve(&[command], Order::Native);
        assert_eq!(probe.counts(), (1, 0, 0, 0, 1));
        assert!(masks.get(0, command.rect, command.rect).is_none());
        assert_eq!(masks.path(0).bytes(), b"/thumb");
    }

    #[test]
    fn switching_painters_releases_the_other_pixel_layout() {
        let (info, command) = cover(16);
        let rect = Rect {
            w: 7,
            h: 16,
            ..command.rect
        };
        let cmd = Command { rect, ..command };
        let mut masks = Masks::default();
        masks.prepare(command.rect, 2, 0);
        masks.identify(0, Text::copy(b"/thumb").unwrap(), info);
        masks.reserve(&[cmd], Order::Native);
        assert_eq!(masks.pixels.capacity(), 14);
        masks.save(0, rect, rect, rect, &[1; 14]);
        masks.reserve(&[cmd], Order::Logical);
        assert_eq!(masks.pixels.capacity(), 16);
        assert!(masks.get(0, rect, rect).is_none());
        masks.save(0, rect, rect, rect, &[2; 16]);
        assert_eq!(masks.get(0, rect, rect).unwrap().1, &[2; 16]);
    }

    #[test]
    fn oversized_cover_leaves_room_for_small_cover() {
        let (info, big) = cover(512);
        let (small_info, mut small) = cover(8);
        small.resource = Resource::Cover(1).encode();
        let mut masks = Masks::default();
        masks.prepare(big.rect, 0, 0);
        masks.identify(0, Text::copy(b"/wide").unwrap(), info);
        masks.identify(1, Text::copy(b"/small").unwrap(), small_info);
        masks.reserve(&[big, small], Order::Native);
        assert_eq!(masks.pixels.capacity(), 8);
        masks.save(0, big.rect, big.rect, big.rect, &[0; 32768]);
        masks.save(1, small.rect, big.rect, small.rect, &[1; 8]);
        assert!(masks.get(0, big.rect, big.rect).is_none());
        assert_eq!(masks.get(1, small.rect, big.rect).unwrap().1, &[1; 8]);
    }
}
