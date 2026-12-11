#include "ListBandPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <FreeInkUIIcon.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <Memory.h>
#include <PreparedGfxTarget.h>
#ifndef XP_HOME_BAND_TEST
#include "RecordingUiTarget.h"
#endif
#include <xp_hal.h>
#include <xp_simple_screen.h>

#include <bitset>

#include "PreparedHeader.h"
#include "UIScale.h"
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
  int16_t width(const char* text) const { return xp_ui_status_ink(glyphs, text).width; }
  void bind(const XpGlyphTarget* pixels) { strip = pixels; }
#ifndef XP_HOME_BAND_TEST
  XpHeaderSlots* slots = nullptr;
  void fill(fui::Rect r, fui::Paint p, uint8_t radius, uint8_t corners) override {
    if (!slots) return PreparedGfxTarget::fill(r, p, radius, corners);
    if (r.empty() || p.kind == fui::PaintKind::None || p.color == fui::Color::Transparent) return;
    shape(r, p, XP_UI_FILL, 0, radius, corners);
  }
  void stroke(fui::Rect r, fui::Paint p, uint8_t width, uint8_t radius, uint8_t corners) override {
    if (!slots) return PreparedGfxTarget::stroke(r, p, width, radius, corners);
    if (!r.empty() && width && p.kind != fui::PaintKind::None) shape(r, p, XP_UI_STROKE, width, radius, corners);
  }
  void shape(fui::Rect r, fui::Paint p, uint8_t kind, uint8_t width, uint8_t radius, uint8_t corners) {
    XpUiCommand c{};
    c.kind = kind;
    c.paint = p.color == fui::Color::White;
    c.rect = {r.x, r.y, r.width, r.height};
    c.width = width;
    c.radius = radius;
    c.corners = corners;
    xp_ui_header_shape(slots, &c);
  }
  void bitmap(fui::Rect r, fui::BitmapRef b, fui::BitmapMode mode, fui::Paint p, fui::Rotation rotation) override {
    if (!slots) return PreparedGfxTarget::bitmap(r, b, mode, p, rotation);
    const XpPlanImage image{
        b.data,
        {r.x, r.y, r.width, r.height},
        b.width,
        b.height,
        static_cast<uint8_t>(mode),
        static_cast<uint8_t>(rotation),
        static_cast<uint8_t>((b.format == fui::BitmapFormat::Mask1) | ((p.color == fui::Color::White) << 1))};
    xp_ui_header_image(slots, &image);
  }
#endif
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
    const int y = rect.y + std::max(0, (rect.height - height) / 2);
#ifndef XP_HOME_BAND_TEST
    if (slots) return xp_ui_header_label(slots, glyphs, x, y, value);
#endif
    xp_ui_status_draw(glyphs, value, strip, x, y);
  }

 private:
  XpStatusGlyphs* glyphs = nullptr;
  const XpGlyphTarget* strip = nullptr;
  int16_t height;
};

class HeaderStatus final : public ListBandPresentation::StatusLayer {
 public:
  HeaderStatus(const GfxRenderer& renderer, ListBandPresentation& frame, unsigned index)
      : target(renderer), device(fui::GfxRendererTarget(renderer).deviceContext()), frame(frame), index(index) {}
  bool prepare(const GfxRenderer& renderer, fui::HeaderProps& chrome, fui::Rect band) {
    if (!target.prepare(renderer)) return false;
    rect = band;
    props.status = chrome.status;
    chrome.status.showBattery = false;
    chrome.status.clockText = nullptr;
    const bool sameLine = (rect.height - renderer.getLineHeight(uiScaleSpec().titleFontId)) / 2 + chrome.titleOffsetY <
                          props.status.stripHeight;
    shared = (chrome.title || chrome.subtitle) && sameLine;
    if (shared) content = &chrome;
    centeredClockReserve =
        props.status.clockCentered && !chrome.centered && chrome.titleText.align != fui::TextAlign::Center;
    side = chrome.sidePadding < 0 ? 6 : chrome.sidePadding;
    baseLeft = chrome.leftReserve;
    baseRight = chrome.rightReserve;
    props.styles = fui::plainStyles();
    if (props.status.battery.label) props.status.battery.label = percentage;
    clockEnabled = UITheme::getInstance().getMetrics().headerShowsClock && SETTINGS.clockShowInHeader;
    twelve = SETTINGS.clockFormat == 1;
    return true;
  }
  // The SDK applies the live reserves before it lays out the actions, title and trailing label.
  std::pair<int, int> reserves(int labelWidth, int clockWidth) const {
    int left = baseLeft, right = baseRight;
    const auto& status = props.status;
    const int battery =
        status.battery.glyphWidth + 2 + 8 + (status.battery.label ? status.battery.gap + labelWidth : 0);
    (status.batteryLeft ? left : right) += battery;
    if (clockWidth && centeredClockReserve)
      right = std::max(right, rect.width - side - (rect.width - clockWidth) / 2 + 8);
    return {left, right};
  }

