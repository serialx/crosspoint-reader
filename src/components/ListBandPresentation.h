#pragma once

#include <GfxRenderer.h>

#if (FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3) || defined(XP_HOME_BAND_TEST)
#include <PresentationSource.h>
#include <xp_display.h>

#include <climits>
#include <memory>
#include <span>
#ifndef XP_HOME_BAND_TEST
#include "MappedInputManager.h"
#include "components/themes/BaseTheme.h"
#endif

// A resource raster covers one native leaf (glyph run, widget or icon).
// Rust continues to paint the scene geometry and apply its scopes for each panel band.
namespace freeink {
struct Icon;
}
namespace freeink::ui {
struct HeaderProps;
struct Rect;
}  // namespace freeink::ui
struct HeaderSample;
struct StatusPreviewSample;
class SavedOptionDialog;
class ListBandPresentation {
 public:
  using Paint = void (*)(void*, const XpGlyphTarget*, const XpUiCommand*, XpUiRect);
  enum class Ink { Black, White, Both };
  using Release = void (*)(void*);
  using Freeze = bool (*)(void*, ListBandPresentation&, const XpUiCommand&, XpUiRect);

  ListBandPresentation(GfxRenderer& renderer, const XpUiScene& scene, bool invert = false);
  ~ListBandPresentation();
  ListBandPresentation(const ListBandPresentation&) = delete;
  ListBandPresentation& operator=(const ListBandPresentation&) = delete;
  bool ownScene();
  bool detached() const { return ownedCommands != nullptr; }
  bool releaseDetachedRows(DetachedRows& rows);
  static bool deliver(std::unique_ptr<ListBandPresentation> frame, PresentationSource::Use use, void* context,
                      DetachedRows* serial);
  bool prepare(XpUiPaint source, Freeze freeze, bool allowOutputInversion = false);
  bool collect(XpUiPaint source, bool allowOutputInversion = false);
  const XpUiCommand* collectedResource(uint32_t handle) const;
  bool freezeResources(Freeze freeze, void* owner, bool* missingSdPixels = nullptr);
  // Bands the clip cannot reach are skipped, so a paint must stay inside its clip. An empty clip is unbounded.
  bool stamp(Ink ink, Paint paint, void* owner, const XpUiCommand& command, XpUiRect clip, bool prepareText = false,
             Release release = nullptr, bool retained = false);
  // Narrows a scene clip for a leaf whose paint never leaves its command rectangle.
  static XpUiRect inside(XpUiRect clip, XpUiRect rect);
#ifndef XP_HOME_BAND_TEST
  bool nativePage(std::span<const uint8_t> data, int font, int x, int y, XpUiRect clip);
  bool qrModules(XpUiRect bounds, XpUiRect clip, const uint8_t* bits, size_t bytes, uint8_t modules);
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
    bool planned : 1 = false;
    bool operationDigest : 1 = false;
    bool listWindows : 1 = false;
    mutable Popup popups[2]{};
    mutable uint32_t popupDigest = 0;
  };
  using Raster = bool (*)(void*, const XpGlyphTarget&);
  bool prepareRaster(Raster paint, void* owner, Release release, uint8_t* sharedStrip = nullptr);
  static bool usesRecordedPainter();
  enum class WindowScreen : uint8_t { None, PopupUnderlay, List, Keyboard, ReaderMenu, Popup, Toolbar };
  bool listWindow(WindowScreen screen, void* history = nullptr, const XpUiPlan* toolbar = nullptr);
  uint32_t homePlanSignature() const;
  void homeWindow(void* history);

  bool prepareWhite();
  static bool showWhitePopup(GfxRenderer&, const PopupRequest&);
  bool prepareOverlay(Raster underlay, void* owner, XpUiPaint bindings, Release release = nullptr);
  void useListPlan(bool enabled = true) { preferListPlan = enabled; }
  XpUiPlan* recordingList() const { return preparingList ? listPlan.get() : nullptr; }
  void record(Receipt& value) { recording = &value; }
  void replay(const Receipt& value, bool publish = true) {
    original = &value;
    useListPlan(value.planned);
    publishPopup = publish;
  }
  bool reproducesOriginal();
  PresentationSource* publishRecord();
  const HeaderSample* savedHeader() const { return original ? &original->status : nullptr; }
  bool prepareOption(const Popup& popup);
  bool prepareMessages(const Popup* messages, unsigned length, bool immediate = false, uint8_t* sharedStrip = nullptr);
  const uint8_t* preparedBand(int first, int rows) { return paintRows(strip(), first, rows) ? strip() : nullptr; }
  bool deferBaseline(HalDisplay::DeferredBaseline*);
  bool prepareReaderDialog(const OptionPopup& popup);
  bool prepareSavedReaderDialog(const SavedOptionDialog& popup, int selection);
  void accountUnderlay(size_t bytes) { underlayPlanBytes = bytes < 24 * 1024 ? bytes : 24 * 1024; }
  size_t planBytes() const;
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
    virtual void commit(HeaderSample*) = 0;
    virtual void paint(const XpGlyphTarget&) const = 0;

   private:
    friend class ListBandPresentation;
    unsigned index = 0;
    std::unique_ptr<StatusLayer> next;
  };
  void status(std::unique_ptr<StatusLayer> layer);
