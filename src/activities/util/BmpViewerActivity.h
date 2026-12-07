#pragma once

#include <functional>
#include <string>

#include "MappedInputManager.h"
#include "activities/boot_sleep/BootUiActivity.h"

struct ViewerUnderlay;

class BmpViewerActivity final : public BootUiActivity {
 public:
  BmpViewerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string filePath);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override {
    if (rustSceneRejected()) paintImageView();
  }
  XpUiInterest rustInterest(uint32_t) const override;
  XpUiEffect updateRust(const XpUiInput&) override;
  void applyRustEffect(const XpUiEffect&) override;
  void drawBootHints() override;
  void drawImageHints(uint8_t flags);

 private:
  void loadSiblingImages();
  void doSetSleepCover();
  bool canSetSleepCover() const;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  bool renderResidentFile(class ImageToFramebufferDecoder& decoder, const struct RenderConfig& config, bool gray);
  bool renderResidentBitmap(const Bitmap& source, int x, int y);
#endif
  bool renderImage();
  void paintImageView(ViewerUnderlay* outgoing = nullptr);
  void enterImage(ViewerUnderlay* outgoing);
  bool saveJpegSleepCover();

  std::string filePath;
  std::vector<std::string> siblingImages;
  bool longPress = false;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  bool committedImage = false;
  uint8_t committedHints = 0;
  bool presentImage(class ViewerImagePresentation&);
  void selectSibling(const std::string& directory, int index);
#endif
  XpUiImageState state{-1, 0, 0, {}};
};
