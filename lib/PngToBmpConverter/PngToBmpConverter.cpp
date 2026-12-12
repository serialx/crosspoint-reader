#include "PngToBmpConverter.h"

#include <BuildScratch.h>
#include <HalDisplay.h>
#include <Logging.h>
#include <Memory.h>
#include <PngDiagnostics.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <xp_ffi.h>

#include "../GfxRenderer/BitmapHelpers.h"

namespace {
struct Context {
  HalFile& input;
  Print& output;
  int width, height;
  bool* outOfMemory;
};
size_t read(void* context, uint32_t offset, uint8_t* bytes, size_t length) {
  auto& file = static_cast<Context*>(context)->input;
  if (file.position() != offset && !file.seek(offset)) return 0;
  const int count = file.read(bytes, length);
  return count > 0 ? static_cast<size_t>(count) : 0;
}
bool write(void* context, uint32_t, const uint8_t* bytes, size_t length) {
  return static_cast<Context*>(context)->output.write(bytes, length) == length;
}
void progress(void*) { vTaskDelay(1); }
void diagnostic(void* raw, uint32_t event, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  const auto& self = *static_cast<Context*>(raw);
  switch (event) {
    case XP_PNG_DIAG_Scanline:
    case XP_PNG_DIAG_Inflate:
    case XP_PNG_DIAG_RowScratch:
    case XP_PNG_DIAG_Atkinson1:
    case XP_PNG_DIAG_Atkinson2:
    case XP_PNG_DIAG_Accumulators:
      if (self.outOfMemory) *self.outOfMemory = true;
      break;
  }
  logPngDiagnostic(event, a, b, c, d, self.width, self.height);
}
}  // namespace

bool PngToBmpConverter::pngFileToBmpStreamInternal(HalFile& pngFile, Print& bmpOut, int targetWidth, int targetHeight,
                                                   bool oneBit, bool crop, bool originalThresholds, bool* outOfMemory) {
  LOG_DBG("PNG", "Converting PNG to %s BMP (target: %dx%d)", oneBit ? "1-bit" : "2-bit", targetWidth, targetHeight);
  if (pngFile.size() > UINT32_MAX) return false;
  Context context{pngFile, bmpOut, targetWidth, targetHeight, outOfMemory};
  const XpPngServices services{&context,  read, nullptr, write, progress, static_cast<uint32_t>(pngFile.size()),
                               diagnostic};
  const XpPngBmpConfig config{targetWidth,
                              targetHeight,
                              oneBit,
                              crop,
                              originalThresholds,
                              {g_panelGrayLevels[0], g_panelGrayLevels[1], g_panelGrayLevels[2], g_panelGrayLevels[3]}};
  const size_t scratchBytes = xp_png_scratch_size();
  const bool ownScratch = buildscratch::preferOwned();
  auto owned = ownScratch ? makeUniqueNoThrow<uint8_t[]>(scratchBytes) : nullptr;
  auto* loan = ownScratch ? nullptr : buildscratch::claim(scratchBytes);
  const ScopedCleanup cleanup{[loan]() { buildscratch::release(loan); }};
  auto* scratch = owned ? owned.get() : loan;
  if (!xp_png_bmp(&services, &config, scratch, scratch ? scratchBytes : 0)) {
    return false;
  }
  return true;
}

bool PngToBmpConverter::pngFileToBmpStream(HalFile& pngFile, Print& bmpOut, bool crop, bool originalThresholds) {
  return pngFileToBmpStreamInternal(pngFile, bmpOut, display.getDisplayHeight(), display.getDisplayWidth(), false, crop,
                                    originalThresholds);
}

#ifndef ARDUINO
bool PngToBmpConverter::pngFileToBmpStreamWithSize(HalFile& pngFile, Print& bmpOut, int targetMaxWidth,
                                                   int targetMaxHeight) {
  return pngFileToBmpStreamInternal(pngFile, bmpOut, targetMaxWidth, targetMaxHeight, false);
}
#endif

bool PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(HalFile& pngFile, Print& bmpOut, int targetMaxWidth,
                                                       int targetMaxHeight, bool* outOfMemory) {
  return pngFileToBmpStreamInternal(pngFile, bmpOut, targetMaxWidth, targetMaxHeight, true, true, false, outOfMemory);
}
