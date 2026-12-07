#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <I18n.h>
#include <Memory.h>
#include <xp_status_preview.h>

#include "StatusLayout.h"

namespace {
class StatusPreview final : public ListBandPresentation::StatusLayer {
 public:
  ~StatusPreview() { xp_ui_status_preview_drop(status); }
  bool prepare(GfxRenderer& renderer, int hints) {
    captureStatusLayout(renderer, &facts, nullptr);
    facts.screen_height -= hints;
    const char* title = "";
    if (facts.title_mode == CrossPointSettings::STATUS_BAR_TITLE::BOOK_TITLE)
      title = tr(STR_EXAMPLE_BOOK);
    else if (facts.title_mode == CrossPointSettings::STATUS_BAR_TITLE::CHAPTER_TITLE)
      title = tr(STR_EXAMPLE_CHAPTER);
    XpPageTarget target{};
    renderer.pageTarget(target);
    status = xp_ui_status_preview(&facts, {reinterpret_cast<const uint8_t*>(title), strlen(title)}, &target);
    if (!status) return false;
    xp_ui_status_preview_commit(status, &facts, 0);
    return true;
  }
  void commit(HeaderSample*) override {
    uint16_t layoutPercent = 0;
    if (facts.show_battery) {
      facts.battery_percent = powerManager.getBatteryPercentage();
      facts.charging = gpio.isUsbConnected();
      if (facts.show_battery_percent) layoutPercent = powerManager.getBatteryPercentage();
    }
    facts.clock_valid = facts.clock_mode && halClock.isAvailable() &&
                        halClock.formatTime(reinterpret_cast<char*>(facts.clock), sizeof(facts.clock), facts.clock_12h);
    xp_ui_status_preview_commit(status, &facts, layoutPercent);
  }
  void paint(const XpGlyphTarget& t) const override { xp_ui_status_preview_paint(status, &t); }

 private:
  XpStatusPreview* status = nullptr;
  XpEpubStatusFacts facts{};
};
}  // namespace

bool ListBandPresentation::statusPreview(const XpUiCommand& c, XpUiRect clip, int captionPadding) {
  const int hints = UITheme::getInstance().getMetrics().buttonHintsHeight;
  auto sample = makeUniqueNoThrow<StatusPreview>();
  if (!sample || !sample->prepare(renderer, hints)) return false;
  status(std::move(sample));
  const char* caption = tr(STR_PREVIEW);
  auto label = c;
  label.font = UI_10_FONT_ID;
  label.max_lines = 0;
  label.paint = 0;
  label.style = 0;
  label.rect.x = (renderer.getScreenWidth() - renderer.getTextWidth(label.font, caption)) / 2;
  label.rect.y = renderer.getScreenHeight() - UITheme::getInstance().getStatusBarHeight() - hints - captionPadding;
  return text(label, clip, caption);
}
#endif
