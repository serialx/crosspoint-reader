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

// File row r takes panel column lastX - r, and band row y lands in file column outEnd - 1 - y.
// One 8x8 bit transpose per source byte. outEnd and rows must be multiples of 8.
void rotate(const uint8_t* strip, int stride, int rows, int outEnd, int lastX, int count, uint8_t* rotated,
            int fileStride) {
  const int firstByte = (lastX - count + 1) / 8, lastByte = lastX / 8;
  for (int y = 0; y < rows; y += 8) {
    // Rows y..y+7 fill bits 0..7 of one file byte.
    const int outByte = (outEnd - 8 - y) / 8;
    for (int b = firstByte; b <= lastByte; ++b) {
      uint64_t x = 0;
      for (int k = 0; k < 8; ++k) x = x << 8 | strip[(y + 7 - k) * stride + b];
      uint64_t t = (x ^ (x >> 7)) & 0x00AA00AA00AA00AAULL;
      x ^= t ^ (t << 7);
      t = (x ^ (x >> 14)) & 0x0000CCCC0000CCCCULL;
      x ^= t ^ (t << 14);
      t = (x ^ (x >> 28)) & 0x00000000F0F0F0F0ULL;
      x ^= t ^ (t << 28);
      for (int j = 0; j < 8; ++j) {
        const int r = lastX - (b * 8 + j);
        if (r >= 0 && r < count) rotated[r * fileStride + outByte] = static_cast<uint8_t>(x >> (56 - 8 * j));
      }
    }
  }
}

BandScreenshot writeBmp(const char* filename, PresentationRows& source) {
  const int width = residentpanel::width(), height = residentpanel::height(), stride = residentpanel::stride();
  const int fileStride = ((height + 31) / 32) * 4;
  // The band panels are 528 or 480 rows high, so whole bytes of file columns come from whole band rows.
  if (height % 8 != 0) return BandScreenshot::Refused;
  auto strip = makeUniqueNoThrow<uint8_t[]>(bandRows * stride);
  // Each file chunk repaints every band. A quarter-screen chunk (13 KB on X3) needs four passes, not 13.
  int chunkRows = (width + 3) / 4;
  auto rotated = makeUniqueNoThrow<uint8_t[]>(chunkRows * fileStride);
  if (!rotated) {
    chunkRows = fileRows;
    rotated = makeUniqueNoThrow<uint8_t[]>(chunkRows * fileStride);
  }
  if (!strip || !rotated) return BandScreenshot::Refused;
  HalFile file;
  if (!ScreenshotUtil::openScreenshot(filename, file)) return BandScreenshot::Failed;
  BmpHeader header;
  createBmpHeader(&header, height, width, BmpRowOrder::BottomUp);
  bool written = file.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header);
  bool painted = true;
  for (int firstFile = 0; written && painted && firstFile < width; firstFile += chunkRows) {
    const int count = std::min(chunkRows, width - firstFile);
    memset(rotated.get(), 0, count * fileStride);
    for (int first = 0; painted && first < height; first += bandRows) {
      const int rows = std::min(bandRows, height - first);
      painted = source.paintRows(strip.get(), first, rows);
      if (!painted) break;
      rotate(strip.get(), stride, rows, height - first, width - 1 - firstFile, count, rotated.get(), fileStride);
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
  c.result = writeBmp(c.filename, source);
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
