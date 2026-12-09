#pragma once

#include <BoardConfig.h>

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3 && !XP_STRIP_RENDER && !defined(XP_APP_TEST)
void beginReaderSleepPage();
void endReaderSleepPage();
#else
inline void beginReaderSleepPage() {}
inline void endReaderSleepPage() {}
#endif
