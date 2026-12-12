#include "SleepOverlayPixels.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <Epub/converters/PngToFramebufferConverter.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>

SleepOverlayPixels::SleepOverlayPixels(GfxRenderer& r, DetachedRows& source, bool invert)
    : renderer(r),
      background(source),
      invert(invert),
      width(r.getScreenWidth()),
      height(r.getScreenHeight()),
      stride((width + 3) / 4),
      maskStride((width + 7) / 8) {
  ready = (width == residentpanel::height() && height == residentpanel::width()) ||
          (width == residentpanel::width() && height == residentpanel::height());
}
uint8_t* SleepOverlayPixels::block(int y) {
  if (!ready || y < 0 || y >= height) return nullptr;
  auto& ptr = blocks[y / lines];
  if (!ptr) {
    ptr = makeUniqueNoThrow<uint8_t[]>((stride + maskStride) * lines);
    ready = ptr != nullptr;
  }
  return ptr.get();
}
void SleepOverlayPixels::pixel(int x, int y, uint8_t level) {
  if (x < 0 || x >= width) return;
  auto* data = block(y);
  if (!data) return;
  auto& pixel = data[(y % lines) * stride + x / 4];
  const int shift = 6 - 2 * (x % 4);
  pixel = (pixel & ~(3u << shift)) | (level << shift);
  data[lines * stride + (y % lines) * maskStride + x / 8] |= 0x80 >> (x % 8);
}

bool SleepOverlayPixels::readPng(const std::string& path, const RenderConfig& config) {
  return PngToFramebufferConverter::decodeOverlay(
      path, renderer, config, this,
      [](void* raw, int32_t y) -> uint8_t* {
        auto& art = *static_cast<SleepOverlayPixels*>(raw);
        auto* block = art.block(y);
        return block ? block + (y % lines) * art.stride : nullptr;
      },
      [](void* raw, int32_t y) -> uint8_t* {
        auto& art = *static_cast<SleepOverlayPixels*>(raw);
        auto* block = art.block(y);
        return block ? block + lines * art.stride + (y % lines) * art.maskStride : nullptr;
      });
}

bool SleepOverlayPixels::paint(void* context, const XpGlyphTarget& band, uint8_t plane) {
  auto& art = *static_cast<SleepOverlayPixels*>(context);
  const bool mask = art.relative && plane != 0;
  const auto* src = !mask && art.background ? art.background.band(band.originY, band.rows) : nullptr;
  if (!mask && art.background && !src) return false;
  if (!src)
    memset(band.buffer, mask ? 0 : 0xff, band.bufferLen);
  else if (art.invert) {
    for (size_t i = 0; i < band.bufferLen; ++i) band.buffer[i] = ~src[i];
  } else
    memcpy(band.buffer, src, band.bufferLen);
  const XpImageTarget target{
      band.buffer, band.bufferLen, band.stride, band.originY,     band.rows,
      band.width,  band.height,    plane,       band.orientation, static_cast<uint8_t>(plane != 0 && !mask)};
  for (int y = 0; y < art.height; y += lines) {
    const auto* block = art.blocks[y / lines].get();
    if (block)
      xp_sleep_overlay_rows(&target, y, art.width, std::min(lines, art.height - y), block, block + lines * art.stride);
  }
  return true;
}
bool SleepOverlayPixels::show(bool gray) {
  const auto mode =
      BoardConfig::usesSsd1677BandPath() ? HalDisplay::GrayscaleMode::Absolute : HalDisplay::GrayscaleMode::Direct;
  const bool supported = gray && renderer.grayscaleCapabilities(mode).supported();
  relative = gray && !supported && BoardConfig::usesUltraChipX4BandPath() && !display.isInverted();
  if (!ready || (gray && !supported && !relative) || (background && !background.prepare())) return false;
  ResidentImageFrame frame(renderer, paint, this);
  if (gray && !relative) frame.setPass(1);
  if (!frame.install()) {
    return false;
  }
  if (gray) {
    if (relative) {
      renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
      frame.setPass(1);
    } else if (!renderer.displayGrayscaleBase(mode)) {
      background.reset();
      return false;
    }
    renderer.copyGrayscaleLsbBuffers();
    frame.setPass(2);
    renderer.copyGrayscaleMsbBuffers();
    renderer.displayGrayBuffer();
  } else
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  LOG_INF("SLP", "Transparent sleep bands=%u", frame.bands());
  return true;
}
#endif
