// Header from 5937ec3a with the fork’s glyph accessor. Footer from 5caf54ee9.
int legacyHeaderBandTopShift() { return 10 - UITheme::getInstance().getMetrics().topPadding; }


int legacyHeaderStatusInset() { return 22; }

void legacyApplyHeaderStatus(const GfxRenderer& renderer, freeink::ui::HeaderProps& props) {
  const ThemeMetrics& metrics = UITheme::getInstance().getMetrics();
  auto& status = props.status;

  status.battery.text.font = freeink::ui::GfxRendererTarget::FONT_LABEL;

  status.showBattery = true;
  const uint16_t percentage = powerManager.getBatteryPercentage();
  status.battery.percent = static_cast<uint8_t>(percentage > 100 ? 100 : percentage);
  status.battery.charging = gpio.isUsbConnected();
  static char percentText[8];
  if (SETTINGS.hideBatteryPercentage != CrossPointSettings::HIDE_BATTERY_PERCENTAGE::HIDE_ALWAYS) {
    snprintf(percentText, sizeof(percentText), "%u%%", static_cast<unsigned>(percentage));
    status.battery.label = percentText;
  }
  status.battery.glyphWidth = 16;
  status.battery.glyphHeight = 12;
  status.battery.gap = 4;
  status.batteryLeft = false;
  status.edgeInset = static_cast<int16_t>(legacyHeaderStatusInset());

  constexpr int16_t headerButtonSize = 48;
  const int16_t bandHeight = static_cast<int16_t>(metrics.headerHeight);
  const int16_t strip = 20;
  const int titleFontId = uiScaleSpec().titleFontId;
  int16_t opticalDrop = 0;
  const auto* font = renderer.getFontMap().font(titleFontId, EpdFontFamily::REGULAR);
  EpdGlyph decoded;
  if (font && font->data && font->data->advanceY) {
    if (const auto* glyph = font->getGlyph('H', decoded)) {
      const int cell = font->data->advanceY;
      const int center = (font->data->ascender - glyph->top) * 2 + glyph->height;
      opticalDrop = ((center - cell) * renderer.getLineHeight(titleFontId) + cell) / (2 * cell);
    }
  }
  props.leadingSize = headerButtonSize;
  props.trailingSize = headerButtonSize;
  props.leadingStyles = freeink::ui::plainStyles(freeink::ui::Paint::solid(freeink::ui::Color::Black));
  const int16_t contentStrip = static_cast<int16_t>(metrics.batteryBarHeight);
  const int shift = legacyHeaderBandTopShift();
  props.actionOffsetY =
      static_cast<int16_t>(contentStrip + (bandHeight - contentStrip - headerButtonSize) / 2 - 4 + opticalDrop - shift);
  props.titleOffsetY = static_cast<int16_t>(contentStrip / 2 + (BoardConfig::ACTIVE.headerOffsetY - shift) / 2);
  status.stripHeight = strip;
  status.clockCentered = false;

  static char clockText[10];
  if (SETTINGS.clockShowInHeader && halClock.isAvailable() &&
      halClock.formatTime(clockText, sizeof(clockText), SETTINGS.clockFormat == 1)) {
    status.clockText = clockText;
  }
}

freeink::ui::Rect legacyHeaderBand(const GfxRenderer& renderer, const freeink::ui::Rect rect,
                                        freeink::ui::HeaderProps& props) {
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  const auto l = static_cast<int16_t>(left);
  const auto r = static_cast<int16_t>(right);
  const int16_t shift = static_cast<int16_t>(legacyHeaderBandTopShift());
  const int16_t offset = static_cast<int16_t>(BoardConfig::ACTIVE.headerOffsetY + shift);
  props.bleed = freeink::ui::Insets{0, r, 0, l};
  const int corner = BoardConfig::ACTIVE.cornerRadius;
  props.status.edgeInset = static_cast<int16_t>(props.status.edgeInset + std::max(0, corner - std::min(left, right)));
  return freeink::ui::Rect{static_cast<int16_t>(rect.x + l), static_cast<int16_t>(rect.y + offset),
                           static_cast<int16_t>(rect.width - l - r), static_cast<int16_t>(rect.height - offset)};
}

