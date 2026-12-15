#pragma once

#include <xp_status_preview.h>

#include "SleepListSource.h"

struct StatusPreviewSample {
  XpEpubStatusFacts facts{};
  uint16_t layoutPercent{};
  int16_t captionX{}, captionY{};
};

bool freezeStatusPreview(GfxRenderer&, ListBandPresentation&, const XpUiCommand&, XpUiRect, const SleepListLeaf&);
