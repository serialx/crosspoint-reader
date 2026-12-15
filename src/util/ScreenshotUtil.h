#pragma once
#include <GfxRenderer.h>

#include <cstddef>

#include "ScreenshotInfo.h"

class HalFile;

class ScreenshotUtil {
 public:
  static void takeScreenshot(GfxRenderer& renderer);
  static bool saveFramebufferAsBmp(const char* filename, const uint8_t* framebuffer, int width, int height,
                                   GfxRenderer::Orientation orientation);

  static bool openScreenshot(const char* filename, HalFile& file);

 private:
  static void showBufferedFeedback(GfxRenderer& renderer);
  static void buildFilename(const ScreenshotInfo& info, char* buf, size_t bufSize);
};