void legacyDrawHeader(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle,
                           const bool backButton) {
  namespace fui = freeink::ui;
  const auto spec = uiScaleSpec();
  fui::GfxRendererFrame<1> ui(renderer, spec.smallFontId, spec.bodyFontId, spec.titleFontId);
  const fui::ThemeTokens& tokens = refreshSharedUiThemeTokens(ui.target);
  ui.target.setFont(fui::GfxRendererTarget::FONT_SMALL, SMALL_FONT_ID);
  ui.target.setFont(fui::GfxRendererTarget::FONT_LABEL, SMALL_FONT_ID);

  fui::HeaderProps props;
  props.title = title;
  props.rightLabel = subtitle;  // firmware headers right-align the secondary text
  legacyApplyHeaderStatus(renderer, props);
  const fui::Rect band = legacyHeaderBand(renderer,
                                    fui::Rect{static_cast<int16_t>(rect.x), static_cast<int16_t>(rect.y),
                                              static_cast<int16_t>(rect.width), static_cast<int16_t>(rect.height)},
                                    props);
  if (rect.height < UITheme::getInstance().getMetrics().headerHeight) {
    props.titleOffsetY = 0;
  }
  const int16_t backBtnSize = props.leadingSize;
  const bool showBackButton = backButton && title != nullptr && gpio.hasTouch();
  if (showBackButton) {
    props.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);
    props.leadingAction = 1;  // any non-NO_ACTION id: paints the button, routing is via HeaderBackTapTarget
    HeaderBackTapTarget::set(band.x + 4, band.y + 4 + props.actionOffsetY, backBtnSize, backBtnSize);
  } else {
    HeaderBackTapTarget::clear();
  }
  props.borderEdges = fui::EdgeBottom;
  props.titleText = tokens.titleText;
  props.titleText.align = tokens.headerTitleAlign;
  if (title && props.status.clockText && rect.height < UITheme::getInstance().getMetrics().headerHeight &&
      props.titleText.align == fui::TextAlign::Left) {
    const fui::Rect clockInk =
        ui.target.inkBounds(props.status.battery.text.font, props.status.clockText, props.status.battery.text);
    const fui::Rect titleInk = ui.target.inkBounds(props.titleText.font, title, props.titleText);
    const int clockTop = band.y + (props.status.stripHeight - clockInk.height) / 2;
    const int titleTop = band.y + (band.height - ui.target.lineHeight(props.titleText.font)) / 2 + titleInk.y;
    constexpr int clockTitleGap = 12;
    const int targetTop = std::min(clockTop + clockInk.height + clockTitleGap, band.bottom() - titleInk.height - 6);
    props.titleOffsetY = static_cast<int16_t>(std::max(0, targetTop - titleTop));
  }
  props.subtitleText = tokens.smallText;
  props.styles = tokens.popup;
  props.sidePadding = tokens.headerSidePadding;
  if (title && rect.height < UITheme::getInstance().getMetrics().headerHeight &&
      props.titleText.align == fui::TextAlign::Left) {
    props.sidePadding = props.status.edgeInset;
  }
  if (title != nullptr && props.styles.normal.border.kind == fui::PaintKind::None && tokens.headerUnderline > 0) {
    props.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    props.styles.normal.borderWidth = tokens.headerUnderline;
  }
  fui::header(ui.frame, band, props);
}

