#pragma once
#include <string>
#include <variant>

#include "BootUiActivity.h"

class Bitmap;
class HalFile;
struct SleepCover;
struct DetachedRows;

class SleepActivity final : public BootUiActivity {
 public:
  explicit SleepActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool fromTimeout = false)
      : BootUiActivity("Sleep", renderer, mappedInput), fromTimeout(fromTimeout), state(std::in_place_type<Entering>) {}
  void onEnter() override;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  void prepareForSleep() override;
#endif

 private:
  struct Entering {
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
    DetachedRows previous;
#endif
  };
  struct Drawing {
    XpUiSleepPlan plan;
    SleepCover* cover = nullptr;
  };
  // The old screen is needed only before drawing starts. Cover operands live only during drawing.
  bool fromTimeout;
  std::variant<Entering, Drawing> state;
  static_assert(sizeof(state) == sizeof(Drawing) + alignof(Drawing));
  Drawing& drawing() { return std::get<Drawing>(state); }
  const Bitmap* grayCover();
  XpUiSleepPlan planForEntry() const;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  void refreshSleepSource(const XpUiSleepPlan&, DetachedRows&);
  void showQuickSleep(DetachedRows&);
  void prepareSleepArtwork(const XpUiSleepPlan&, SleepStandby&, DetachedRows& previous, DetachedRows& background);
#endif
  void renderLastScreenSleepScreen();
  void renderSleepRoute(uint8_t route, DetachedRows* background = nullptr);
  void renderDefaultSleepScreen();
  void renderCustomSleepScreen();
  enum class BmpProbe { Invalid, Rendered, Refused, NeedsConversion };
  BmpProbe renderScreenReadyBmp(HalFile& file, const char* path, bool& nativePalette);
  enum class BmpSource { Cache, Original };
  BmpProbe renderBmpFile(HalFile& file, const char* path, BmpSource source, bool originalThresholds = false);
  bool renderCustomSleepBmp(const std::string& path);
  bool renderCoverSleepScreen(DetachedRows* background);
  struct BookCoverInput {
    std::string path;
    DetachedRows* background;
  };
  bool renderBookCoverFile(const BookCoverInput& input);
  void renderBitmapSleepScreen(const Bitmap& bitmap, bool preserveBackground = false);
  bool renderSleepOverlayFile(HalFile& file, const char* pathForLog, DetachedRows* background);
  bool renderRegularSleepOverlay(HalFile& file, const char* pathForLog, DetachedRows* background);
  bool renderTransparentOverlayPng(const std::string& path, DetachedRows* background);
  bool renderSleepOverlayPath(const std::string& path, DetachedRows* background);
  void renderTransparentCustomSleepScreen(DetachedRows* background = nullptr);
  void renderBlankSleepScreen();
};
