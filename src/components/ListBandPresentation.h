#pragma once

#include <GfxRenderer.h>

#if (FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3) || defined(XP_HOME_BAND_TEST)
#include <PresentationSource.h>
#include <xp_display.h>

#include <climits>
#include <memory>
#include <optional>
#include <span>

#include "components/themes/BaseTheme.h"
#ifndef XP_HOME_BAND_TEST
#include "MappedInputManager.h"
#endif

// Resolve text and resources once, then replay the recorded operations for each panel band.
namespace freeink {
struct Icon;
}
struct StatusPreviewSample;
class SavedOptionDialog;
class ListBandPresentation {
 public:
  using Paint = void (*)(void*, const XpGlyphTarget*, const XpUiCommand*, XpUiRect);
  using Release = void (*)(void*);
  using Freeze = bool (*)(void*, ListBandPresentation&, const XpUiCommand&, XpUiRect);

  ListBandPresentation(GfxRenderer& renderer, const XpUiScene& scene, bool invert = false);
  ~ListBandPresentation();
  ListBandPresentation(const ListBandPresentation&) = delete;
  ListBandPresentation& operator=(const ListBandPresentation&) = delete;
  bool releaseDetachedRows(DetachedRows& rows);
  static bool deliver(std::unique_ptr<ListBandPresentation> frame, PresentationSource::Use use, void* context,
                      DetachedRows* serial);
  bool prepare(XpUiPaint source, Freeze freeze, bool allowOutputInversion = false);
  bool collect(XpUiPaint source, bool allowOutputInversion = false);
  const XpUiCommand* collectedResource(uint32_t handle) const;
  bool freezeResources(Freeze freeze, void* owner);
  // Resolve the leaf under its scene clip while its owner is live.
  bool stamp(Paint paint, void* owner, const XpUiCommand& command, XpUiRect clip, Release release = nullptr);
  // Narrows a scene clip for a leaf whose paint never leaves its command rectangle.
  static XpUiRect inside(XpUiRect clip, XpUiRect rect);
  bool qrModules(XpUiRect bounds, XpUiRect clip, const uint8_t* bits, size_t bytes, uint8_t modules);
  size_t planBytes() const;
#ifndef XP_HOME_BAND_TEST
  bool nativePage(std::span<const uint8_t> data, int font, int x, int y, XpUiRect clip);
  bool footer(const XpUiCommand& command, XpUiRect clip, MappedInputManager::Labels labels);
  struct Popup {
    enum class Kind : uint8_t { Empty, Message, Progress, Options, ReaderDialog, SavedOptions, SavedReaderDialog };
    union {
      const char* message = nullptr;
      const OptionPopup* options;
      const Rect* progressBounds;
      const SavedOptionDialog* saved;
    };
    int16_t value = INT16_MIN;
    Kind kind = Kind::Empty;
  };
  struct Receipt {
    PresentationSource source;
    HeaderSample status;
    uint32_t pixelDigest;
    uint16_t commands;
    bool operationDigest : 1 = false;
    bool listWindows : 1 = false;
    mutable Popup popups[2]{};
    mutable uint32_t popupDigest = 0;
  };
  using Raster = bool (*)(void*, const XpGlyphTarget&);
  bool prepareRaster(Raster paint, void* owner, Release release, uint8_t* sharedStrip = nullptr);
  enum class WindowScreen : uint8_t { None, PopupUnderlay, List, Keyboard, ReaderMenu, Popup, Toolbar };
  bool listWindow(WindowScreen screen, void* history = nullptr, const XpUiPlan* toolbar = nullptr);
  uint32_t homePlanSignature() const;
  void homeWindow(void* history);

