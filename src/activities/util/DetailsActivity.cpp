#include "DetailsActivity.h"

#include <Epub/converters/ImageDecoderFactory.h>
#include <FontCacheManager.h>
#include <I18n.h>

#include <algorithm>
#include <optional>

#include "CrossPointSettings.h"
#include "activities/reader/DefinitionPayload.h"
#include "components/UITheme.h"
#include "util/DictHtmlPages.h"
#include "util/HtmlToPlainText.h"
namespace {
constexpr char DETAILS_HEADING_MARKER = '\x01';
}
DetailsActivity::DetailsActivity(GfxRenderer& renderer, MappedInputManager& input, DetailsSpec spec)
    : UtilityActivity("Details", renderer, input, XP_UI_UTILITY_DETAILS, 23, 2), spec(std::move(spec)) {}
void DetailsActivity::onEnter() {
  ActivityResult cancelled;
  cancelled.isCancelled = true;
  setResult(std::move(cancelled));
  UtilityActivity::onEnter();
}
bool DetailsActivity::needsLayout() const {
  return spec.descriptionHtml && descriptionRect.w > 0 && descriptionRect.h > 0 &&
         (pages.empty() || laidOutRect.w != descriptionRect.w || laidOutRect.h != descriptionRect.h);
}
void DetailsActivity::layoutDescription() {
  pages.clear();
  laidOutRect = descriptionRect;
  if (!buildDictionaryHtmlPages(renderer, spec.description, descriptionRect.w, descriptionRect.h, pages) ||
      pages.empty()) {
    LOG_INF("DETAILS", "Styled description unavailable; using plain text");
    pages.clear();
    spec.description = htmlToPlainText(spec.description, DETAILS_HEADING_MARKER);
    std::replace(spec.description.begin(), spec.description.end(), '\n', ' ');
    std::replace(spec.description.begin(), spec.description.end(), DETAILS_HEADING_MARKER, ' ');
    spec.descriptionHtml = false;
    return;
  }
  pages.resize(1);
}
void DetailsActivity::loop() {
  if (rustSceneRejected() && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    consumeRejectedInput();
    return;
  }
  bool layout;
  {
    ModelLock lock(*this);
    layout = layoutPending;
  }
  if (layout) {
    {
      RenderLock lock;
      layoutDescription();
      ModelLock model(*this);
      layoutPending = false;
    }
    requestUpdate();
    return;
  }
  UtilityActivity::loop();
}
void DetailsActivity::render(RenderLock&&) {
  XpUiScene scene{};
  if (!buildRustScene(scene)) {
    rejectRustScene();
    LOG_ERR("RUI", "Cannot build details scene");
    return;
  }
  descriptionRect = buildingFeedback.description;
  const bool pending = needsLayout();
  {
    ModelLock lock(*this);
    layoutPending = pending;
  }
  if (pending) return;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  if (display.getController() == HalDisplay::Controller::UC8253 && tryDetailsBands(scene)) return;
#endif
  paintRustScene(scene);
}
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
namespace {
struct DetailsCover {
  std::unique_ptr<uint8_t[]> pixels;
  int left, top, rows, bytesPerRow;

  // Decode once against the same absolute panel coordinates used by the ditherer.
  bool prepare(GfxRenderer& renderer, const std::string& path, XpUiRect rect) {
    if (rect.w <= 0 || rect.w > 128 || rect.h <= 0 || rect.h > 192) return false;
    int x0, y0, x1, y1;
    if (!renderer.physicalBounds(rect, x0, y0, x1, y1)) return false;
    left = x0 / 8;
    top = y0;
    rows = y1 - y0 + 1;
    bytesPerRow = x1 / 8 - left + 1;
    const int stride = renderer.getDisplayWidthBytes();
    auto crop = makeUniqueNoThrow<uint8_t[]>(rows * stride);
    pixels = makeUniqueNoThrow<uint8_t[]>(rows * bytesPerRow);
    if (!pixels || !crop) return false;
    memset(crop.get(), 0xff, rows * stride);
    if (auto* decoder = ImageDecoderFactory::getDecoder(path)) {
      RenderConfig cfg{rect.x, rect.y, rect.w, rect.h};
      renderer.beginStripTarget(crop.get(), top, rows);
      const bool decoded = decoder->decodeToFramebuffer(path, renderer, cfg);
      renderer.endStripTarget();
      if (!decoded) return false;
    }
    for (int i = 0; i < rows; ++i) memcpy(pixels.get() + i * bytesPerRow, crop.get() + i * stride + left, bytesPerRow);
    return true;
  }

