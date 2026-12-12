#pragma once

#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
void recordSettingsRoot(ListBandPresentation& frame, const XpUiScene& scene, void* operands);
bool freezeNetworkModeRow(void*, ListBandPresentation&, const XpUiCommand&, XpUiRect);
void* recordNetworkModes(ListBandPresentation& frame, const XpUiScene& scene, void* operands);
#endif
