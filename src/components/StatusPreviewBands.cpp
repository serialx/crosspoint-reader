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
  explicit StatusPreview(StatusPreviewSample* out = nullptr, XpUiPlan* plan = nullptr) : capture(out), plan(plan) {}
  ~StatusPreview() { xp_ui_status_preview_drop(status); }
  bool prepare(GfxRenderer& renderer, int hints) {
    captureStatusLayout(renderer, &facts, nullptr);
    facts.screen_height -= hints;
    return prepareStatus(renderer, 0, false);
  }
  bool restore(GfxRenderer& renderer, const StatusPreviewSample& sample) {
    facts = sample.facts;
    return prepareStatus(renderer, sample.layoutPercent, true);
  }
  bool prepareStatus(GfxRenderer& renderer, uint16_t layoutPercent, bool restore) {
    const char* title = "";
    if (facts.title_mode == CrossPointSettings::STATUS_BAR_TITLE::BOOK_TITLE)
      title = tr(STR_EXAMPLE_BOOK);
    else if (facts.title_mode == CrossPointSettings::STATUS_BAR_TITLE::CHAPTER_TITLE)
      title = tr(STR_EXAMPLE_CHAPTER);
    XpPageTarget target{};
    renderer.pageTarget(target);
    if (plan) {
      XpEpubStatus value{};
      value.title = {reinterpret_cast<const uint8_t*>(title), strlen(title)};
      value.book_progress = 75;
      value.page = 8;
      value.pages = 32;
      auto layout = facts;
      layout.bar_mode = 2;
      if (facts.bar_mode != 2) {
        XpUiCommand bar{};
        bar.rect = {static_cast<int16_t>(facts.margin_left),
                    static_cast<int16_t>(facts.screen_height - facts.margin_bottom - facts.bar_height),
                    static_cast<int16_t>((facts.screen_width - facts.margin_left - facts.margin_right) *
                                         (facts.bar_mode == 0 ? 75 : 25) / 100),
                    static_cast<int16_t>(facts.bar_height)};
        if (!xp_ui_plan_shape(plan, &bar, target.glyphs.clip, target.glyphs.orientation)) return false;
      }
      recorded = xp_ui_plan_status_with_workspace(plan, &layout, &value, &target, sizeof(*this) + (restore ? 0 : 8));
      if (!recorded) return false;
      if (restore) xp_ui_plan_status_commit(recorded, &facts, layoutPercent);
      return true;
    }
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
      if (facts.show_battery_percent)
        layoutPercent = recorded ? facts.battery_percent : powerManager.getBatteryPercentage();
    }
    facts.clock_valid = facts.clock_mode && halClock.isAvailable() &&
                        halClock.formatTime(reinterpret_cast<char*>(facts.clock), sizeof(facts.clock), facts.clock_12h);
    if (recorded)
      xp_ui_plan_status_commit(recorded, &facts, layoutPercent);
    else
      xp_ui_status_preview_commit(status, &facts, layoutPercent);
    if (capture) {
      capture->facts = facts;
      capture->layoutPercent = layoutPercent;
    }
  }
  void paint(const XpGlyphTarget& t) const override { xp_ui_status_preview_paint(status, &t); }

 private:
  StatusPreviewSample* capture;
  XpUiPlan* plan;
  XpPlanStatus* recorded = nullptr;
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
  const char* caption = tr(STR_PREVIEW);
  const int x = (renderer.getScreenWidth() - renderer.getTextWidth(UI_10_FONT_ID, caption)) / 2;
  const int y = renderer.getScreenHeight() - UITheme::getInstance().getStatusBarHeight() - hints - captionPadding;
  if (capture) {
    capture->captionX = x;
    capture->captionY = y;
  }
  if (!text(captionCommand(c, x, y), clip, caption)) return false;
  auto sample = makeUniqueNoThrow<StatusPreview>(capture, recordingList());
  if (!sample || !sample->prepare(renderer, hints)) return false;
  status(std::move(sample));
  return true;
}

bool freezeStatusPreview(GfxRenderer& renderer, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip,
                         const SleepListLeaf& leaf) {
  const auto& sample = *reinterpret_cast<const StatusPreviewSample*>(leaf.labels[0]);
  struct Preview {
    GfxRenderer& renderer;
    StatusPreview status;
  } preview{renderer, StatusPreview{nullptr, frame.recordingList()}};
  const auto caption = captionCommand(c, sample.captionX, sample.captionY);
  if (frame.recordingList())
    return frame.text(caption, clip, tr(STR_PREVIEW)) && preview.status.restore(renderer, sample);
  if (!preview.status.restore(renderer, sample)) return false;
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
