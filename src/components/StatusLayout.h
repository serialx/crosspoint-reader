#pragma once

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <xp_epub_session.h>

#include "CrossPointSettings.h"
#include "UITheme.h"
#include "fontIds.h"

// Keep the text lane inside the rotated bottom inset.
inline int readerStatusOffset(int bottom) {
  const int drop = BoardConfig::ACTIVE.statusBarOffsetY;
  return drop ? std::min(drop, bottom - (BoardConfig::ACTIVE.viewableInsets.bottom - drop)) : 0;
}

// Layout and font selection precede the committed hardware sample for both status-bar users.
[[gnu::always_inline]] inline void captureStatusLayout(const GfxRenderer& renderer, XpEpubStatusFacts* out,
                                                       const uint8_t* bookmark) {
  *out = {};
  const auto sb = SETTINGS.statusBarSpec();
  const auto& theme = UITheme::getInstance();
  const auto& metrics = theme.getMetrics();
  int margins[4];
  renderer.getOrientedViewableTRBL(&margins[0], &margins[1], &margins[2], &margins[3]);
  out->margin_right = margins[1];
  out->margin_bottom = margins[2];
  out->margin_left = margins[3];
  out->screen_width = renderer.getScreenWidth();
  out->screen_height = renderer.getScreenHeight();
  out->status_height = UITheme::getInstance().getStatusBarHeight();
  out->progress_height = UITheme::getInstance().getProgressBarHeight();
  out->status_margin = metrics.statusBarVerticalMargin;
  out->horizontal_margin = metrics.statusBarHorizontalMargin;
  out->corner = BoardConfig::ACTIVE.bottomCornerRadius ? BoardConfig::ACTIVE.bottomCornerRadius
                                                       : BoardConfig::ACTIVE.cornerRadius;
  out->offset_y = readerStatusOffset(margins[2]);
  if (BoardConfig::isEegoA4()) out->status_height -= out->progress_height;
  out->battery_width = metrics.batteryWidth;
  out->battery_height = metrics.batteryHeight;
  out->font = SMALL_FONT_ID;
  out->estimate_font = UI_10_FONT_ID;
  out->bookmark = bookmark;
  out->show_count = sb.showChapterPageCount;
  out->show_percent = sb.showBookProgressPercent;
  out->title_mode = sb.titleMode;
  out->show_battery = sb.showBattery;
  out->show_battery_percent = sb.showBatteryPercent;
  out->clock_mode = sb.clockMode;
  out->bar_mode = sb.progressBarMode;
  out->bar_height = sb.progressBarHeightPx;
  out->clock_available = halClock.isAvailable();
  out->clock_12h = sb.clock12h;
  out->battery_style = GUI.batteryFillStyle();
}