  bool prepareWhite();
  static bool showWhitePopup(GfxRenderer&, const PopupRequest&);
  bool prepareOverlay(Raster underlay, void* owner, XpUiPaint bindings, Release release = nullptr);
  XpUiPlan* recordingList() const { return listPlan.get(); }
  void record(Receipt& value) { recording = &value; }
  void replay(const Receipt& value, bool publish = true) {
    original = &value;
    publishPopup = publish;
  }
  bool reproducesOriginal();
  PresentationSource* publishRecord();
  const HeaderSample* savedHeader() const { return original ? &original->status : nullptr; }
  bool prepareOption(const Popup& popup);
  bool prepareMessages(const Popup* messages, unsigned length);
  const uint8_t* preparedBand(int first, int rows) { return paintRows(strip(), first, rows) ? strip() : nullptr; }
  bool deferBaseline(HalDisplay::DeferredBaseline*);
  bool prepareReaderDialog(const OptionPopup& popup);
  bool prepareSavedReaderDialog(const SavedOptionDialog& popup, int selection);
  void accountUnderlay(size_t bytes) { underlayPlanBytes = bytes < 24 * 1024 ? bytes : 24 * 1024; }
  bool prepareOverlay(Raster paint, ListBandPresentation* owner, XpUiPaint bindings, Release release) {
    hasActionUnderlay = true;
    accountUnderlay(owner->planBytes());
    return prepareOverlay(paint, static_cast<void*>(owner), bindings, release);
  }
  void useDetachedUnderlay(const DetachedRows& page);
  uint8_t* redrawRasterStrip() const { return strip(); }
  bool presentMessage(const char* message);
#endif
  class StatusLayer {
   public:
    virtual ~StatusLayer() = default;
    virtual void commit() = 0;

   private:
    friend class ListBandPresentation;
    std::unique_ptr<StatusLayer> next;
  };
  void status(std::unique_ptr<StatusLayer> layer);
#ifndef XP_HOME_BAND_TEST
  bool statusPreview(const XpUiCommand&, XpUiRect, int captionPadding, StatusPreviewSample* capture = nullptr);
#endif
  bool screenHeader(const XpUiCommand&, XpUiRect, const char* title, const char* trailing, bool back,
                    const freeink::Icon* actionIcon = nullptr, const HeaderSample* frozen = nullptr);
  const HeaderSample& headerSample();
  bool captureHeader(Paint paint, void* owner, const XpUiCommand& command, XpUiRect clip, Release release = nullptr);
  bool pageFontPixels(int font, const char* text, uint8_t styles);
  bool text(const XpUiCommand& command, XpUiRect clip, const char* value);
  bool paintRows(uint8_t* dest, int first, int rows);
  bool install(bool replacePendingBaseline = false);
  unsigned bands() const { return calls; }

 private:
  friend struct ReaderActionPresentation;
  struct Frozen;
  GfxRenderer& renderer;
  XpUiScene scene;
  XpGlyphTarget target{};
  XpDisplayHomeSource homeSource{};
  XpUiPaint resources{};
  std::unique_ptr<uint8_t[]> scratch;
  uint8_t* borrowedStrip = nullptr;
  uint8_t* strip() const { return borrowedStrip ? borrowedStrip : scratch.get(); }
  uint16_t completedRows = 0;
  unsigned calls = 0;
  std::unique_ptr<StatusLayer> statusLayers;
  std::optional<HeaderSample> sampledHeader;
  uint32_t fontGeneration = 0;
  bool complete = false, installed = false;
  const bool invert;
  bool wireInverted = false;
#ifndef XP_HOME_BAND_TEST
  void setWindow(WindowScreen screen, void* history, const XpUiPlan* plan, uint32_t underlay = 0);
  const DetachedRows* detachedUnderlay = nullptr;
  Raster raster = nullptr;
  void* rasterOwner = nullptr;
  Release releaseRaster = nullptr;
  Receipt* recording = nullptr;
  const Receipt* original = nullptr;
  bool publishPopup = true;
  bool popupsDeferred = false;
#endif
  uint16_t underlayPlanBytes = 0;
  uint8_t planCapacity = 0;
  struct DropPlan {
    void operator()(XpUiPlan* plan) const { xp_ui_plan_drop(plan); }
  };
  using OwnedPlan = std::unique_ptr<XpUiPlan, DropPlan>;
  OwnedPlan listPlan;
  bool hasActionUnderlay = false;
  bool recordList(Freeze freeze, void* owner);
  std::unique_ptr<OwnedPlan[]> popupPlans;
  unsigned popupCount = 0;
#ifndef XP_HOME_BAND_TEST
  bool reservePopupPlans(unsigned length);
  bool recordPopups(const Popup* popups, unsigned length, unsigned index);
  bool capturePopup(const Popup& popup, unsigned index) { return recordPopups(&popup, 1, index); }
  bool restorePopups();
  bool submitPopup(const PopupRequest& request);
  bool checkPixels(uint32_t expected);
  bool operationSignature(uint32_t& value) const;
  // Popup count of the last checkPixels() that painted and matched every band; UINT_MAX if none.
  unsigned checkedPopups = UINT_MAX;
#endif
  static uint32_t feed(void*, uint8_t*, uint16_t, uint16_t);
};
#endif
