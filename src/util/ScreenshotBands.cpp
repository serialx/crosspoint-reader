#include "ScreenshotBands.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <Bitmap.h>
#include <BitmapHelpers.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "ScreenshotRows.h"
#include "ScreenshotUtil.h"
#include "components/ResidentImageFrame.h"

namespace {

constexpr int bandRows = 80, fileRows = 64;

struct Capture {
  GfxRenderer& renderer;
  const PresentationSource& source;
  const char* filename;
  BandScreenshot result = BandScreenshot::Refused;
};

BandScreenshot writeBmp(const char* filename, PresentationRows& source, GfxRenderer::Orientation orientation) {
  const int width = residentpanel::width(), height = residentpanel::height(), stride = residentpanel::stride();
  const bool portrait = orientation == GfxRenderer::Portrait || orientation == GfxRenderer::PortraitInverted;
  const bool inverted = orientation == GfxRenderer::PortraitInverted;
  const int fileWidth = portrait ? height : width;
  const int fileHeight = portrait ? width : height;
  const int fileStride = ((fileWidth + 31) / 32) * 4;
  // The band panels are 528 or 480 rows high, so whole bytes of file columns come from whole band rows.
  if (height % 8 != 0) return BandScreenshot::Refused;
  auto strip = makeUniqueNoThrow<uint8_t[]>(bandRows * stride);
  // Each file chunk repaints every band. A quarter-screen chunk (13 KB on X3) needs four passes, not 13.
  int chunkRows = portrait ? (width + 3) / 4 : bandRows;
  auto rotated = makeUniqueNoThrow<uint8_t[]>(chunkRows * fileStride);
  if (!rotated) {
    chunkRows = fileRows;
    rotated = makeUniqueNoThrow<uint8_t[]>(chunkRows * fileStride);
  }
  if (!strip || !rotated) return BandScreenshot::Refused;
  HalFile file;
  if (!ScreenshotUtil::openScreenshot(filename, file)) return BandScreenshot::Failed;
  BmpHeader header;
  createBmpHeader(&header, fileWidth, fileHeight, BmpRowOrder::BottomUp);
  bool written = file.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header);
  bool painted = true;
  for (int firstFile = 0; written && painted && firstFile < fileHeight; firstFile += chunkRows) {
    const int count = std::min(chunkRows, fileHeight - firstFile);
    memset(rotated.get(), 0, count * fileStride);
    if (!portrait) {
      const bool cw = orientation == GfxRenderer::LandscapeClockwise;
      painted = source.paintRows(strip.get(), cw ? firstFile : height - firstFile - count, count);
      if (!painted) break;
      screenshot::landscape(strip.get(), stride, count, rotated.get(), fileStride, cw);
    }
    for (int first = 0; portrait && painted && first < height; first += bandRows) {
      const int rows = std::min(bandRows, height - first);
      painted = source.paintRows(strip.get(), first, rows);
      if (!painted) break;
      screenshot::portrait(strip.get(), stride, rows, inverted ? first : height - first,
                           inverted ? firstFile + count - 1 : width - 1 - firstFile, count, rotated.get(), fileStride,
                           inverted);
    }
    if (written && painted)
      written = file.write(rotated.get(), count * fileStride) == static_cast<size_t>(count * fileStride);
  }
  written = file.close() && written;
  if (painted && written) return BandScreenshot::NeedsFeedback;
  Storage.remove(filename);
  return painted ? BandScreenshot::Failed : BandScreenshot::Refused;
}

struct Feedback {
  PresentationRows& source;
  GfxRenderer& renderer;
  int left, top, width, height;
  bool border = true;

  static bool paint(void* raw, const XpGlyphTarget& band, uint8_t) {
    auto& self = *static_cast<Feedback*>(raw);
    if (!self.source.paintRows(band.buffer, band.originY, band.rows)) return false;
    if (self.border) {
      self.renderer.beginStripTarget(band.buffer, band.originY, band.rows);
      self.renderer.drawRect(self.left, self.top, self.width, self.height, 2, true);
      self.renderer.endStripTarget();
    }
    return true;
  }
};

void capture(void* context, PresentationRows& source) {
  auto& c = *static_cast<Capture*>(context);
  c.result = writeBmp(c.filename, source, c.renderer.getOrientation());
  if (c.result != BandScreenshot::NeedsFeedback) return;
  LOG_DBG("SCR", "Screenshot saved to %s", c.filename);
  auto& renderer = c.renderer;
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  Feedback feedback{source,
                    renderer,
                    left + 1,
                    top + 1,
                    renderer.getScreenWidth() - left - right - 3,
                    renderer.getScreenHeight() - top - bottom - 3};
  ResidentImageFrame frame(renderer, Feedback::paint, &feedback);
  if (!frame.prepare(display.isInverted()) || !frame.installPrepared(true)) return;
  renderer.displayBuffer();
  delay(1000);
  feedback.border = false;
  frame.repaintFirstBand();
  display.cleanupGrayscaleBuffers(nullptr);
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  renderer.publishPresentation(&c.source);
  LOG_INF("FBF", "Screenshot feedback bands=%u", frame.bands());
  c.result = BandScreenshot::Complete;
}
}  // namespace

BandScreenshot takeBandScreenshot(GfxRenderer& renderer, const PresentationSource& source, const char* filename) {
  Capture captureState{renderer, source, filename};
  source.withPresentationRows(capture, &captureState);
  return captureState.result;
}
#endif