  static void paint(void* p, const XpGlyphTarget* t, const XpUiCommand*, XpUiRect) {
    const auto& cover = *static_cast<const DetailsCover*>(p);
    const int start = std::max<int>(cover.top, t->originY);
    const int end = std::min<int>(cover.top + cover.rows, t->originY + t->rows);
    for (int y = start; y < end; ++y) {
      auto* dst = t->buffer + (y - t->originY) * t->stride + cover.left;
      const auto* src = cover.pixels.get() + (y - cover.top) * cover.bytesPerRow;
      // The details scene clears the hero to white directly before this cover.
      for (int x = 0; x < cover.bytesPerRow; ++x) dst[x] &= src[x];
    }
  }
};
}  // namespace

[[gnu::noinline]] bool DetailsActivity::tryDetailsBands(const XpUiScene& scene) {
  // The source detaches before the scope releases its font generation.
  std::optional<FontCacheManager::PrewarmScope> scope;
  auto frame = makeUniqueNoThrow<ListBandPresentation>(renderer, scene);
  if (!frame || !frame->collect(rustResources())) return false;
  struct Capture {
    DetailsActivity& owner;
    std::unique_ptr<DetailsCover> cover;
    int font;
    bool painted = true;
  } capture{*this, nullptr, 0};
  if (const auto* c = frame->collectedResource(Cover); c && !spec.coverPath.empty()) {
    capture.cover = makeUniqueNoThrow<DetailsCover>();
    if (!capture.cover || !capture.cover->prepare(renderer, spec.coverPath, c->rect)) return false;
  }
  if (const auto* c = frame->collectedResource(Html); c && !pages.empty()) {
    for (size_t i = 0; i < pages[0]->elementCount(); ++i)
      if (pages[0]->element(i).getTag() == TAG_PageImage) return false;
    capture.font = SETTINGS.getReaderFontId();
    auto* cache = renderer.getFontCacheManager();
    if (!cache) return false;
    scope.emplace(*cache);
    // Scanning can emit page decorations. Give it a disposable row.
    auto row = makeUniqueNoThrow<uint8_t[]>(renderer.getDisplayWidthBytes());
    if (!row) return false;
    memset(row.get(), 0xff, renderer.getDisplayWidthBytes());
    renderer.beginStripTarget(row.get(), 0, 1);
    const bool scanned = pages[0]->render(renderer, capture.font, c->rect.x, c->rect.y);
    renderer.endStripTarget();
    if (!scanned) return false;
    scope->endScanAndPrewarm();
  }
  const auto freeze = [](void* raw, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip) {
    auto& capture = *static_cast<Capture*>(raw);
    auto& self = capture.owner;
    switch (c.resource) {
      case Header:
        return frame.screenHeader(c, clip, self.spec.header.c_str(), nullptr, true);
      case Cover:
        if (capture.cover) {
          frame.borrow(DetailsCover::paint, capture.cover.release(),
                       [](void* p) { delete static_cast<DetailsCover*>(p); });
          return true;
        }
        return frame.stamp(ListBandPresentation::Ink::Both, self.rustResources().resource, &self, c, clip);
      case Html:
        if (self.pages.empty()) return true;
        return frame.stamp(
                   ListBandPresentation::Ink::Both,
                   [](void* p, const XpGlyphTarget*, const XpUiCommand* c, XpUiRect clip) {
                     auto& ctx = *static_cast<Capture*>(p);
                     ctx.owner.renderer.setClipRect(clip.x, clip.y, clip.w, clip.h);
                     ctx.painted &= ctx.owner.pages[0]->render(ctx.owner.renderer, ctx.font, c->rect.x, c->rect.y);
                   },
                   raw, c, clip) &&
               capture.painted;
      case Footer:
        return frame.stamp(ListBandPresentation::Ink::Both, self.rustResources().resource, &self, c, clip, true);
      default:
        return frame.text(c, clip, self.utilityText(c.resource));
    }
  };
  if (!frame->freezeResources(freeze, &capture)) return false;
  if (!frame->install()) return false;
  finishPaintedScene(scene, true);
  LOG_INF("FBF", "%s bands=%u", name.c_str(), frame->bands());
  return true;
}
#endif

