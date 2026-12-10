#pragma once

#include <GfxRenderer.h>
#include <Memory.h>

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
// Synchronous panel source with one band of raster scratch.
class ResidentImageFrame {
 public:
  using Paint = bool (*)(void*, const XpGlyphTarget&, uint8_t);

  ResidentImageFrame(GfxRenderer& renderer, Paint paint, void* context);
  ~ResidentImageFrame();
  bool install(bool invertWire = false);
  XpDisplaySource* prepare(bool invertWire, uint8_t* sharedStrip = nullptr);
  bool installPrepared(bool replacePendingBaseline = false);
  const uint8_t* logicalBand(uint16_t first, uint16_t rows) {
    return raster(first, rows) ? planes.source.scratch : nullptr;
  }
  static bool replayWhite(void*, PresentationSource::Use, void*, DetachedRows*, bool);
  unsigned bands() const { return calls; }
  void repaintFirstBand() { firstBand = false; }
  void setPass(uint8_t next) {
#if FREEINK_DEVICE_X4
    if (installed && pass != next && BoardConfig::usesX4BandPath()) firstBand = false;
#endif
    pass = next;
  }

 private:
  static constexpr unsigned ROWS = 80;
  Paint paint;
  void* context;
  XpGlyphTarget target{};
  std::unique_ptr<uint8_t[]> scratch;
  XpDisplayPlaneSource planes{};
  static uint32_t feedPlane(void*, uint8_t*, uint16_t, uint16_t, uint8_t);
  uint8_t pass = 0;
  unsigned calls = 0;
  bool firstBand = true;
  bool installed = false, invertWire = false;

  bool raster(uint16_t y, uint16_t rows);
  static uint32_t feed(void*, uint8_t*, uint16_t y, uint16_t rows);
};
#endif
