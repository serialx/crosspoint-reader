#include "ResidentImageFrame.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <cstring>

namespace {
struct WhitePage {
  std::unique_ptr<uint8_t[]> band;
  static bool prepare(void* raw) {
    auto& page = *static_cast<WhitePage*>(raw);
    if (page.band) return true;
    const size_t bytes = residentpanel::stride() * DetachedRows::bandHeight;
    page.band = makeUniqueNoThrow<uint8_t[]>(bytes);
    if (page.band) memset(page.band.get(), 255, bytes);
    return page.band != nullptr;
  }
};

}  // namespace

bool ResidentImageFrame::replayWhite(void*, PresentationSource::Use use, void* context, DetachedRows* detached, bool) {
  if (detached) {
    auto page = makeUniqueNoThrow<WhitePage>();
    if (!page) return false;
    static constexpr DetachedRows::Operations ops{
        [](void* raw, int, int) -> const uint8_t* { return static_cast<WhitePage*>(raw)->band.get(); },
        [](void* raw) { delete static_cast<WhitePage*>(raw); }, WhitePage::prepare,
        [](void* raw) { static_cast<WhitePage*>(raw)->band.reset(); }};
    detached->adopt(page.release(), ops);
    return true;
  }
  PresentationRows rows{nullptr, [](void*, uint8_t* dst, int, int count) {
                          memset(dst, 255, residentpanel::stride() * count);
                          return true;
                        }};
  use(context, rows);
  return true;
}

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
  band.buffer = planes.source.scratch;
  band.bufferLen = residentpanel::stride() * rows;
  return paint(context, band, pass);
}

bool ResidentImageFrame::install(const bool invert) { return prepare(invert) && installPrepared(); }

XpDisplaySource* ResidentImageFrame::prepare(const bool invert, uint8_t* sharedStrip) {
  invertWire = invert;
  if (target.width != residentpanel::width() || target.height != residentpanel::height() ||
      target.bufferLen != residentpanel::stride() * residentpanel::height() ||
      target.stride != residentpanel::stride() || target.strip || target.scanning || target.plane != 0)
    return nullptr;
  if (!sharedStrip) scratch = makeUniqueNoThrow<uint8_t[]>(residentpanel::stride() * ROWS);
  planes.paint_plane = feedPlane;
  planes.source = {sizeof(planes),
                   this,
                   sharedStrip ? sharedStrip : scratch.get(),
                   static_cast<uint32_t>(residentpanel::stride() * ROWS),
                   ROWS,
                   static_cast<uint16_t>(residentpanel::width()),
                   feed};
  const auto first = residentpanel::first();
  if (!planes.source.scratch || !raster(first, residentpanel::firstRows())) return nullptr;
  return &planes.source;
}

bool ResidentImageFrame::installPrepared(bool replacePendingBaseline) {
  installed = display.setResidentTextSource(&planes.source, replacePendingBaseline);
  return installed;
}

uint32_t ResidentImageFrame::feedPlane(void* ctx, uint8_t* dest, uint16_t y, uint16_t rows, uint8_t plane) {
  auto& self = *static_cast<ResidentImageFrame*>(ctx);
  self.firstBand = false;
  ++self.calls;
  auto band = self.target;
  band.originY = y;
  band.rows = rows;
  band.strip = 1;
  band.buffer = dest;
  band.bufferLen = residentpanel::stride() * rows;
  if (!self.paint(self.context, band, plane)) return XP_DISPLAY_INVALID;
  if (self.invertWire) {
    for (size_t i = 0; i < band.bufferLen; ++i) dest[i] = ~dest[i];
  }
  return XP_DISPLAY_OK;
}

uint32_t ResidentImageFrame::feed(void* ctx, uint8_t* dest, uint16_t y, uint16_t rows) {
  auto& self = *static_cast<ResidentImageFrame*>(ctx);
  if (dest != self.planes.source.scratch || !rows || rows > ROWS || y + rows > residentpanel::height() ||
      (self.firstBand ? y != residentpanel::first() || rows != residentpanel::firstRows() : !self.raster(y, rows))) {
    display.abandonResidentText();
    return XP_DISPLAY_INVALID;
  }
  self.firstBand = false;
  ++self.calls;
  if (self.invertWire) {
    for (size_t i = 0; i < residentpanel::stride() * rows; ++i) dest[i] = ~dest[i];
  }
  return XP_DISPLAY_OK;
}
#endif
