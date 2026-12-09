#include "DictionaryPresentation.h"

#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3 && !XP_STRIP_RENDER && !defined(XP_APP_TEST)
#include <GfxRenderer.h>

#include "components/OptionPopup.h"
#include "components/ReaderActionPresentation.h"
#include "components/ResidentImageFrame.h"

extern GfxRenderer renderer;
extern "C" {
const uint8_t* xp_dictionary_rows_band(DictionaryRows*, int first, int rows);
void xp_dictionary_rows_drop(DictionaryRows*);
bool xp_dictionary_rows_prepare(DictionaryRows*, const XpAppText*);
void xp_dictionary_rows_release_pixels(DictionaryRows*);
}

namespace {
struct DialogRows {
  DetachedRows page;
  std::unique_ptr<ListBandPresentation> frame;
  std::unique_ptr<SavedOptionDialog> saved;
  int selection;
  GfxRenderer::Orientation orientation;

  bool prepare(const OptionPopup* live) {
    if (frame) return true;
    if (!page.prepare()) return false;
    auto mask = makeUniqueNoThrow<ListBandPresentation>(renderer, XpUiScene{});
    if (!mask) return false;
    ListBandPresentation::Popup option{};
    option.value = selection;
    if (live) {
      option.kind = ListBandPresentation::Popup::Kind::Options;
      option.options = live;
    } else {
      option.kind = ListBandPresentation::Popup::Kind::SavedOptions;
      option.saved = saved.get();
    }
    auto paint = [](void* p, const XpGlyphTarget& target) {
      const auto* band = static_cast<DetachedRows*>(p)->band(target.originY, target.rows);
      if (!band) return false;
      memcpy(target.buffer, band, target.bufferLen);
      return true;
    };
    const auto previous = renderer.getOrientation();
    renderer.setOrientation(orientation);
    const bool ready = mask->prepareRaster(paint, &page, nullptr) && mask->prepareOption(option);
    renderer.setOrientation(previous);
    if (ready) frame = std::move(mask);
    return ready;
  }

  static bool wrap(DetachedRows& page, const OptionPopup& options, int selection, bool repeat) {
    auto dialog = makeUniqueNoThrow<DialogRows>();
    if (!dialog) return false;
    dialog->selection = selection;
    dialog->orientation = renderer.getOrientation();
    dialog->page.swap(page);
    if (repeat) {
      dialog->saved = SavedOptionDialog::capture(options);
      if (!dialog->saved) return false;
    }
    if (!dialog->prepare(&options)) return false;
    static constexpr DetachedRows::Operations once{
        [](void* p, int y, int n) { return static_cast<DialogRows*>(p)->frame->preparedBand(y, n); },
        [](void* p) { delete static_cast<DialogRows*>(p); }};
    static constexpr DetachedRows::Operations twice{
        once.band, once.release, [](void* p) { return static_cast<DialogRows*>(p)->prepare(nullptr); },
        [](void* p) {
          auto& self = *static_cast<DialogRows*>(p);
          self.frame.reset();
          self.page.releasePixels();
        }};
    page.adopt(dialog.release(), repeat ? twice : once);
    return true;
  }
};

struct Publication {
  const void* owner;
  CaptureDictionary capture;
  DictionarySample sample;
  ReaderActionLabels labels;
  const OptionPopup* options = nullptr;
  int selection = 0;

  static bool capturePage(void* p, PresentationSource::Use use, void* context, DetachedRows* detached, bool repeat) {
    auto& self = *static_cast<Publication*>(p);
    XpAppText firstPage{};
    auto* page = self.capture(self.owner, &self.sample, repeat, &firstPage);
    if (!page) return false;
    static constexpr DetachedRows::Operations once{
        [](void* p, int y, int rows) { return xp_dictionary_rows_band(static_cast<DictionaryRows*>(p), y, rows); },
        [](void* p) { xp_dictionary_rows_drop(static_cast<DictionaryRows*>(p)); }};
    static constexpr DetachedRows::Operations twice{
        once.band, once.release,
        [](void* p) { return xp_dictionary_rows_prepare(static_cast<DictionaryRows*>(p), nullptr); },
        [](void* p) { xp_dictionary_rows_release_pixels(static_cast<DictionaryRows*>(p)); }};
    DetachedRows captured;
    captured.adopt(page, repeat ? twice : once);
    // The model and its packed page are still locked until the first preparation returns.
    if (!xp_dictionary_rows_prepare(page, &firstPage)) return false;
    if (self.options && !DialogRows::wrap(captured, *self.options, self.selection, repeat)) return false;
    PresentationSource::deliver(captured, use, context, detached);
    return true;
  }

  static bool replay(void* p, PresentationSource::Use use, void* context, DetachedRows* detached, bool repeat) {
    auto remember = [](void* p, const ReaderActionLabels& labels) {
      static_cast<Publication*>(p)->labels = labels;
      return true;
    };
    return ReaderActionPresentation::replay(renderer, {p, replay}, capturePage, static_cast<Publication*>(p)->labels,
                                            remember, use, context, detached, repeat);
  }
};
static_assert(sizeof(Publication) <= 2 * sizeof(XpUiCommand));
static_assert(alignof(Publication) <= alignof(XpUiCommand));
Publication* current() {
  const auto* source = renderer.presentationSource();
  if (!source || (source->replay != Publication::capturePage && source->replay != Publication::replay)) return nullptr;
  return static_cast<Publication*>(source->owner);
}
}  // namespace

void forgetDictionaryOptions(const OptionPopup& options) {
  if (auto* page = current(); page && page->options == &options) renderer.forgetDirectPresentation(page);
}

bool presentDictionaryOptions(const OptionPopup& options) {
  auto* page = current();
  if (!page || renderer.displayedSource() != renderer.presentationSource()) return false;
  const auto replay = renderer.displayedSource()->replay;
  const auto* prior = page->options;
  const int previous = page->selection;
  page->options = &options;
  page->selection = options.currentSelection();
  DetachedRows rows;
  if (!page->labels.messages[0] && Publication::capturePage(page, nullptr, nullptr, &rows, false)) {
    ResidentImageFrame frame(
        renderer,
        [](void* p, const XpGlyphTarget& band, uint8_t) {
          const auto* data = static_cast<DetachedRows*>(p)->band(band.originY, band.rows);
          if (!data) return false;
          memcpy(band.buffer, data, band.bufferLen);
          return true;
        },
        &rows);
    if (frame.install(0, display.isInverted())) {
      options.publishGeometry();
      renderer.displayBuffer();
      renderer.publishPresentation(page, replay);
      return true;
    }
  }
  page->options = prior;
  page->selection = previous;
  return false;
}

// The completed child's command slots are idle until its next render under the lock.
extern "C" void xp_native_dictionary_publish(void* storage, const void* owner, CaptureDictionary capture,
                                             const DictionarySample* sample, bool inlineActions) {
  auto* publication = new (storage) Publication{owner, capture, sample ? *sample : DictionarySample{}, {}};
  // The transient lookup notice uses inline actions. Other pages share the common popup owner.
  renderer.publishPresentation(publication, inlineActions ? Publication::replay : Publication::capturePage);
}
#endif
