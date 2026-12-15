//! Native geometry is fixed after board detection and remains valid for detached consumers.
pub(super) struct BandGeometry {
    pub(super) width: usize,
    pub(super) height: usize,
    pub(super) stride: usize,
}

impl BandGeometry {
    pub(super) fn current() -> Self {
        #[cfg(feature = "ssd1677-resident")]
        let x4 = unsafe {
            extern "C" {
                fn xp_native_x4_resident_bands() -> bool;
            }
            xp_native_x4_resident_bands()
        };
        #[cfg(not(feature = "ssd1677-resident"))]
        let x4 = false;
        if x4 {
            Self {
                width: 800,
                height: 480,
                stride: 100,
            }
        } else {
            Self {
                width: 792,
                height: 528,
                stride: 99,
            }
        }
    }
    pub(super) fn first(&self) -> usize {
        #[cfg(feature = "ssd1677-resident")]
        let reverse_x4 = unsafe {
            extern "C" {
                fn xp_native_uc8179_resident_bands() -> bool;
            }
            xp_native_uc8179_resident_bands()
        };
        #[cfg(not(feature = "ssd1677-resident"))]
        let reverse_x4 = false;
        if self.height == 480 && !reverse_x4 {
            0
        } else {
            (self.height - 1) / 80 * 80
        }
    }
    pub(super) fn first_rows(&self) -> usize {
        (self.height - self.first()).min(80)
    }
}