void legacyDrawHintLabel(const GfxRenderer& renderer, const int fontId, const char* label, const int x,
                         const int boxWidth, const int boxTop, const int boxHeight) {
  constexpr int textPadding = 4;  // keeps a wrapped label off the button's border
  const int maxTextWidth = boxWidth - (textPadding * 2);

  const int textHeight = renderer.getTextHeight(fontId);
  const int textWidth = renderer.getTextWidth(fontId, label);
  if (textWidth <= maxTextWidth) {
    const int textY = boxTop + std::max(1, (boxHeight - textHeight) / 2);
    renderer.drawText(fontId, x + (boxWidth - 1 - textWidth) / 2, textY, label);
    return;
  }

  // Spaced by the glyph height, not getLineHeight() — that returns the font's
  // full advanceY (leading included), which stacks two lines taller than the
  // button and clips the second one.
  constexpr int lineGap = 2;
  const int step = textHeight + lineGap;
  const auto lines = renderer.wrappedText(fontId, label, maxTextWidth, 2);
  const int block = static_cast<int>(lines.size()) * step - lineGap;
  int lineY = boxTop + std::max(1, (boxHeight - block) / 2);
  for (const auto& line : lines) {
    const int lineWidth = renderer.getTextWidth(fontId, line.c_str());
    renderer.drawText(fontId, x + (boxWidth - 1 - lineWidth) / 2, lineY, line.c_str());
    lineY += step;
  }
}

void legacyDrawButtonHints(GfxRenderer& renderer, const char* btn1, const char* btn2, const char* btn3,
                           const char* btn4) {
  if (gpio.hasTouch()) {
    return;
  }

  const GfxRenderer::Orientation orig_orientation = renderer.getOrientation();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);

  const int pageHeight = renderer.getScreenHeight();
  constexpr int buttonWidth = 106;
  constexpr int buttonHeight = BaseMetrics::values.buttonHintsHeight;
  constexpr int buttonY = BaseMetrics::values.buttonHintsHeight;  // Distance from bottom
  // Keyed to the portrait panel width: the 528-wide X3 gets more spacing than
  // the 480-wide boards (X4, X4 Pro, and the other 800x480 panels).
  constexpr int narrowButtonPositions[] = {25, 130, 245, 350};
  constexpr int wideButtonPositions[] = {38, 154, 268, 384};
  const int* buttonPositions = renderer.getScreenWidth() >= 528 ? wideButtonPositions : narrowButtonPositions;
  const char* labels[] = {btn1, btn2, btn3, btn4};
  const bool grayscale = renderer.getRenderMode() != GfxRenderer::BW && !renderer.grayPlanesAreAbsolute();

  for (int i = 0; i < 4; i++) {
    // Only draw if the label is non-empty
    if (labels[i] != nullptr && labels[i][0] != '\0') {
      const int x = buttonPositions[i];
      // Zero gray-plane bits leave the monochrome hint from the base pass intact.
      renderer.fillRect(x, pageHeight - buttonY, buttonWidth, buttonHeight, grayscale);
      if (grayscale) continue;
      renderer.drawRect(x, pageHeight - buttonY, buttonWidth, buttonHeight);
      legacyDrawHintLabel(renderer, UI_10_FONT_ID, labels[i], x, buttonWidth, pageHeight - buttonY, buttonHeight);
    }
  }

  renderer.setOrientation(orig_orientation);
}

XpUiRect legacyFooterClip(GfxRenderer& renderer, XpUiRect clip) {
  const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
  // Utility hints draw in portrait coordinates over a rotated reader.
  switch (renderer.getOrientation()) {
    case GfxRenderer::Portrait:
      break;
    case GfxRenderer::LandscapeClockwise:
      clip = {clip.y, static_cast<int16_t>(w - clip.x - clip.w), clip.h, clip.w};
      break;
    case GfxRenderer::PortraitInverted:
      clip = {static_cast<int16_t>(w - clip.x - clip.w), static_cast<int16_t>(h - clip.y - clip.h), clip.w, clip.h};
      break;
    case GfxRenderer::LandscapeCounterClockwise:
      clip = {static_cast<int16_t>(h - clip.y - clip.h), clip.x, clip.h, clip.w};
      break;
  }
  return clip;
}
