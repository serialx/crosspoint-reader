#pragma once

#include <stdint.h>

#include <string>

#include "ImageToFramebufferDecoder.h"

class JpegToFramebufferConverter final : public ImageToFramebufferDecoder {
 public:
#if FREEINK_DEVICE_X3 && CONFIG_IDF_TARGET_ESP32C3
  static bool viewerDimensions(const std::string& path, ImageDimensions& out, bool& shortage);
#endif
  static bool getDimensionsStatic(const std::string& imagePath, ImageDimensions& out);

  bool decodeToFramebuffer(const std::string& imagePath, GfxRenderer& renderer, const RenderConfig& config) override;
  // Reports successful cache writes separately from framebuffer rendering.
  bool decodeToFramebuffer(const std::string& imagePath, GfxRenderer& renderer, const RenderConfig& config,
                           bool& cacheWritten);

  bool getDimensions(const std::string& imagePath, ImageDimensions& dims) const override {
    return getDimensionsStatic(imagePath, dims);
  }

  const char* getFormatName() const override { return "JPEG"; }
};
