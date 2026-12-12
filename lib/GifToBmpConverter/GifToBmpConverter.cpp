#include "GifToBmpConverter.h"

#include <GifCommon.h>
#include <HalDisplay.h>
#include <Logging.h>
#include <Print.h>

#include "../GfxRenderer/BitmapHelpers.h"

namespace {
struct ThumbnailInput : GifCommon::Source {
  bool outOfMemory = false;
  static void report(void* raw, uint32_t event, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    auto& self = *static_cast<ThumbnailInput*>(static_cast<GifCommon::Source*>(raw));
    switch (event) {
      case XP_GIF_DIAG_BmpRows:
      case XP_GIF_DIAG_Scaling:
      case XP_GIF_DIAG_Atkinson1:
      case XP_GIF_DIAG_Atkinson2:
      case XP_GIF_DIAG_DecoderAlloc:
      case XP_GIF_DIAG_PipelineAlloc:
        self.outOfMemory = true;
        break;
    }
    GifCommon::Source::diagnostic(raw, event, a, b, c, d);
  }
};
struct Output {
  Print& stream;
  bool header = true;
};
bool writeBmp(void* context, const uint8_t* bytes, size_t len) {
  auto& self = *static_cast<Output*>(context);
  const size_t written = self.stream.write(bytes, len);
  if (!self.header && written != len)
    LOG_ERR("GIF", "Short BMP row write (%u of %u bytes)", static_cast<unsigned>(written), static_cast<unsigned>(len));
  self.header = false;
  return written == len;
}
}  // namespace

bool GifToBmpConverter::gifFileToBmpStreamInternal(HalFile& file, Print& output, int width, int height, bool oneBit,
                                                   bool crop, bool originalThresholds, bool* outOfMemory) {
  LOG_DBG("GIF", "Converting GIF to %s BMP (target: %dx%d)", oneBit ? "1-bit" : "2-bit", width, height);
  ThumbnailInput source{{file}};
  source.bmp = true;
  auto input = source.input();
  if (outOfMemory) input.diagnostic = ThumbnailInput::report;
  const XpGifBmpConfig config{width,
                              height,
                              oneBit,
                              crop,
                              originalThresholds,
                              {g_panelGrayLevels[0], g_panelGrayLevels[1], g_panelGrayLevels[2], g_panelGrayLevels[3]}};
  Output stream{output};
  const XpGifOutput sink{&stream, writeBmp};
  if (xp_gif_bmp(&input, &config, &sink)) return true;
  if (outOfMemory) *outOfMemory = source.outOfMemory;
  return false;
}

bool GifToBmpConverter::gifFileToBmpStream(HalFile& file, Print& output, bool crop, bool originalThresholds) {
  return gifFileToBmpStreamInternal(file, output, display.getDisplayHeight(), display.getDisplayWidth(), false, crop,
                                    originalThresholds);
}

bool GifToBmpConverter::gifFileTo1BitBmpStreamWithSize(HalFile& file, Print& output, int width, int height,
                                                       bool* outOfMemory) {
  return gifFileToBmpStreamInternal(file, output, width, height, true, false, false, outOfMemory);
}
