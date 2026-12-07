#pragma once

#include <GfxRenderer.h>

#if (FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3) || defined(XP_HOME_BAND_TEST)
#include <xp_display.h>

#include <memory>
#ifndef XP_HOME_BAND_TEST
#include "MappedInputManager.h"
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
class ListBandPresentation {
 public:
  using Paint = void (*)(void*, const XpGlyphTarget*, const XpUiCommand*, XpUiRect);
  enum class Ink { Black, White, Both };
  using Release = void (*)(void*);
  using Freeze = bool (*)(void*, ListBandPresentation&, const XpUiCommand&, XpUiRect);

  ListBandPresentation(GfxRenderer& renderer, const XpUiScene& scene);
  ~ListBandPresentation();
  ListBandPresentation(const ListBandPresentation&) = delete;
  ListBandPresentation& operator=(const ListBandPresentation&) = delete;
  bool prepare(XpUiPaint source, Freeze freeze);
  bool collect(XpUiPaint source);
  const XpUiCommand* collectedResource(uint32_t handle) const;
  bool freezeResources(Freeze freeze, void* owner, bool* missingSdPixels = nullptr);
  bool stamp(Ink ink, Paint paint, void* owner, const XpUiCommand& command, XpUiRect clip, bool prepareText = false,
             Release release = nullptr, bool retained = false);
#ifndef XP_HOME_BAND_TEST
  bool footer(const XpUiCommand& command, XpUiRect clip, MappedInputManager::Labels labels);
#endif
  class StatusLayer {
   public:
    virtual ~StatusLayer() = default;
    virtual void commit(HeaderSample* observed) = 0;
    virtual void paint(const XpGlyphTarget&) const = 0;

   private:
    friend class ListBandPresentation;
    unsigned index = 0;
    std::unique_ptr<StatusLayer> next;
  };
  void status(std::unique_ptr<StatusLayer> layer);
#ifndef XP_HOME_BAND_TEST
  bool statusPreview(const XpUiCommand&, XpUiRect, int captionPadding);
#endif
  bool screenHeader(const XpUiCommand&, XpUiRect, const char* title, const char* trailing, bool back,
                    const freeink::Icon* actionIcon = nullptr, const HeaderSample* frozen = nullptr);
  bool captureHeader(freeink::ui::HeaderProps& props, freeink::ui::Rect bounds, Paint paint, void* owner,
                     const XpUiCommand& command, XpUiRect clip, Release release = nullptr);
  bool pageFontPixels(int font, const char* text, uint8_t styles);
  bool text(const XpUiCommand& command, XpUiRect clip, const char* value);
  void borrow(Paint paint, void* owner, Release release = nullptr);
  bool paintRows(uint8_t* dest, int first, int rows);
  bool install(HeaderSample* observed = nullptr);
  bool chooseHeaderVariant(unsigned index, int left, int right);
  unsigned bands() const { return calls; }

 private:
  struct Pending;
  struct Patch;
  struct Leaf;
  GfxRenderer& renderer;
  const XpUiScene& scene;
  XpGlyphTarget target{};
  XpDisplaySource source{};
  XpUiPaint resources{};
  Pending* pending = nullptr;
  std::unique_ptr<Pending[]> commands;
  std::unique_ptr<Leaf[]> leaves;
  std::unique_ptr<uint8_t[]> scratch;
  std::unique_ptr<uint8_t[]> second;
  unsigned count = 0, cursor = 0, calls = 0;
  unsigned mirrored = 0;
  std::unique_ptr<StatusLayer> statusLayers;
  Leaf* variant = nullptr;
  bool headerVariant(int left, int right);
  uint32_t fontGeneration = 0;
  bool complete = false, installed = false;
  bool loadKerning = false;
  XpUiPaint services();
  void paintLeaf(const Leaf&, const XpGlyphTarget*, const XpUiCommand*, XpUiRect);
  static uint8_t valid(void*, uint32_t, uint32_t);
  static void resource(void*, const XpGlyphTarget*, const XpUiCommand*, XpUiRect);
  static uint32_t feed(void*, uint8_t*, uint16_t, uint16_t);
};
#endif
