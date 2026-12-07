#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <FreeInkUIIcon.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Memory.h>
#include <PreparedGfxTarget.h>
#include <xp_simple_screen.h>

#include "PreparedHeader.h"
#include "UITheme.h"
#include "fontIds.h"

namespace {
namespace fui = freeink::ui;

// The SDK header still places and draws the indicator. Its only text comes from the frozen flash alphabet.
class StatusTarget final : public PreparedGfxTarget {
 public:
  StatusTarget(const GfxRenderer& renderer)
      : PreparedGfxTarget(renderer, SMALL_FONT_ID, SMALL_FONT_ID, SMALL_FONT_ID, SMALL_FONT_ID),
        height(renderer.getLineHeight(SMALL_FONT_ID)) {}
  ~StatusTarget() { xp_ui_status_glyphs_drop(glyphs); }
  bool prepare(const GfxRenderer& renderer) {
    glyphs = xp_ui_status_glyphs(renderer.getFontMap().raw(), SMALL_FONT_ID);
    return glyphs != nullptr;
  }
  void bind(const XpGlyphTarget* pixels) { strip = pixels; }
  fui::Size measureText(fui::FontId, const char* value, fui::TextStyle) const override {
    return {xp_ui_status_ink(glyphs, value).width, height};
  }
  int16_t lineHeight(fui::FontId) const override { return height; }
  fui::Rect inkBounds(fui::FontId, const char* value, fui::TextStyle) const override {
    const auto ink = xp_ui_status_ink(glyphs, value);
    return {0, ink.top, ink.width, ink.height};
  }
  void text(fui::Rect rect, const char* value, fui::TextStyle style) override {
    if (rect.empty()) return;
    const auto width = xp_ui_status_ink(glyphs, value).width;
    int x = rect.x;
    if (style.align == fui::TextAlign::Right) x += rect.width - width;
    if (style.align == fui::TextAlign::Center) x += (rect.width - width) / 2;
    xp_ui_status_draw(glyphs, value, strip, x, rect.y + std::max(0, (rect.height - height) / 2));
  }

 private:
  XpStatusGlyphs* glyphs = nullptr;
  const XpGlyphTarget* strip = nullptr;
  int16_t height;
};

class HeaderStatus final : public ListBandPresentation::StatusLayer {
 public:
  explicit HeaderStatus(const GfxRenderer& renderer)
      : target(renderer), device(fui::GfxRendererTarget(renderer).deviceContext()) {}
  bool prepare(const GfxRenderer& renderer, PreparedHeader& header) {
    if (!header.separateStatus(renderer, rect, props.status) || !target.prepare(renderer)) return false;
    props.styles = fui::plainStyles();
    if (props.status.battery.label) props.status.battery.label = percentage;
    clockEnabled = UITheme::getInstance().getMetrics().headerShowsClock && SETTINGS.clockShowInHeader;
    twelve = SETTINGS.clockFormat == 1;
    return true;
  }
  void commit() override {
    const auto level = powerManager.getBatteryPercentage();
    props.status.battery.percent = std::min<uint16_t>(100, level);
    props.status.battery.charging = gpio.isUsbConnected();
    if (props.status.battery.label) snprintf(percentage, sizeof(percentage), "%u%%", static_cast<unsigned>(level));
    if (clockEnabled && halClock.isAvailable() && halClock.formatTime(clock, sizeof(clock), twelve))
      props.status.clockText = clock;
  }
  void paint(const XpGlyphTarget& pixels) const override {
    target.bind(&pixels);
    fui::InteractionBuffer<1> hits;
    fui::Frame<1> frame(target, device, {}, hits);
    fui::header(frame, rect, props);
    target.bind(nullptr);
  }

 private:
  mutable StatusTarget target;
  fui::DeviceContext device;
  fui::HeaderProps props{};
  fui::Rect rect{};
  char percentage[8] = "0%";
  char clock[10]{};
  bool clockEnabled = false, twelve = false;
};
}  // namespace

bool ListBandPresentation::screenHeader(const XpUiCommand& c, XpUiRect clip, const char* title, const char* trailing,
                                        bool back, const freeink::Icon* actionIcon) {
  if (!title && GUI.homeThemeKind() == 3) return true;
  struct Chrome {
    GfxRenderer& renderer;
    PreparedHeader header{};
    std::unique_ptr<char[]> labels;
  };
  auto chrome = makeUniqueNoThrow<Chrome>(renderer);
  auto sample = makeUniqueNoThrow<HeaderStatus>(renderer);
  if (!chrome || !sample) return false;
  // Some native owners discard their formatted labels before the panel refresh.
  const size_t titleBytes = title ? strlen(title) + 1 : 0;
  const size_t trailingBytes = trailing ? strlen(trailing) + 1 : 0;
  if (titleBytes + trailingBytes) {
    chrome->labels = makeUniqueNoThrow<char[]>(titleBytes + trailingBytes);
    if (!chrome->labels) return false;
    if (title) title = static_cast<char*>(memcpy(chrome->labels.get(), title, titleBytes));
    if (trailing) trailing = static_cast<char*>(memcpy(chrome->labels.get() + titleBytes, trailing, trailingBytes));
  }
  const HeaderSample initial{};
  chrome->header.capture(renderer, Rect{c.rect.x, c.rect.y, c.rect.w, c.rect.h}, title, trailing, back, &initial);
  if (actionIcon) chrome->header.setTrailingIcon(fui::bitmapFromIcon(*actionIcon));
  if (!sample->prepare(renderer, chrome->header)) return false;
  status(std::move(sample));
  return stamp(
      Ink::Both,
      [](void* p, const XpGlyphTarget*, const XpUiCommand*, XpUiRect) {
        const auto& chrome = *static_cast<Chrome*>(p);
        chrome.header.paint(chrome.renderer);
      },
      chrome.release(), c, clip, true, [](void* p) { delete static_cast<Chrome*>(p); });
}
#endif
