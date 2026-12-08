#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <I18n.h>
#include <Memory.h>
#include <xp_status_preview.h>

#include "StatusLayout.h"
#include "StatusPreviewSample.h"

namespace {
class StatusPreview final : public ListBandPresentation::StatusLayer {
 public:
  explicit StatusPreview(StatusPreviewSample* out = nullptr) : capture(out) {}
  ~StatusPreview() { xp_ui_status_preview_drop(status); }
  bool prepare(GfxRenderer& renderer, int hints) {
    captureStatusLayout(renderer, &facts, nullptr);
    facts.screen_height -= hints;
    return prepareStatus(renderer, 0);
  }
  bool restore(GfxRenderer& renderer, const StatusPreviewSample& sample) {
    facts = sample.facts;
    return prepareStatus(renderer, sample.layoutPercent);
  }
  bool prepareStatus(GfxRenderer& renderer, uint16_t layoutPercent) {
    const char* title = "";
    if (facts.title_mode == CrossPointSettings::STATUS_BAR_TITLE::BOOK_TITLE)
      title = tr(STR_EXAMPLE_BOOK);
    else if (facts.title_mode == CrossPointSettings::STATUS_BAR_TITLE::CHAPTER_TITLE)
      title = tr(STR_EXAMPLE_CHAPTER);
    XpPageTarget target{};
    renderer.pageTarget(target);
    status = xp_ui_status_preview(&facts, {reinterpret_cast<const uint8_t*>(title), strlen(title)}, &target);
    if (!status) return false;
    xp_ui_status_preview_commit(status, &facts, layoutPercent);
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
    if (capture) {
      capture->facts = facts;
      capture->layoutPercent = layoutPercent;
    }
  }
  void paint(const XpGlyphTarget& t) const override { xp_ui_status_preview_paint(status, &t); }

 private:
  StatusPreviewSample* capture;
  XpStatusPreview* status = nullptr;
  XpEpubStatusFacts facts{};
};
XpUiCommand captionCommand(const XpUiCommand& c, int x, int y) {
  auto label = c;
  label.font = UI_10_FONT_ID;
  label.max_lines = 0;
  label.paint = 0;
  label.style = 0;
  label.rect.x = x;
  label.rect.y = y;
  return label;
}
}  // namespace

bool ListBandPresentation::statusPreview(const XpUiCommand& c, XpUiRect clip, int captionPadding,
                                         StatusPreviewSample* capture) {
  const int hints = UITheme::getInstance().getMetrics().buttonHintsHeight;
  auto sample = makeUniqueNoThrow<StatusPreview>(capture);
  if (!sample || !sample->prepare(renderer, hints)) return false;
  status(std::move(sample));
  const char* caption = tr(STR_PREVIEW);
  const int x = (renderer.getScreenWidth() - renderer.getTextWidth(UI_10_FONT_ID, caption)) / 2;
  const int y = renderer.getScreenHeight() - UITheme::getInstance().getStatusBarHeight() - hints - captionPadding;
  if (capture) {
    capture->captionX = x;
    capture->captionY = y;
  }
  return text(captionCommand(c, x, y), clip, caption);
}

bool freezeStatusPreview(GfxRenderer& renderer, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip,
                         const SleepListLeaf& leaf) {
  const auto& sample = *reinterpret_cast<const StatusPreviewSample*>(leaf.labels[0]);
  struct Preview {
    GfxRenderer& renderer;
    StatusPreview status;
  } preview{renderer, StatusPreview{}};
  if (!preview.status.restore(renderer, sample)) return false;
  const auto caption = captionCommand(c, sample.captionX, sample.captionY);
  return frame.stamp(
      ListBandPresentation::Ink::Both,
      [](void* raw, const XpGlyphTarget* target, const XpUiCommand* cmd, XpUiRect clip) {
        auto& preview = *static_cast<Preview*>(raw);
        preview.renderer.drawUiText(*cmd, clip, tr(STR_PREVIEW));
        preview.status.paint(*target);
      },
      &preview, caption, clip, true);
}
#endif