  template <class Capture>
  bool layouts(Capture capture) {
    if (!shared) return capture(baseLeft, baseRight, false);
    // Both sets index pixel widths of the sixteen fixed Ubuntu 8 glyphs.
    std::bitset<128> batteryWidths, clockWidths;
    char value[10];
    if (props.status.battery.label) {
      for (unsigned percent = 0; percent <= 100; ++percent) {
        snprintf(value, sizeof(value), "%u%%", percent);
        const unsigned w = target.width(value);
        if (w >= batteryWidths.size()) return false;
        batteryWidths[w] = true;
      }
    } else
      batteryWidths[0] = true;
    clockWidths[0] = true;
    if (centeredClockReserve && clockEnabled)
      for (unsigned hour = 0; hour < 24; ++hour)
        for (unsigned minute = 0; minute < 60; ++minute) {
          xp_hal_clock_format(value, sizeof(value), twelve, hour, minute);
          const unsigned w = target.width(value);
          if (w >= clockWidths.size()) return false;
          clockWidths[w] = true;
        }
    for (unsigned bw = 0; bw < batteryWidths.size(); ++bw) {
      if (!batteryWidths[bw]) continue;
      for (unsigned cw = 0; cw < clockWidths.size(); ++cw) {
        if (!clockWidths[cw]) continue;
        const auto [left, right] = reserves(bw, cw);
        if (!capture(left, right, true)) return false;
      }
    }
    return true;
  }
#ifndef XP_HOME_BAND_TEST
  template <class Capture>
  bool record(XpUiPlan* plan, XpUiRect clip, uint8_t orientation, Capture capture) {
    const XpGlyphClip outer{clip.x, clip.y, clip.x + clip.w, clip.y + clip.h};
    target.slots =
        xp_ui_header_slots(plan, {rect.x, rect.y, rect.width, rect.height}, outer, orientation, sizeof(*this) + 8);
    if (!target.slots) return false;
    content = nullptr;
    const bool ready = layouts([&](int left, int right, bool changes) {
      if (!changes) return capture(left, right);
      const auto group = xp_ui_header_begin(plan, target.slots, key(left, right));
      if (group == UINT16_MAX - 1) return true;
      return group != UINT16_MAX && capture(left, right) && xp_ui_header_end(plan, group);
    });
    return ready && xp_ui_header_finish(plan, target.slots);
  }
  static uint32_t key(int left, int right) {
    return (static_cast<uint32_t>(static_cast<uint16_t>(left)) << 16) | static_cast<uint16_t>(right);
  }
#endif
  void commit(HeaderSample* committed) override {
    HeaderSample sample{};
    sample.percentage = powerManager.getBatteryPercentage();
    sample.charging = gpio.isUsbConnected();
    if (clockEnabled && halClock.isAvailable()) halClock.formatTime(sample.clock, sizeof(sample.clock), twelve);
    bind(sample);
    if (committed) *committed = sample;
  }
  void bind(const HeaderSample& sample) {
    props.status.battery.percent = std::min<uint16_t>(100, sample.percentage);
    props.status.battery.charging = sample.charging;
    if (props.status.battery.label)
      snprintf(percentage, sizeof(percentage), "%u%%", static_cast<unsigned>(sample.percentage));
    memcpy(clock, sample.clock, sizeof(clock));
    props.status.clockText = clock[0] ? clock : nullptr;
    if (shared) {
      const auto [left, right] = reserves(props.status.battery.label ? target.width(percentage) : 0,
                                          props.status.clockText ? target.width(clock) : 0);
#ifndef XP_HOME_BAND_TEST
      if (target.slots)
        xp_ui_header_select(target.slots, key(left, right));
      else
#endif
      {
        content->leftReserve = left;
        content->rightReserve = right;
        frame.chooseHeaderVariant(index, left, right);
      }
    }
#ifndef XP_HOME_BAND_TEST
    if (target.slots) drawStatus();
#endif
  }
  void drawStatus() const {
    fui::InteractionBuffer<1> hits;
    const fui::InputSnapshot input{};
    fui::Frame<1> frame(target, device, input, hits);
    fui::header(frame, rect, props);
  }
  void paint(const XpGlyphTarget& pixels) const override {
    target.bind(&pixels);
    drawStatus();
    target.bind(nullptr);
  }

 private:
  mutable StatusTarget target;
  fui::DeviceContext device;
  fui::HeaderProps props{};
  fui::HeaderProps* content = nullptr;
  fui::Rect rect{};
  ListBandPresentation& frame;
  unsigned index;
  int baseLeft = 0, baseRight = 0, side = 0;
  bool shared = false, centeredClockReserve = false;
  char percentage[8] = "0%";
  char clock[10]{};
  bool clockEnabled = false, twelve = false;
};
}  // namespace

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
  const HeaderSample* saved = frozen;
#ifndef XP_HOME_BAND_TEST
  if (!saved) saved = savedHeader();
