#include "ViewerImagePresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <Epub/converters/PngToFramebufferConverter.h>
#include <HalStorage.h>
#include <PreparedScreenText.h>
#include <esp_rom_crc.h>

#include <algorithm>
#include <cmath>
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

bool ViewerImagePresentation::allocate() { return allocateRows(0, height); }

bool ViewerImagePresentation::allocateRows(const int begin, const int end) {
  if (begin < 0 || end < begin || end > height) return false;
  if (renderer.getWriteRows() != 528 || renderer.getWriteOriginY() != 0 || display.isInverted() ||
      renderer.getRenderMode() != GfxRenderer::BW || renderer.grayPlanesAreAbsolute() ||
      renderer.getDisplayWidth() != 792 || renderer.getDisplayHeight() != 528 || width <= 0 || height <= 0 || x < 0 ||
      y < 0 || width > renderer.getScreenWidth() - x || height > renderer.getScreenHeight() - y || !rowsPerChunk ||
      (height + rowsPerChunk - 1) / rowsPerChunk > CHUNKS ||
      (gray && !renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported()))
    return false;
  for (int first = begin / rowsPerChunk * rowsPerChunk; first < end; first += rowsPerChunk) {
    auto& chunk = pixels[first / rowsPerChunk];
    if (chunk) continue;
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

PlacedSleepBitmap::PlacedSleepBitmap(const Bitmap& bitmap, const GfxRenderer& renderer, int left, int top, float cropX,
                                     float cropY)
    : PlacedSleepBitmap(bitmap, renderer, left, top, static_cast<int>(bitmap.getWidth() * cropX / 2),
                        static_cast<int>(bitmap.getHeight() * cropY / 2),
                        std::min({1.0f, renderer.getScreenWidth() / ((1.0f - cropX) * bitmap.getWidth()),
                                  renderer.getScreenHeight() / ((1.0f - cropY) * bitmap.getHeight())}),
                        cropX != 0 || cropY != 0) {}

PlacedSleepBitmap::PlacedSleepBitmap(const Bitmap& bitmap, const GfxRenderer& renderer, int left, int top, int cx,
                                     int cy, float ratio, bool crop)
    : x(left),
      y(top),
      width(std::min(renderer.getScreenWidth() - x, 1 + static_cast<int>((bitmap.getWidth() - 2 * cx - 1) * ratio))),
      height(std::min(renderer.getScreenHeight() - y, 1 + static_cast<int>((bitmap.getHeight() - 2 * cy - 1) * ratio))),
      cropLeft(cx),
      cropTop(cy),
      screenEnd(renderer.getScreenHeight() - y),
      scale(ratio),
      cropped(crop) {}

bool PlacedSleepBitmap::read(Bitmap& bitmap, bool includeWhite, void* context, Pixel pixel) const {
  const int fileBytes = bitmap.getRowBytes();
  if (fileBytes <= 0 || fileBytes > 8192 || x < 0 || y < 0 || width <= 0 || height <= 0) return false;
  const size_t packed = (bitmap.getWidth() + 3) / 4;
  auto row = makeUniqueNoThrow<uint8_t[]>(packed + fileBytes);
  if (!row) return false;
  const bool oneBitFast = bitmap.is1Bit() && !cropped;
  for (int i = 0; i < bitmap.getHeight() - cropTop; ++i) {
    const int logicalY = bitmap.isTopDown() ? i : bitmap.getHeight() - 1 - i;
    const int destY = static_cast<int>(std::floor((logicalY - cropTop) * scale));
    if (!oneBitFast && destY >= screenEnd) break;
    if (bitmap.readNextRow(row.get(), row.get() + packed) != BmpReaderError::Ok) return false;
    if (i < cropTop || destY < 0 || destY >= height) continue;
    for (int col = cropLeft; col < bitmap.getWidth() - cropLeft; ++col) {
      const int destX = static_cast<int>((col - cropLeft) * scale);
      if (destX >= width) break;
      const uint8_t level = (row[col / 4] >> (6 - 2 * (col % 4))) & 3;
      if (includeWhite || level != 3) pixel(context, x + destX, y + destY, level);
    }
  }
  return true;
}

bool PlacedSleepBitmap::readOverlay(const char* path, const Bitmap& original, void* context, Pixel pixel) const {
  HalFile file;
  if (!Storage.openFileForRead("SLP", path, file)) return false;
  Bitmap bitmap(file);
  return bitmap.parseHeaders() == BmpReaderError::Ok && bitmap.getWidth() == original.getWidth() &&
         bitmap.getHeight() == original.getHeight() && bitmap.getBpp() == original.getBpp() &&
         read(bitmap, false, context, pixel);
}

bool ViewerImagePresentation::readPlacedBitmap(Bitmap& bitmap, const PlacedSleepBitmap& place) {
  for (int i = 0; i < height; ++i) memset(row(i), 0xff, stride);
  // BW accumulates ink at coincident samples. Absolute gray overwrites both bits.
  complete = place.read(bitmap, gray, this, [](void* ctx, int x, int y, uint8_t level) {
    auto& self = *static_cast<ViewerImagePresentation*>(ctx);
    self.setPackedPixel(x - self.x, y - self.y, level);
  });
  return complete;
}

bool ViewerImagePresentation::readCoverRows(Bitmap& bitmap, const int first, const int end) {
  if (first == end) return true;
  if (!allocateRows(first, end) || bitmap.getRowBytes() <= 0 || bitmap.getRowBytes() > CHUNK) return false;
  const int fileRow = bitmap.isTopDown() ? first : height - end;
  if (!bitmap.seekUnditheredRow(fileRow)) return false;
  auto scratch = makeUniqueNoThrow<uint8_t[]>(bitmap.getRowBytes());
  if (!scratch) return false;
  for (int n = 0; n < end - first; ++n) {
    const int y = bitmap.isTopDown() ? first + n : end - 1 - n;
    if (bitmap.readNextRow(row(y), scratch.get()) != BmpReaderError::Ok) return false;
  }
  return true;
}

void ViewerImagePresentation::flattenCover(const bool invert, const int first, const int end) {
  for (int y = first; y < end; ++y) {
    auto* dest = row(y);
    for (int i = 0; i < stride; ++i) {
      // Only level 3 is white in the original B/W cover draw.
      const uint8_t white = (dest[i] >> 1) & dest[i] & 0x55;
      dest[i] = (white * 3) ^ (invert ? 0xff : 0);
    }
  }
}

bool ViewerImagePresentation::overlayPng(const std::string& path, const RenderConfig& config) {
  if (width != renderer.getScreenWidth() || height != renderer.getScreenHeight()) return false;
  return PngToFramebufferConverter::decodeOverlay(path, renderer, config, this, [](void* ctx, int32_t y) {
    auto& self = *static_cast<ViewerImagePresentation*>(ctx);
    if (y < 0 || y >= self.height || !self.pixels[y / self.rowsPerChunk]) return static_cast<uint8_t*>(nullptr);
    return self.row(y);
  });
}

void ViewerImagePresentation::setPackedPixel(int column, int line, uint8_t level) {
  auto& byte = row(line)[column / 4];
  const int shift = 6 - 2 * (column % 4);
  byte = (byte & ~(3 << shift)) | (level << shift);
}

bool ViewerImagePresentation::captureHints(BmpViewerActivity& activity, uint8_t flags, bool monoOnly) {
  const auto* fonts = renderer.getFontMap().raw();
  if (!complete || !xp_font_screen_pin_resident(fonts)) return false;
  const bool captured = rasterHints(activity, flags, monoOnly);
  return xp_font_screen_end(fonts) && captured;
}

bool ViewerImagePresentation::rasterHints(BmpViewerActivity& activity, uint8_t flags, bool monoOnly) {
  auto scratch = makeUniqueNoThrow<uint8_t[]>(80 * 99);
  if (!scratch) return false;
  const auto clip = renderer.getClipRect();
  for (unsigned pass = 0; pass < (gray && !monoOnly ? 3u : 1u); ++pass) {
    PreparedScreenText labels(renderer);
    labels.beginPreparation();
    memset(scratch.get(), 255, 80 * 99);
    {
      GfxRenderer::PreparedPlane target(renderer, scratch.get(), 0, 80, static_cast<GfxRenderer::RenderMode>(pass),
                                        pass != 0);
      renderer.setClipRect(0, 0, renderer.getScreenWidth(), renderer.getScreenHeight());
      activity.drawImageHints(flags);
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
          activity.drawImageHints(flags);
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
  if (!self.hints[pass][0]) {
    if (self.invertPixels) {
      for (size_t i = 0; i < target.bufferLen; ++i) target.buffer[i] = ~target.buffer[i];
    }
    return true;
  }
  for (int y = 0; y < target.rows; ++y) {
    auto* dest = target.buffer + (y + 1) * target.stride - EDGE;
    const size_t offset = (target.originY + y) * EDGE;
    for (int x = 0; x < EDGE; ++x)
      dest[x] = (dest[x] & self.hints[pass][1][offset + x]) | (~dest[x] & self.hints[pass][0][offset + x]);
  }
  return true;
}

bool ViewerImagePresentation::showSleep(const bool invert) {
  constexpr auto direct = HalDisplay::GrayscaleMode::Direct;
  if (!complete || (gray && !renderer.grayscaleCapabilities(direct).supported())) return false;
  invertPixels = invert;
  ResidentImageFrame frame(renderer, paint, this);
  // Non-Quick sleep has no frame-file writer after this update.
  if (gray) frame.setPass(1);
  if (!frame.install(UINT8_MAX)) return false;
  if (gray) {
    if (!renderer.displayGrayscaleBase(direct)) return false;
    renderer.copyGrayscaleLsbBuffers();
    frame.setPass(2);
    renderer.copyGrayscaleMsbBuffers();
    renderer.displayGrayBuffer();
  } else {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
  LOG_INF("SLP", "Sleep bitmap bands=%u gray=%u", frame.bands(), gray);
  return true;
}

uint32_t ViewerImagePresentation::imageGeneration() const {
  const int placement[] = {x, y, width, height, renderer.getOrientation()};
  uint32_t crc = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t*>(placement), sizeof(placement));
  for (int y = 0; y < height; y += rowsPerChunk)
    crc = esp_rom_crc32_le(crc, row(y), stride * std::min(rowsPerChunk, height - y));
  return crc;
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
