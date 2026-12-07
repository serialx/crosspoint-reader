#include "ViewerImagePresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <PreparedScreenText.h>

#include <algorithm>
#include <cstring>

#include "BmpViewerActivity.h"

ViewerImagePresentation::ViewerImagePresentation(GfxRenderer& renderer, int x, int y, int width, int height, bool gray)
    : output{this, writeStream},
      renderer(renderer),
      x(x),
      y(y),
      width(width),
      height(height),
      stride((width + 3) / 4),
      rowsPerChunk(stride > 0 ? CHUNK / stride : 0),
      gray(gray) {}

bool ViewerImagePresentation::allocate() {
  if (renderer.getWriteRows() != 528 || renderer.getWriteOriginY() != 0 || display.isInverted() ||
      renderer.getRenderMode() != GfxRenderer::BW || renderer.grayPlanesAreAbsolute() ||
      renderer.getDisplayWidth() != 792 || renderer.getDisplayHeight() != 528 || width <= 0 || height <= 0 || x < 0 ||
      y < 0 || width > renderer.getScreenWidth() - x || height > renderer.getScreenHeight() - y || !rowsPerChunk ||
      (height + rowsPerChunk - 1) / rowsPerChunk > CHUNKS ||
      (gray && !renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported()))
    return false;
  for (int first = 0; first < height; first += rowsPerChunk) {
    auto& chunk = pixels[first / rowsPerChunk];
    chunk = makeUniqueNoThrow<uint8_t[]>(stride * std::min(rowsPerChunk, height - first));
    if (!chunk) return false;
  }
  return true;
}

uint8_t* ViewerImagePresentation::row(int index) const {
  return pixels[index / rowsPerChunk].get() + (index % rowsPerChunk) * stride;
}

bool ViewerImagePresentation::writeStream(void* raw, uint32_t op, const uint8_t* bytes, size_t len) {
  auto& self = *static_cast<ViewerImagePresentation*>(raw);
  switch (op) {
    case 0:  // Open
      self.written = self.headerBytes = 0;
      self.complete = false;
      return true;
    case 1:  // The decoder writes two little-endian dimensions, then one packed row at a time.
      if (self.headerBytes < 4) {
        const int dim = self.headerBytes == 0 ? self.width : self.height;
        if (len != 2 || bytes[0] != (dim & 255) || bytes[1] != (dim >> 8)) return false;
        self.headerBytes += 2;
      } else {
        if (self.written >= self.height || len != static_cast<size_t>(self.stride)) return false;
        memcpy(self.row(self.written++), bytes, len);
      }
      return true;
    case 2:
      self.complete = self.headerBytes == 4 && self.written == self.height;
      return self.complete;
    default:
      self.complete = false;
      return false;
  }
}

bool ViewerImagePresentation::readBitmap(Bitmap& bitmap) {
  if (bitmap.getRowBytes() <= 0 || bitmap.getRowBytes() > CHUNK) return false;
  auto fileRow = makeUniqueNoThrow<uint8_t[]>(bitmap.getRowBytes());
  if (!fileRow) return false;
  for (int r = 0; r < height; ++r) {
    if (bitmap.readNextRow(row(bitmap.isTopDown() ? r : height - 1 - r), fileRow.get()) != BmpReaderError::Ok)
      return false;
  }
  complete = true;
  return true;
}

bool ViewerImagePresentation::captureHints(BmpViewerActivity& activity) {
  const auto* fonts = renderer.getFontMap().raw();
  if (!complete || !xp_font_screen_pin_resident(fonts)) return false;
  const bool captured = rasterHints(activity);
  return xp_font_screen_end(fonts) && captured;
}

bool ViewerImagePresentation::rasterHints(BmpViewerActivity& activity) {
  auto scratch = makeUniqueNoThrow<uint8_t[]>(80 * 99);
  if (!scratch) return false;
  const auto clip = renderer.getClipRect();
  for (unsigned pass = 0; pass < (gray ? 3u : 1u); ++pass) {
    PreparedScreenText labels(renderer);
    labels.beginPreparation();
    memset(scratch.get(), 255, 80 * 99);
    {
      GfxRenderer::PreparedPlane target(renderer, scratch.get(), 0, 80, static_cast<GfxRenderer::RenderMode>(pass),
                                        pass != 0);
      renderer.setClipRect(0, 0, renderer.getScreenWidth(), renderer.getScreenHeight());
      activity.drawBootHints();
      renderer.setClipRect(clip[0], clip[1], clip[2], clip[3]);
    }
    if (!labels.finishPass()) return false;
    for (unsigned light = 0; light < 2; ++light) {
      auto& mask = hints[pass][light];
      mask = makeUniqueNoThrow<uint8_t[]>(528 * EDGE);
      if (!mask) return false;
      const uint8_t bg = light ? 255 : 0;
      for (int first = 0; first < 528; first += 80) {
        const int count = std::min(80, 528 - first);
        if (!labels.beginBand()) return false;
        memset(scratch.get(), bg, count * 99);
        {
          GfxRenderer::PreparedPlane target(renderer, scratch.get(), first, count,
                                            static_cast<GfxRenderer::RenderMode>(pass), pass != 0);
          renderer.setClipRect(0, 0, renderer.getScreenWidth(), renderer.getScreenHeight());
          activity.drawBootHints();
          renderer.setClipRect(clip[0], clip[1], clip[2], clip[3]);
        }
        if (!labels.finishPass()) return false;
        for (int r = 0; r < count; ++r) {
          const uint8_t* src = scratch.get() + 99 * r;
          if (!std::all_of(src, src + 99 - EDGE, [bg](uint8_t v) { return v == bg; })) return false;
          memcpy(mask.get() + (first + r) * EDGE, src + 99 - EDGE, EDGE);
        }
      }
    }
  }
  return true;
}

bool ViewerImagePresentation::paint(void* raw, const XpGlyphTarget& target, uint8_t pass) {
  const auto& self = *static_cast<ViewerImagePresentation*>(raw);
  memset(target.buffer, 0xff, target.bufferLen);
  const XpImageTarget t{
      target.buffer, target.bufferLen, target.stride, target.originY,     target.rows,
      target.width,  target.height,    pass,          target.orientation, static_cast<uint8_t>(pass != 0)};
  for (int first = 0; first < self.height; first += self.rowsPerChunk) {
    xp_viewer_packed_rows(&t, self.x, self.y + first, self.width, std::min(self.rowsPerChunk, self.height - first),
                          self.row(first));
  }
  for (int y = 0; y < target.rows; ++y) {
    auto* dest = target.buffer + (y + 1) * target.stride - EDGE;
    const size_t offset = (target.originY + y) * EDGE;
    for (int x = 0; x < EDGE; ++x)
      dest[x] = (dest[x] & self.hints[pass][1][offset + x]) | (~dest[x] & self.hints[pass][0][offset + x]);
  }
  return true;
}

bool ViewerImagePresentation::show() {
  ResidentImageFrame frame(renderer, paint, this);
  if (!frame.install()) {
    LOG_DBG("BMP", "Band refusal: source-install");
    return false;
  }
  if (!gray) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return true;
  }
  renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute);
  frame.setPass(1);
  renderer.copyGrayscaleLsbBuffers();
  frame.setPass(2);
  renderer.copyGrayscaleMsbBuffers();
  renderer.displayGrayBuffer();
  frame.setPass(0);
  renderer.cleanupGrayscaleWithFrameBuffer();
  return true;
}
#endif
