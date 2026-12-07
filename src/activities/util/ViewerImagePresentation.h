#pragma once

#include <Epub/converters/ImageToFramebufferDecoder.h>
#include <GfxRenderer.h>
#include <Memory.h>

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include "components/ResidentImageFrame.h"

class BmpViewerActivity;

// Packed source pixels and the two masks for each visible button-hint plane.
class ViewerImagePresentation {
 public:
  ViewerImagePresentation(GfxRenderer& renderer, int x, int y, int width, int height, bool gray);
  bool allocate();
  bool readBitmap(Bitmap& bitmap);
  bool captureHints(BmpViewerActivity& activity);
  bool show();
  ResidentPixelOutput output;
  bool complete = false;

 private:
  static constexpr int CHUNK = 8192, CHUNKS = 14, EDGE = 8;
  GfxRenderer& renderer;
  int x, y, width, height, stride, rowsPerChunk;
  bool gray;
  int written = 0, headerBytes = 0;
  std::unique_ptr<uint8_t[]> pixels[CHUNKS];
  std::unique_ptr<uint8_t[]> hints[3][2];
  bool rasterHints(BmpViewerActivity& activity);
  uint8_t* row(int y) const;
  static bool writeStream(void*, uint32_t, const uint8_t*, size_t);
  static bool paint(void*, const XpGlyphTarget&, uint8_t);
};
#endif
