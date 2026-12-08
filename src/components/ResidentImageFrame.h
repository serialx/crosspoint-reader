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
  bool install(uint8_t mirrorPass = 0, bool invertWire = false);
  XpDisplaySource* prepare(uint8_t mirrorPass, bool invertWire);
  bool installPrepared();
  const uint8_t* logicalBand(uint16_t first, uint16_t rows) { return raster(first, rows) ? scratch.get() : nullptr; }
  unsigned bands() const { return calls; }
  void repaintFirstBand() { firstBand = false; }
  void setPass(uint8_t next) { pass = next; }

 private:
  static constexpr unsigned WIDTH = 792, HEIGHT = 528, STRIDE = WIDTH / 8, ROWS = 80;
  Paint paint;
  void* context;
  XpGlyphTarget target{};
  std::unique_ptr<uint8_t[]> scratch;
  XpDisplaySource source{};
  uint8_t pass = 0;
  unsigned mirrored = 0, calls = 0;
  uint8_t mirrorPass = 0;
  bool firstBand = true;
  bool installed = false, invertWire = false;

  bool raster(uint16_t y, uint16_t rows);
  static uint32_t feed(void*, uint8_t*, uint16_t y, uint16_t rows);
};
#endif
