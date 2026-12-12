#include "NavigationList.h"

#include <Memory.h>

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
NavigationList::NavigationList(GfxRenderer& renderer, const ListBandPresentation::Receipt& receipt)
    : renderer(renderer), receipt(receipt), orientation(renderer.getOrientation()) {
  this->receipt.source = {};
}

bool NavigationList::ownOptions() {
  using Kind = ListBandPresentation::Popup::Kind;
  for (unsigned i = 0; i < std::size(receipt.popups); ++i) {
    auto& p = receipt.popups[i];
    if (p.kind == Kind::Options) {
      options[i] = SavedOptionDialog::capture(*p.options);
      if (!options[i]) return false;
      p.kind = Kind::SavedOptions;
      p.saved = options[i].get();
    } else if (p.kind != Kind::Empty && p.kind != Kind::Message) {
      return false;
    }
  }
  return true;
}

void NavigationList::handoff(GfxRenderer& renderer, NavigationList* next) {
  if (next && !next->ownOptions()) {
    next->release();
    next = nullptr;
  }
  renderer.handoffPresentation(next);
}

bool NavigationList::freeze(const XpUiScene& scene, const XpUiPaint& paint, ListBandPresentation::Freeze freezeResource,
                            DetachedRows& rows) {
  if (scene.command_count != receipt.commands) return false;
  auto frame = makeUniqueNoThrow<ListBandPresentation>(renderer, scene);
  if (!frame || (!receipt.planned && !frame->ownScene())) return false;
  frame->replay(receipt);
  return frame->prepare(paint, freezeResource, true) && frame->reproducesOriginal() &&
         ListBandPresentation::deliver(std::move(frame), nullptr, nullptr, &rows);
}

bool NavigationList::rows(Use use, void* context, DetachedRows* detached, bool) {
  DetachedRows frozen;
  const auto current = renderer.getOrientation();
  renderer.setOrientation(orientation);
  const bool ready = rebuild(frozen);
  renderer.setOrientation(current);
  if (ready) PresentationSource::deliver(frozen, use, context, detached);
  return ready;
}
#endif
