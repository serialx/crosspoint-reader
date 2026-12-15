#pragma once
#include <BoardConfig.h>

#include <string>

#include "SettingsUiActivity.h"

// Read-only device information: detected hardware (device profile, display
// controller and panel, touch, frontlight, RTC, IMU), firmware version, MAC address, EEGO UID, and the SD card's
// size, used and free space. Rows are informational; activating one does nothing.
class AboutActivity final : public SettingsUiActivity {
 public:
  explicit AboutActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  static constexpr int ITEM_COUNT = 14 + FREEINK_DEVICE_PICCO + FREEINK_DEVICE_EEGO_A4;

  void onEnter() override;

 private:
  int listCount() const override { return ITEM_COUNT; }
  const SettingsUiRow* rowAt(int i) const override { return i >= 0 && i < listCount() ? &rowItems_[i] : nullptr; }
  void prepareRows() override;
  void activateIndex(int) override {}
  const char* headerTitle() const override;

  std::string rowValues_[ITEM_COUNT];
  SettingsUiRow rowItems_[ITEM_COUNT]{};
};
