#pragma once
#include "activities/boot_sleep/BootUiActivity.h"

class CrashActivity : public BootUiActivity {
 protected:
  std::string panicMessage;

 public:
  explicit CrashActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : BootUiActivity("Crash", renderer, mappedInput) {}
  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;
};

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3 && !(defined(XP_FBF_COMPARE) && XP_FBF_COMPARE)
class BandedCrashActivity final : public CrashActivity {
  ListBandPresentation::Receipt receipt{};
  static bool replay(void*, PresentationSource::Use, void*, DetachedRows*, bool);
  bool paintReport(XpUiRefresh, CrashPaint&);

 public:
  using CrashActivity::CrashActivity;
  ~BandedCrashActivity() override { renderer.forgetPresentation(&receipt.source); }
  void render(RenderLock&&) override;
};
#endif