#ifndef XP_HOME_BAND_TEST
  bool statusPreview(const XpUiCommand&, XpUiRect, int captionPadding, StatusPreviewSample* capture = nullptr);
#endif
  bool screenHeader(const XpUiCommand&, XpUiRect, const char* title, const char* trailing, bool back,
                    const freeink::Icon* actionIcon = nullptr, const HeaderSample* frozen = nullptr);
  bool captureHeader(freeink::ui::HeaderProps& props, freeink::ui::Rect bounds, Paint paint, void* owner,
                     const XpUiCommand& command, XpUiRect clip, Release release = nullptr);
  bool pageFontPixels(int font, const char* text, uint8_t styles);
  bool text(const XpUiCommand& command, XpUiRect clip, const char* value);
  bool borrow(Paint paint, void* owner, const XpUiCommand& command, XpUiRect clip, Release release = nullptr);
  bool paintRows(uint8_t* dest, int first, int rows);
  bool install(bool replacePendingBaseline = false);
  bool chooseHeaderVariant(unsigned index, int left, int right);
  unsigned bands() const { return calls; }

 private:
  friend struct ReaderActionPresentation;
  struct Pending;
  struct Patch;
  struct Mask;
  struct Leaf;
  struct Frozen;
  GfxRenderer& renderer;
  XpUiScene scene;
  std::unique_ptr<XpUiCommand[]> ownedCommands;
  XpGlyphTarget target{};
  XpDisplayHomeSource homeSource{};
  XpUiPaint resources{};
  Pending* pending = nullptr;
  std::unique_ptr<Pending[]> commands;
  std::unique_ptr<Leaf[]> leaves;
  std::unique_ptr<uint8_t[]> scratch;
  uint8_t* borrowedStrip = nullptr;
  uint8_t* strip() const { return borrowedStrip ? borrowedStrip : scratch.get(); }
  std::unique_ptr<uint8_t[]> second;
  uint16_t count = 0, completedRows = 0;  // Scene count and native panel height are uint16_t.
  unsigned cursor = 0, calls = 0;
  std::unique_ptr<StatusLayer> statusLayers;
  Leaf* variant = nullptr;
  bool captureLiveHeader(freeink::ui::HeaderProps&, freeink::ui::Rect, Paint, void*, const XpUiCommand&, XpUiRect,
                         bool retained);
  bool headerVariant(int left, int right);
  Leaf& leafAt(unsigned index);
  static void applyMask(const Mask& leaf, const XpGlyphTarget* target);
  uint32_t fontGeneration = 0;
  bool complete = false, installed = false;
  bool loadKerning = false;
  XpUiPaint services();
  void paintLeaf(const Leaf&, const XpGlyphTarget*, const XpUiCommand*, XpUiRect);
  const bool invert;
  bool wireInverted = false;
#ifndef XP_HOME_BAND_TEST
  void setWindow(WindowScreen screen, void* history, const XpUiPlan* plan, uint32_t underlay = 0);
  uint8_t planCapacity = 0;
  const DetachedRows* detachedUnderlay = nullptr;
  Raster raster = nullptr;
  void* rasterOwner = nullptr;
  Release releaseRaster = nullptr;
  Receipt* recording = nullptr;
  const Receipt* original = nullptr;
  bool publishPopup = true;
  bool popupsDeferred = false;
  uint16_t underlayPlanBytes = 0;
  struct DropPlan {
    void operator()(XpUiPlan* plan) const { xp_ui_plan_drop(plan); }
  };
  using OwnedPlan = std::unique_ptr<XpUiPlan, DropPlan>;
  OwnedPlan listPlan;
  bool preferListPlan = true, preparingList = false, hasActionUnderlay = false;
  bool nativePageRefused = false;
  bool recordList(Freeze freeze, void* owner);
  std::unique_ptr<OwnedPlan[]> popupPlans;
  unsigned popupCount = 0;
  const Popup* immediateMessages = nullptr;
  void paintImmediateMessages(const XpGlyphTarget& band);
  bool reservePopupPlans(unsigned length);
  bool recordPopups(const Popup* popups, unsigned length, unsigned index);
  std::unique_ptr<Leaf[]> popupMasks;
  bool captureFlashMessage(Mask& mask, const char* message, const Rect& bounds);
  bool capturePackedPopup(Mask& mask, const Popup& popup, const Rect& bounds, uint8_t* strip, bool ownStrip);
  bool captureLegacyPopup(const Popup& popup, unsigned index, uint8_t* sharedStrip);
  bool capturePopup(const Popup& popup, unsigned index, uint8_t* sharedStrip = nullptr, const Popup* first = nullptr);
  bool restorePopups();
  bool submitPopup(const PopupRequest& request);
  bool checkPixels(uint32_t expected);
  bool operationSignature(uint32_t& value) const;
  // Popup count of the last checkPixels() that painted and matched every band; UINT_MAX if none.
  unsigned checkedPopups = UINT_MAX;
#endif
  static uint8_t valid(void*, uint32_t, uint32_t);
  static void resource(void*, const XpGlyphTarget*, const XpUiCommand*, XpUiRect);
  static uint32_t feed(void*, uint8_t*, uint16_t, uint16_t);
};
#endif
