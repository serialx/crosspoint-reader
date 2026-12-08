#include <GfxRenderer.h>

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <Memory.h>

#include "WifiPresentation.h"
#include "activities/network/NetworkUiBinding.h"

extern GfxRenderer renderer;
extern MappedInputManager mappedInputManager;

namespace {
static_assert(sizeof(WifiPresentation) <= 108);  // Rust's retired wifi_view::Hits.
static_assert(alignof(WifiPresentation) <= 4);

struct Labels {
  void* owner;
  const WifiPresentation& shown;
};
bool stampWifi(GfxRenderer& renderer, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip,
               const SleepListLeaf& leaf) {
  struct Widget {
    GfxRenderer& renderer;
    networkui::Resource resource;
  } widget{renderer, {static_cast<networkui::Kind>(leaf.iconId), {leaf.labels[0], leaf.labels[1]}}};
  char lines[2][64];
  if (widget.resource.kind == networkui::Kind::FlowText) {
    widget.resource.labels[1] = lines[0];
    widget.resource.labels[2] = lines[1];
  }
  return frame.stamp(
      ListBandPresentation::Ink::Both,
      [](void* p, const XpGlyphTarget*, const XpUiCommand* c, XpUiRect clip) {
        auto& w = *static_cast<Widget*>(p);
        networkui::paint(w.renderer, mappedInputManager, *c, clip, w.resource);
      },
      &widget, c, clip, true);
}
bool describe(void* raw, const XpUiCommand& c, SleepListLeaf& leaf) {
  auto& labels = *static_cast<Labels*>(raw);
  XpWifiPaintData data{};
  if (!xp_wifi_presented_labels(labels.owner, &c, &labels.shown.text, &data)) return false;
  leaf.labels[0] = data.labels[0];
  switch (data.kind) {
    case XP_WIFI_DRAW_HEADER:
      leaf.kind = SleepListLeaf::Kind::Header;
      leaf.labels[1] = data.labels[1];
      leaf.back = true;
      break;
    case XP_WIFI_DRAW_FOOTER: {
      leaf.kind = SleepListLeaf::Kind::Footer;
      const auto mapped = mappedInputManager.mapLabels(data.labels[0], data.labels[1], data.labels[2], data.labels[3]);
      leaf.labels[0] = mapped.btn1;
      leaf.labels[1] = mapped.btn2;
      leaf.labels[2] = mapped.btn3;
      leaf.labels[3] = mapped.btn4;
      break;
    }
    default:
      leaf.kind = SleepListLeaf::Kind::Custom;
      leaf.iconId = static_cast<uint32_t>(networkui::wifiKind(data.kind));
      leaf.custom = stampWifi;
      if (data.kind == XP_WIFI_DRAW_SUBHEADER) leaf.labels[1] = data.labels[1];
      break;
  }
  return true;
}
}  // namespace

extern "C" void xp_native_wifi_forget(const void* slot) {
  renderer.forgetPresentation(static_cast<const PresentationSource*>(slot));
}

bool WifiPresentation::replay(void* owner, PresentationSource::Use use, void* context, DetachedRows* rows,
                              bool repeat) {
  const auto* source = renderer.presentationSource();
  if (!source || source->owner != owner || source->replay != replay) return false;
  const auto& shown = *reinterpret_cast<const WifiPresentation*>(source);
  const XpUiScene scene{
      xp_wifi_presented_commands(owner), nullptr, nullptr, 1, shown.receipt.commands, 0, 0, XP_UI_NONE, 0};
  Labels labels{owner, shown};
  if (repeat && rows) return captureNetworkSleepList(renderer, scene, shown.receipt, &labels, describe, *rows);
  auto frame = makeUniqueNoThrow<ListBandPresentation>(renderer, scene);
  if (!frame || (rows && !frame->ownScene())) return false;
  frame->replay(shown.receipt);
  const XpUiPaint bindings{&labels, nullptr, nullptr, [](void*, uint32_t, uint32_t gen) -> uint8_t { return gen == 1; },
                           nullptr};
  if (!frame->prepare(
          bindings,
          [](void* p, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip) {
            SleepListLeaf leaf;
            return describe(p, c, leaf) && freezeListLeaf(renderer, frame, c, clip, leaf);
          },
          true) ||
      !frame->reproducesOriginal())
    return false;
  return ListBandPresentation::deliver(std::move(frame), use, context, rows);
}
#endif
