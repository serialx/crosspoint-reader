#pragma once

#include "ImageToFramebufferDecoder.h"

class PngToFramebufferConverter final : public ImageToFramebufferDecoder {
 public:
  static bool getDimensionsStatic(const std::string& imagePath, ImageDimensions& out);

  bool decodeToFramebuffer(const std::string& imagePath, GfxRenderer& renderer, const RenderConfig& config) override;

#if FREEINK_DEVICE_X3 && CONFIG_IDF_TARGET_ESP32C3
  static bool decodeOverlay(const std::string& path, GfxRenderer& renderer, const RenderConfig& config, void* owner,
                            uint8_t* (*row)(void*, int32_t), uint8_t* (*coverage)(void*, int32_t) = nullptr);
#endif

  bool getDimensions(const std::string& imagePath, ImageDimensions& dims) const override {
    return getDimensionsStatic(imagePath, dims);
  }

  const char* getFormatName() const override { return "PNG"; }
};