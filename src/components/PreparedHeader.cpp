#include "PreparedHeader.h"

#include <cstdio>
#if XP_UI_PREPARED_TEXT
#include <PreparedGfxTarget.h>
#endif

#include "UIScale.h"

namespace fui = freeink::ui;

void PreparedHeader::capture(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                             bool backButton, const HeaderSample* sample) {
  const auto fonts = uiScaleSpec();
  fui::GfxRendererTarget target(renderer);
  target.setFont(fui::GfxRendererTarget::FONT_BODY, fonts.bodyFontId);
#if XP_UI_PREPARED_TEXT
  device = target.deviceContext();
#endif
  band = BaseTheme::prepareHeader(renderer, rect, title, subtitle, backButton, target, props, sample);
  if (props.status.battery.label) {
    snprintf(percentage, sizeof(percentage), "%s", props.status.battery.label);
    props.status.battery.label = percentage;
  }
  if (props.status.clockText) {
    snprintf(clock, sizeof(clock), "%s", props.status.clockText);
    props.status.clockText = clock;
  }
}

bool PreparedHeader::separateStatus(const GfxRenderer& renderer, fui::Rect& rect, fui::HeaderStatusProps& status) {
  const auto fonts = uiScaleSpec();
  fui::GfxRendererTarget target(renderer);
  target.setFont(fui::GfxRendererTarget::FONT_BODY, fonts.bodyFontId);
  target.setFont(fui::GfxRendererTarget::FONT_TITLE, fonts.titleFontId);
  // On a shared line, the live status width changes the title and trailing-label layout.
  if (props.title &&
      (band.height - target.lineHeight(props.titleText.font)) / 2 + props.titleOffsetY < props.status.stripHeight)
    return false;
  rect = band;
  status = props.status;
  props.status.showBattery = false;
  props.status.clockText = nullptr;
  return true;
}

void PreparedHeader::paint(const GfxRenderer& renderer) const {
  const auto fonts = uiScaleSpec();
#if XP_UI_PREPARED_TEXT
  PreparedGfxTarget target(renderer, SMALL_FONT_ID, fonts.bodyFontId, fonts.titleFontId, SMALL_FONT_ID);
  static constexpr fui::InputSnapshot input{};
  fui::InteractionBuffer<1> hits;
  fui::Frame<1> frame(target.targetForPass(), device, input, hits);
  fui::header(frame, band, props);
#else
  fui::GfxRendererFrame<1> ui(renderer, SMALL_FONT_ID, fonts.bodyFontId, fonts.titleFontId);
  ui.target.setFont(fui::GfxRendererTarget::FONT_LABEL, SMALL_FONT_ID);
  fui::header(ui.frame, band, props);
#endif
}
