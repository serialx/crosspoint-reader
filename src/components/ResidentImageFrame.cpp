#include "ResidentImageFrame.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <cstring>

ResidentImageFrame::ResidentImageFrame(GfxRenderer& renderer, Paint paint, void* context)
    : paint(paint), context(context) {
  XpPageTarget page{};
  renderer.pageTarget(page, false);
  target = page.glyphs;
}

ResidentImageFrame::~ResidentImageFrame() {
  if (installed) display.setResidentTextSource(nullptr);
}

bool ResidentImageFrame::raster(uint16_t y, uint16_t rows) {
  auto band = target;
  band.originY = y;
  band.rows = rows;
  band.strip = 1;
  band.buffer = scratch.get();
  band.bufferLen = STRIDE * rows;
  return paint(context, band, pass);
}

bool ResidentImageFrame::install(const uint8_t passToMirror, const bool invert) {
  return prepare(passToMirror, invert) && installPrepared();
}

XpDisplaySource* ResidentImageFrame::prepare(const uint8_t passToMirror, const bool invert) {
  invertWire = invert;
  mirrorPass = target.buffer ? passToMirror : UINT8_MAX;
  if (target.width != WIDTH || target.height != HEIGHT || target.bufferLen != STRIDE * HEIGHT ||
      target.stride != STRIDE || target.strip || target.scanning || target.plane != 0)
    return nullptr;
  scratch = makeUniqueNoThrow<uint8_t[]>(STRIDE * ROWS);
  constexpr auto last = (HEIGHT - 1) / ROWS * ROWS;
  if (!scratch || !raster(last, HEIGHT - last)) return nullptr;
  source = {sizeof(source), this, scratch.get(), STRIDE * ROWS, ROWS, WIDTH, feed};
  return &source;
}

bool ResidentImageFrame::installPrepared() {
  installed = display.setResidentTextSource(&source);
  return installed;
}

uint32_t ResidentImageFrame::feed(void* ctx, uint8_t* dest, uint16_t y, uint16_t rows) {
  auto& self = *static_cast<ResidentImageFrame*>(ctx);
  if (dest != self.scratch.get() || !rows || rows > ROWS || y + rows > HEIGHT ||
      (self.firstBand ? y + rows != HEIGHT || rows != HEIGHT % ROWS : !self.raster(y, rows))) {
    display.abandonResidentText();
    return XP_DISPLAY_INVALID;
  }
  self.firstBand = false;
  ++self.calls;
  if (self.pass == self.mirrorPass && HEIGHT - y - rows == self.mirrored) {
    memcpy(self.target.buffer + STRIDE * y, dest, STRIDE * rows);
    self.mirrored += rows;
  }
  if (self.invertWire) {
    for (size_t i = 0; i < STRIDE * rows; ++i) dest[i] = ~dest[i];
  }
  return XP_DISPLAY_OK;
}
#endif
