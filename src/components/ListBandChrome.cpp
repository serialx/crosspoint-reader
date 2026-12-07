#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Memory.h>

#include "CrossPointSettings.h"
#include "components/PreparedHeader.h"
#include "components/UITheme.h"

bool ListBandPresentation::currentStatus(HeaderSample& sample) {
  sample.clock[0] = 0;
  bool ok = powerManager.cachedGaugePercentage(sample.percentage);
  if (UITheme::getInstance().getMetrics().headerShowsClock && SETTINGS.clockShowInHeader && halClock.isAvailable())
    ok &= halClock.formatTime(sample.clock, sizeof(sample.clock), SETTINGS.clockFormat == 1, true);
  if (!ok) {
    LOG_INF("FBF", "List band refused: expired visible header");
    return false;
  }
  sample.charging = false;
  return true;
}

bool ListBandPresentation::readCharging() { return gpio.isUsbConnected(); }

bool ListBandPresentation::header(const XpUiCommand& command, const char* title, bool backButton) {
  if (!title && GUI.homeThemeKind() == 3) return true;
  HeaderSample sample{};
  if (!currentStatus(sample)) return false;
  struct PaintHeader {
    GfxRenderer& renderer;
    PreparedHeader header{};
  };
  auto prepared = makeUniqueNoThrow<PaintHeader>(renderer);
  if (!prepared) return false;
  const auto& r = command.rect;
  prepared->header.capture(renderer, Rect{r.x, r.y, r.w, r.h}, title, nullptr, backButton, &sample);
  return stampHeader(
      [](void* p, const XpGlyphTarget*, const XpUiCommand*, XpUiRect) {
        auto& c = *static_cast<PaintHeader*>(p);
        c.header.paint(c.renderer);
      },
      prepared.release(), [](void* p, bool charging) { static_cast<PaintHeader*>(p)->header.setCharging(charging); },
      command, {}, [](void* p) { delete static_cast<PaintHeader*>(p); });
}

#include <xp_app.h>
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
        return frame.header(c, leaf.text, false);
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
