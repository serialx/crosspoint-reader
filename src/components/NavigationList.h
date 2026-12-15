#pragma once

#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include "OptionPopup.h"

// Across an activity replacement, keep only the navigation inputs and the last sampled header.
class NavigationList : public OwnedPresentation {
 protected:
  GfxRenderer& renderer;
  ListBandPresentation::Receipt receipt;
  NavigationList(GfxRenderer& renderer, const ListBandPresentation::Receipt& receipt);
  bool freeze(const XpUiScene&, const XpUiPaint&, ListBandPresentation::Freeze, DetachedRows&);
  virtual bool rebuild(DetachedRows&) = 0;

 public:
  static void handoff(GfxRenderer&, NavigationList*);

 private:
  const GfxRenderer::Orientation orientation;
  std::unique_ptr<SavedOptionDialog> options[2];
  bool ownOptions();
  bool rows(Use, void*, DetachedRows*, bool) final;
};
#endif
