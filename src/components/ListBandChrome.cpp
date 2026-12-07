#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <Memory.h>
#include <xp_app.h>

#include "CrossPointSettings.h"
#include "components/UITheme.h"
extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

bool ListBandPresentation::footer(const XpUiCommand& command, XpUiRect clip, MappedInputManager::Labels labels) {
  struct Footer {
    GfxRenderer& renderer;
    const BaseTheme& theme;
    MappedInputManager::Labels labels;
  };
  auto footer = makeUniqueNoThrow<Footer>(renderer, GUI, labels);
  if (!footer) return false;
  return stamp(
      Ink::Both,
      [](void* p, const XpGlyphTarget*, const XpUiCommand*, XpUiRect) {
        auto& f = *static_cast<Footer*>(p);
        f.theme.drawButtonHints(f.renderer, f.labels.btn1, f.labels.btn2, f.labels.btn3, f.labels.btn4);
      },
      footer.release(), command, clip, true, [](void* p) { delete static_cast<Footer*>(p); });
}

extern "C" void* xp_native_home_band_prepare(const XpUiScene* scene, const XpUiPaint* resources) {
  auto frame = makeUniqueNoThrow<ListBandPresentation>(renderer, *scene);
  if (!frame) return nullptr;
  auto freeze = [](void* ctx, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip) {
    XpAppHomeBandLeaf leaf{};
    switch (xp_app_home_band_resource(ctx, &c, &leaf)) {
      case XP_APP_HOME_BAND_TEXT:
        return frame.text(c, clip, leaf.text);
      case XP_APP_HOME_BAND_HEADER:
        return frame.screenHeader(c, clip, leaf.text, nullptr, false);
      case XP_APP_HOME_BAND_RESIDENT:
        frame.borrow(leaf.paint, leaf.owner);
        return true;
      case XP_APP_HOME_BAND_FOOTER:
        return frame.footer(
            c, clip, mappedInputManager.mapLabels(leaf.labels[0], leaf.labels[1], leaf.labels[2], leaf.labels[3]));
      default:
        return false;
    }
  };
  if (!frame->prepare(*resources, freeze) || !frame->install()) return nullptr;
  return frame.release();
}
extern "C" void xp_native_home_band_release(void* ptr) {
  auto* frame = static_cast<ListBandPresentation*>(ptr);
  LOG_INF("FBF", "Home bands=%u", frame->bands());
  delete frame;
}
#endif
