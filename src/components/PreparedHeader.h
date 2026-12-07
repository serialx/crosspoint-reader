#pragma once

#include <FreeInkUIGfxRenderer.h>

#include "themes/BaseTheme.h"

// The enclosing presentation keeps its title and trailing label alive until all paints finish.
class PreparedHeader {
  freeink::ui::HeaderProps props{};
  freeink::ui::Rect band{};
#if XP_UI_PREPARED_TEXT
  freeink::ui::DeviceContext device{};
#endif
  char percentage[8]{};
  char clock[10]{};

 public:
  PreparedHeader() = default;
  void capture(const GfxRenderer& renderer, Rect rect, const char* title, const char* subtitle, bool backButton,
               const HeaderSample* sample = nullptr);
  PreparedHeader(const PreparedHeader&) = delete;
  PreparedHeader& operator=(const PreparedHeader&) = delete;
  void setCharging(bool charging) { props.status.battery.charging = charging; }
  void setTrailingIcon(const freeink::ui::BitmapRef& icon) {
    props.trailingIcon = icon;
    props.trailingAction = 1;
    props.trailingStyles = freeink::ui::plainStyles(freeink::ui::Paint::solid(freeink::ui::Color::Black));
  }
  bool separateStatus(const GfxRenderer& renderer, freeink::ui::Rect& rect, freeink::ui::HeaderStatusProps& status);
  void paint(const GfxRenderer& renderer) const;
};
