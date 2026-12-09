#pragma once

#include <GfxRenderer.h>
#include <Memory.h>

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
// One synchronous full-plane caller of the reader's UC8253 row source.
class ResidentImageFrame {
 public:
  using Paint = bool (*)(void*, const XpGlyphTarget&, uint8_t);

  ResidentImageFrame(GfxRenderer& renderer, Paint paint, void* context);
  ~ResidentImageFrame();
  bool install(bool invertWire = false);
  XpDisplaySource* prepare(bool invertWire, uint8_t* sharedStrip = nullptr);
  bool installPrepared(bool replacePendingBaseline = false);
  const uint8_t* logicalBand(uint16_t first, uint16_t rows) { return raster(first, rows) ? source.scratch : nullptr; }
  static bool replayWhite(void*, PresentationSource::Use, void*, DetachedRows*, bool);
  unsigned bands() const { return calls; }
  void repaintFirstBand() { firstBand = false; }
  void setPass(uint8_t next) {
#if XP_BAND_PATH_SSD1677 && FREEINK_DEVICE_X4
    if (installed && pass != next && residentpanel::forward()) firstBand = false;
#endif
    pass = next;
  }

 private:
  static constexpr unsigned ROWS = 80;
  Paint paint;
  void* context;
  XpGlyphTarget target{};
  std::unique_ptr<uint8_t[]> scratch;
  XpDisplaySource source{};
  uint8_t pass = 0;
  unsigned calls = 0;
  bool firstBand = true;
  bool installed = false, invertWire = false;

  bool raster(uint16_t y, uint16_t rows);
  static uint32_t feed(void*, uint8_t*, uint16_t y, uint16_t rows);
};
#endif
