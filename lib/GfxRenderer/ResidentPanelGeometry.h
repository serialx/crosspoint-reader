#pragma once

#if XP_BAND_PATH_SSD1677 && FREEINK_DEVICE_X4
#include <BoardConfig.h>
#endif

namespace residentpanel {
constexpr int bandRows = 80;
#if XP_BAND_PATH_SSD1677 && FREEINK_DEVICE_X4
inline int width() { return BoardConfig::ACTIVE.displayWidth; }
inline int height() { return BoardConfig::ACTIVE.displayHeight; }
inline bool forward() { return BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4; }
constexpr int maxStride = 100;
#else
constexpr int width() { return 792; }
constexpr int height() { return 528; }
constexpr bool forward() { return false; }
constexpr int maxStride = 99;
#endif
inline int stride() { return width() / 8; }
inline int bandBytes() { return bandRows * stride(); }
inline int first() { return forward() ? 0 : (height() - 1) / bandRows * bandRows; }
inline int firstRows() { return forward() ? bandRows : height() - first(); }
}  // namespace residentpanel
