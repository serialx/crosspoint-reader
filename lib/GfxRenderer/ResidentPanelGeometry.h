#pragma once

#if FREEINK_DEVICE_X4
#include <BoardConfig.h>
#endif

namespace residentpanel {
constexpr int bandRows = 80;
constexpr int lastBandStart(int rows) { return (rows - 1) / bandRows * bandRows; }
#if FREEINK_DEVICE_X4 && CONFIG_IDF_TARGET_ESP32C3
inline int width() { return BoardConfig::ACTIVE.displayWidth; }
inline int height() { return BoardConfig::ACTIVE.displayHeight; }
inline bool forward() {
  return BoardConfig::usesX4BandPath() &&
         BoardConfig::ACTIVE.displayController != BoardConfig::DisplayController::UC8179;
}
inline int first() { return forward() ? 0 : lastBandStart(height()); }
inline int firstRows() { return forward() ? bandRows : height() - first(); }
constexpr int maxStride = 100;
#else
constexpr int width() { return 792; }
constexpr int height() { return 528; }
constexpr bool forward() { return false; }
constexpr int first() { return lastBandStart(height()); }
constexpr int firstRows() { return height() - first(); }
constexpr int maxStride = 99;
#endif
inline int stride() { return width() / 8; }
inline int bandBytes() { return bandRows * stride(); }
}  // namespace residentpanel
