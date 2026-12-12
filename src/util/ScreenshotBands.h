#pragma once

#include <GfxRenderer.h>

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <PresentationSource.h>

enum class BandScreenshot { Refused, Failed, NeedsFeedback, Complete };
BandScreenshot takeBandScreenshot(GfxRenderer& renderer, const PresentationSource& source, const char* filename);
#endif
