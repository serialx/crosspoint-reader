#pragma once

#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <xp_simple_screen.h>

void recordReaderList(ListBandPresentation&, const XpUiScene&, const XpReaderListResources&);
bool prepareReaderList(ListBandPresentation&, const XpUiScene&, const XpUiPaint&, const XpReaderListResources&);
bool deliverReaderList(const XpUiScene&, const XpUiPaint&, const XpReaderListResources&);
#endif