#endif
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
  const HeaderSample initial{};
  chrome->header.capture(renderer, Rect{c.rect.x, c.rect.y, c.rect.w, c.rect.h}, title, trailing, back,
                         saved ? saved : &initial);
  if (actionIcon) chrome->header.setTrailingIcon(fui::bitmapFromIcon(*actionIcon));
#ifndef XP_HOME_BAND_TEST
  if (auto* plan = recordingList()) {
    auto sample = makeUniqueNoThrow<HeaderStatus>(renderer, *this, cursor);
    auto& props = chrome->header.properties();
    const auto bounds = chrome->header.bounds();
    if (!sample || !sample->prepare(renderer, props, bounds)) return false;
    const auto fonts = uiScaleSpec();
    fui::GfxRendererTarget native(renderer);
    native.setFont(fui::GfxRendererTarget::FONT_SMALL, SMALL_FONT_ID);
    native.setFont(fui::GfxRendererTarget::FONT_BODY, fonts.bodyFontId);
    native.setFont(fui::GfxRendererTarget::FONT_TITLE, fonts.titleFontId);
    native.setFont(fui::GfxRendererTarget::FONT_LABEL, SMALL_FONT_ID);
    RecordingUiTarget target(native, renderer);
    const auto device = native.deviceContext();
    const fui::InputSnapshot input{};
    const auto previous = renderer.getClipRect();
    renderer.setClipRect(clip.x, clip.y, clip.w, clip.h);
    const bool ready =
        sample->record(plan, clip, static_cast<uint8_t>(renderer.getOrientation()), [&](int left, int right) {
          props.leftReserve = left;
          props.rightReserve = right;
          fui::InteractionBuffer<1> hits;
          fui::Frame<1> frame(target, device, input, hits);
          fui::header(frame, bounds, props);
          return xp_ui_plan_ready(plan);
        });
    renderer.setClipRect(previous[0], previous[1], previous[2], previous[3]);
    if (!ready) return false;
    if (saved)
      sample->bind(*saved);
    else
      status(std::move(sample));
    return true;
  }
#endif
  auto* owned = chrome.release();
  auto paint = [](void* p, const XpGlyphTarget*, const XpUiCommand*, XpUiRect) {
    const auto& chrome = *static_cast<Chrome*>(p);
    chrome.header.paint(chrome.renderer);
  };
  auto release = [](void* p) { delete static_cast<Chrome*>(p); };
  if (frozen) return stamp(Ink::Both, paint, owned, c, clip, true, release);
  return captureHeader(owned->header.properties(), owned->header.bounds(), paint, owned, c, clip, release);
}

bool ListBandPresentation::captureHeader(fui::HeaderProps& chrome, fui::Rect band, Paint paint, void* owner,
                                         const XpUiCommand& c, XpUiRect clip, Release release) {
#ifndef XP_HOME_BAND_TEST
  if (auto* plan = recordingList()) {
    auto sample = makeUniqueNoThrow<HeaderStatus>(renderer, *this, cursor);
    const bool ready =
        sample && sample->prepare(renderer, chrome, band) &&
        sample->record(plan, clip, static_cast<uint8_t>(renderer.getOrientation()), [&](int left, int right) {
          chrome.leftReserve = left;
          chrome.rightReserve = right;
          return stamp(Ink::Both, paint, owner, c, clip);
        });
    if (ready) {
      if (const auto* saved = savedHeader())
        sample->bind(*saved);
      else
        status(std::move(sample));
    }
    if (release) release(owner);
    return ready;
  }
#endif
  // The root owns the label storage. Alternatives share it until the completed transfer detaches.
  borrow(nullptr, owner, c, clip, release);
#ifndef XP_HOME_BAND_TEST
  // A replay already owns the sample used when the header was published.
  if (original) return stamp(Ink::Both, paint, owner, c, clip, true);
#endif
  return captureLiveHeader(chrome, band, paint, owner, c, clip, release != nullptr);
}

// A committed header has one layout. Keep live status layout enumeration off its replay stack.
[[gnu::noinline]] bool ListBandPresentation::captureLiveHeader(fui::HeaderProps& chrome, fui::Rect band, Paint paint,
                                                               void* owner, const XpUiCommand& c, XpUiRect clip,
                                                               bool retained) {
  auto sample = makeUniqueNoThrow<HeaderStatus>(renderer, *this, cursor);
  if (!sample || !sample->prepare(renderer, chrome, band)) return false;
  const bool ready = sample->layouts([&](int left, int right, bool changes) {
    chrome.leftReserve = left;
    chrome.rightReserve = right;
    if (changes) {
      if (chooseHeaderVariant(cursor, left, right)) return true;
      if (!headerVariant(left, right)) return false;
    }
    return stamp(Ink::Both, paint, owner, c, clip, true, nullptr, retained);
  });
  variant = nullptr;
  if (!ready) return false;
  status(std::move(sample));
  return true;
}
#endif
