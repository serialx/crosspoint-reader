#include "OptionPopup.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
#include <Memory.h>
#include <PresentationSource.h>

#include <cstring>

extern MappedInputManager mappedInputManager;

static void paintOptionHints(GfxRenderer& renderer) {
  const auto labels = mappedInputManager.mapLabels(tr(STR_BACK), tr(STR_SELECT), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

void OptionPopup::paintFrozen(GfxRenderer& renderer, int selection) const {
  paintOptionHints(renderer);
  paintDialog<true>(renderer, selection);
}

std::unique_ptr<SavedOptionDialog> SavedOptionDialog::capture(const OptionPopup& popup) {
  auto copy = makeUniqueNoThrow<SavedOptionDialog>();
  if (!copy) return {};
  copy->count = std::min<size_t>(popup.optionCount(), OptionPopup::MAX_OPTIONS);
  copy->texts[0] = popup.caption();
  copy->texts[1] = popup.subject();
  copy->texts[2] = popup.body();
  for (unsigned i = 0; i < copy->count; ++i) copy->texts[3 + i] = popup.optionLabel(i);
  size_t bytes = 0;
  for (const auto* s : copy->texts)
    if (s) bytes += strlen(s) + 1;
  copy->storage = makeUniqueNoThrow<char[]>(bytes);
  if (!copy->storage) return {};
  char* at = copy->storage.get();
  for (auto& s : copy->texts) {
    if (!s) continue;
    const size_t n = strlen(s) + 1;
    memcpy(at, s, n);
    s = at;
    at += n;
  }
  return copy;
}

void SavedOptionDialog::paint(GfxRenderer& renderer, int selection, bool hints) const {
  if (hints) paintOptionHints(renderer);
  freeink::ui::InteractionBuffer<1> hits;
  OptionPopup::paintContent<true>(renderer, selection, *this, hits, nullptr);
}

bool OptionPopup::processListRender(GfxRenderer& renderer, const MappedInputManager& input, const void* list) const {
  if (!active.load()) return false;
  const auto* source = renderer.presentationSource();
  if (source && source->owner == list) {
    const Rect bounds{};
    struct Update {
      PopupRequest request;
      bool drawn = false;
    } update{{nullptr, bounds, selectedIndex.load(), [](const GfxRenderer& target) { target.displayBuffer(); }, this}};
    source->withPresentationRows(
        [](void* p, PresentationRows& rows) {
          auto& update = *static_cast<Update*>(p);
          update.drawn = rows.popup && rows.popup(rows.owner, update.request);
        },
        &update);
    if (update.drawn) return true;
  }
  return processRender(renderer, input);
}
#endif
