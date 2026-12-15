#pragma once

#include <GfxRenderer.h>
#include <xp_ui_boot.h>

// The entry call owns the command arena. Text and the logo are immutable flash resources.
class BootSplashPresentation {
  GfxRenderer& renderer;
  const char* const labels[3];
  static int32_t textWidth(void* context, uint32_t handle, int32_t font, uint8_t style);
  XpUiCommand commands[5]{};
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  static bool prepareRows(GfxRenderer&, DetachedRows&);
#endif

 public:
  BootSplashPresentation(GfxRenderer& renderer, const char* version, const char* title, const char* subtitle)
      : renderer(renderer), labels{version, title, subtitle} {}

  bool prepare(XpUiScene& scene);
  XpUiPaint resources();
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  static bool replay(void*, PresentationSource::Use, void*, DetachedRows*, bool);
#endif
};
