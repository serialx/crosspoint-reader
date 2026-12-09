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
  band.buffer = source.scratch;
  band.bufferLen = STRIDE * rows;
  return paint(context, band, pass);
}

bool ResidentImageFrame::install(const bool invert) { return prepare(invert) && installPrepared(); }

XpDisplaySource* ResidentImageFrame::prepare(const bool invert, uint8_t* sharedStrip) {
  invertWire = invert;
  if (target.width != WIDTH || target.height != HEIGHT || target.bufferLen != STRIDE * HEIGHT ||
      target.stride != STRIDE || target.strip || target.scanning || target.plane != 0)
    return nullptr;
  if (!sharedStrip) scratch = makeUniqueNoThrow<uint8_t[]>(STRIDE * ROWS);
  source = {sizeof(source), this, sharedStrip ? sharedStrip : scratch.get(), STRIDE * ROWS, ROWS, WIDTH, feed};
  constexpr auto last = (HEIGHT - 1) / ROWS * ROWS;
  if (!source.scratch || !raster(last, HEIGHT - last)) return nullptr;
  return &source;
}

bool ResidentImageFrame::installPrepared(bool replacePendingBaseline) {
  installed = display.setResidentTextSource(&source, replacePendingBaseline);
  return installed;
}

uint32_t ResidentImageFrame::feed(void* ctx, uint8_t* dest, uint16_t y, uint16_t rows) {
  auto& self = *static_cast<ResidentImageFrame*>(ctx);
  if (dest != self.source.scratch || !rows || rows > ROWS || y + rows > HEIGHT ||
      (self.firstBand ? y + rows != HEIGHT || rows != HEIGHT % ROWS : !self.raster(y, rows))) {
    display.abandonResidentText();
    return XP_DISPLAY_INVALID;
  }
  self.firstBand = false;
  ++self.calls;
  if (self.invertWire) {
    for (size_t i = 0; i < STRIDE * rows; ++i) dest[i] = ~dest[i];
  }
  return XP_DISPLAY_OK;
}
#endif