const char* DetailsActivity::utilityText(const uint32_t h) const {
  switch (h) {
    case Title:
      return spec.title.c_str();
    case Body:
      return spec.header.c_str();
    case Author:
      return spec.author.c_str();
    case Source:
      return spec.source.c_str();
    case Metadata:
      return spec.metadata.c_str();
    case Status:
      return spec.status.c_str();
    case Copies:
      return spec.copies.c_str();
    case Holds:
      return spec.holds.c_str();
    case DescriptionHeading:
      return spec.descriptionHeading.c_str();
    case Description:
      return spec.description.c_str();
    case ActionLabel:
      return spec.actionLabel.c_str();
    default:
      return UtilityActivity::utilityText(h);
  }
}
void DetailsActivity::utilityLayout(XpUiUtilityLayout& l) const {
  l.show_cover = spec.showCover;
  l.html_description = spec.descriptionHtml;
}
void DetailsActivity::utilityHints() const {
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), spec.actionLabel.c_str(), "",
                                            spec.description.empty() ? "" : tr(STR_DETAILS));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
bool DetailsActivity::utilityResourceValid(const uint32_t h) const {
  return h == Cover || h == Html || UtilityActivity::utilityResourceValid(h);
}
void DetailsActivity::utilityResource(const XpUiCommand& c) {
  const Rect r{c.rect.x, c.rect.y, c.rect.w, c.rect.h};
  switch (c.resource) {
    case Header:
      GUI.drawHeader(renderer, r, spec.header.c_str(), nullptr);
      break;
    case Cover:
      if (spec.coverPath.empty())
        GUI.drawCoverPlaceholder(renderer, r);
      else if (auto* decoder = ImageDecoderFactory::getDecoder(spec.coverPath)) {
        RenderConfig cfg{r.x, r.y, r.width, r.height};
        decoder->decodeToFramebuffer(spec.coverPath, renderer, cfg);
      }
      break;
    case Html:
      if (!pages.empty()) {
        auto scope = renderer.getFontCacheManager()->createPrewarmScope();
        pages[0]->render(renderer, SETTINGS.getReaderFontId(), r.x, r.y);
        scope.endScanAndPrewarm();
        pages[0]->render(renderer, SETTINGS.getReaderFontId(), r.x, r.y);
      }
      break;
    default:
      UtilityActivity::utilityResource(c);
      break;
  }
}
void DetailsActivity::applyUtilityEffect(const XpUiUtilityEffect& e) {
  if (e.navigation.kind == XP_UI_ACTIVATE && e.navigation.value == 2) {
    if (spec.description.empty()) return;
    XpDefinitionNativeTransfer transfer{};
    transfer.title = &spec.title;
    transfer.text.copy = &spec.description;
    transfer.kind = XpDefinitionNativeTransfer::TextKind::Copy;
    transfer.html = spec.descriptionHtml;
    if (!xp_app_definition_open_native(&transfer)) {
      LOG_ERR("DETAILS", "OOM: description viewer");
      return;
    }
    resultHandler = nullptr;
  } else
    UtilityActivity::applyUtilityEffect(e);
}
