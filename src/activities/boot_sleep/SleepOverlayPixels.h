#pragma once

#include <GfxRenderer.h>

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <Bitmap.h>
#include <Epub/converters/ImageToFramebufferDecoder.h>
#include <PresentationSource.h>

#include "components/ResidentImageFrame.h"

// Opaque art samples and their coverage. The background is rebuilt separately for each refresh.
class SleepOverlayPixels {
 public:
  SleepOverlayPixels(GfxRenderer& renderer, DetachedRows& background, bool invert);
  void pixel(int x, int y, uint8_t level);
  bool readPng(const std::string& path, const RenderConfig& config);
  bool show(bool gray);

 private:
  static constexpr int lines = 16;
  GfxRenderer& renderer;
  DetachedRows& background;
  const bool invert;
  int width, height, stride, maskStride;
  bool ready = true;
  bool relative = false;
  std::unique_ptr<uint8_t[]> blocks[(792 + lines - 1) / lines];
  uint8_t* block(int y);
  static bool paint(void* ctx, const XpGlyphTarget& band, uint8_t plane);
};
#endif
