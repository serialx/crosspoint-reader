#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <FreeInkUIIcon.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Memory.h>

#include "PreparedHeader.h"
#include "UITheme.h"

namespace fui = freeink::ui;

const HeaderSample& ListBandPresentation::headerSample() {
#ifndef XP_HOME_BAND_TEST
  if (const auto* saved = savedHeader()) return *saved;
#endif
  // Font admission and plan fallback can repeat the capture within one update.
  if (!sampledHeader) {
    auto& sample = sampledHeader.emplace();
    sample.percentage = powerManager.getBatteryPercentage();
    sample.charging = gpio.isUsbConnected();
    if (UITheme::getInstance().getMetrics().headerShowsClock && SETTINGS.clockShowInHeader && halClock.isAvailable()) {
      halClock.formatTime(sample.clock, sizeof(sample.clock), SETTINGS.clockFormat == 1);
    }
  }
  return *sampledHeader;
}

bool ListBandPresentation::screenHeader(const XpUiCommand& c, XpUiRect clip, const char* title, const char* trailing,
                                        bool back, const freeink::Icon* actionIcon, const HeaderSample* frozen) {
  if (!title && GUI.homeThemeKind() == 3) return true;
  struct Chrome {
    GfxRenderer& renderer;
    PreparedHeader header{};
    std::unique_ptr<char[]> labels;
  };
  auto chrome = makeUniqueNoThrow<Chrome>(renderer);
  if (!chrome) return false;
  // Some native owners discard their formatted labels before the panel refresh.
  const size_t titleBytes = title ? strlen(title) + 1 : 0;
  const size_t trailingBytes = trailing ? strlen(trailing) + 1 : 0;
  if (titleBytes + trailingBytes
#ifndef XP_HOME_BAND_TEST
      && !recordingList()
#endif
  ) {
    chrome->labels = makeUniqueNoThrow<char[]>(titleBytes + trailingBytes);
    if (!chrome->labels) return false;
    if (title) title = static_cast<char*>(memcpy(chrome->labels.get(), title, titleBytes));
    if (trailing) trailing = static_cast<char*>(memcpy(chrome->labels.get() + titleBytes, trailing, trailingBytes));
  }
  chrome->header.capture(renderer, Rect{c.rect.x, c.rect.y, c.rect.w, c.rect.h}, title, trailing, back,
                         frozen ? frozen : &headerSample());
  if (actionIcon) chrome->header.setTrailingIcon(fui::bitmapFromIcon(*actionIcon));
  auto* owned = chrome.release();
  auto paint = [](void* p, const XpGlyphTarget*, const XpUiCommand*, XpUiRect) {
    const auto& chrome = *static_cast<Chrome*>(p);
    chrome.header.paint(chrome.renderer);
  };
  auto release = [](void* p) { delete static_cast<Chrome*>(p); };
  return captureHeader(paint, owned, c, clip, release);
}

bool ListBandPresentation::captureHeader(Paint paint, void* owner, const XpUiCommand& c, XpUiRect clip,
                                         Release release) {
  return stamp(Ink::Both, paint, owner, c, clip, true, release);
}
#endif
