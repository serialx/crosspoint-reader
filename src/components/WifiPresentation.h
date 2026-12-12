#pragma once

#include <xp_network_owner.h>

#include "SleepListSource.h"

struct WifiPresentation {
  ListBandPresentation::Receipt receipt;
  XpWifiPresentedText text;
  static bool replay(void*, PresentationSource::Use, void*, DetachedRows*, bool);
};
