#include "DetailsActivity.h"

#include <Epub/converters/ImageDecoderFactory.h>
#include <FontCacheManager.h>
#include <HalStorage.h>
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
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  forgetListPresentation();
#endif
  XpUiScene scene{};
  if (!buildRustScene(scene)) {
    rejectRustScene();
    LOG_ERR("RUI", "Cannot build details scene");
    return;
  }
  descriptionRect.w = buildingFeedback.description.w;
  descriptionRect.h = buildingFeedback.description.h;
  const bool pending = needsLayout();
  {
    ModelLock lock(*this);
    layoutPending = pending;
  }
  if (pending) return;
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
  if (display.usesBandPath() && tryDetailsBands(scene)) return;
#endif
  paintRustScene(scene);
}
#if FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3
namespace {
bool preparePageFonts(GfxRenderer& renderer, const Page& page, int font, XpUiRect rect,
                      std::optional<FontCacheManager::PrewarmScope>& scope) {
  auto* cache = renderer.getFontCacheManager();
  if (!cache || !page.canScanScreenText(renderer, font)) return false;
  scope.emplace(*cache);
  // Scanning can emit page decorations. Give it a disposable row before recording.
  auto row = makeUniqueNoThrow<uint8_t[]>(renderer.getDisplayWidthBytes());
  if (!row) return false;
  memset(row.get(), 0xff, renderer.getDisplayWidthBytes());
  renderer.beginStripTarget(row.get(), 0, 1);
  const bool scanned = page.render(renderer, font, rect.x, rect.y);
  renderer.endStripTarget();
  if (!scanned) return false;
  scope->endScanAndPrewarm();
  return true;
}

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
      GfxRenderer::PreparedPlane plane(renderer, crop.get(), top, rows, renderer.getRenderMode(),
                                       renderer.grayPlanesAreAbsolute());
      if (!decoder->decodeToFramebuffer(path, renderer, cfg)) return false;
    }
    for (int i = 0; i < rows; ++i) memcpy(pixels.get() + i * bytesPerRow, crop.get() + i * stride + left, bytesPerRow);
    return true;
  }

  bool record(XpUiPlan* plan) const {
    const XpUiRect bounds{static_cast<int16_t>(left * 8), static_cast<int16_t>(top),
                          static_cast<int16_t>(bytesPerRow * 8), static_cast<int16_t>(rows)};
    const XpPlanImage image{
        pixels.get(), bounds, static_cast<uint16_t>(bounds.w), static_cast<uint16_t>(bounds.h), 0, 0, 1};
    xp_ui_plan_image(plan, &image, {0, 0, residentpanel::width(), residentpanel::height()},
                     GfxRenderer::LandscapeCounterClockwise, false);
    return xp_ui_plan_ready(plan);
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

struct DetailsActivity::CoverLoan {
  DetachedRows rows;
  DetailsActivity* activity = nullptr;
  std::string pathToRemove;

  ~CoverLoan() {
    if (activity) activity->coverLoan = nullptr;
    if (!pathToRemove.empty() && Storage.exists(pathToRemove.c_str())) Storage.remove(pathToRemove.c_str());
  }

  static const DetachedRows::Operations ops;
};

const DetachedRows::Operations DetailsActivity::CoverLoan::ops{
    [](void* p, int y, int count) { return static_cast<CoverLoan*>(p)->rows.band(y, count); },
    [](void* p) { delete static_cast<CoverLoan*>(p); },
    [](void* p) { return static_cast<CoverLoan*>(p)->rows.prepare(); },
    [](void* p) { static_cast<CoverLoan*>(p)->rows.releasePixels(); }};

void DetailsActivity::onExit() {
  forgetListPresentation();
  if (coverLoan) {
    // Sleep now owns the existing file. The parent's ordinary cleanup sees an empty path.
    coverLoan->pathToRemove.swap(*temporaryCover);
    coverLoan->activity = nullptr;
    coverLoan = nullptr;
  }
  UtilityActivity::onExit();
}

bool DetailsActivity::describe(void* raw, const XpUiCommand& c, SleepListLeaf& leaf) {
  auto& self = *static_cast<DetailsActivity*>(raw);
  switch (c.resource) {
    case Header:
      leaf.kind = SleepListLeaf::Kind::Header;
      leaf.labels[0] = self.spec.header.c_str();
      leaf.back = true;
      return true;
    case Footer: {
      const auto hints = self.mappedInput.mapLabels(tr(STR_BACK), self.spec.actionLabel.c_str(), "",
                                                    self.spec.description.empty() ? "" : tr(STR_DETAILS));
      leaf.kind = SleepListLeaf::Kind::Footer;
      leaf.labels[0] = hints.btn1;
      leaf.labels[1] = hints.btn2;
      leaf.labels[2] = hints.btn3;
      leaf.labels[3] = hints.btn4;
      return true;
    }
    case Cover:
      leaf.kind = SleepListLeaf::Kind::Custom;
      leaf.labels[0] = self.spec.coverPath.c_str();
      if (*leaf.labels[0]) {
        leaf.kind = SleepListLeaf::Kind::Prepared;
        leaf.prepared = {[](GfxRenderer& renderer, const XpUiCommand& c, const SleepListLeaf& leaf) -> void* {
                           auto cover = makeUniqueNoThrow<DetailsCover>();
                           if (!cover || !cover->prepare(renderer, leaf.labels[0], c.rect)) return nullptr;
                           return cover.release();
                         },
                         [](void* cover) { delete static_cast<DetailsCover*>(cover); }, nullptr, 0, 0};
      }
      leaf.custom = [](GfxRenderer& renderer, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip,
                       const SleepListLeaf& leaf) {
        if (!*leaf.labels[0]) {
          return frame.stamp(
              ListBandPresentation::Ink::Both,
              [](void* raw, const XpGlyphTarget*, const XpUiCommand* c, XpUiRect) {
                GUI.drawCoverPlaceholder(*static_cast<GfxRenderer*>(raw),
                                         Rect{c->rect.x, c->rect.y, c->rect.w, c->rect.h});
              },
              &renderer, c, clip);
        }
        auto* cover = static_cast<DetailsCover*>(leaf.prepared.owner);
        if (!cover) return false;
        if (auto* plan = frame.recordingList()) return cover->record(plan);
        return frame.stamp(ListBandPresentation::Ink::Black, DetailsCover::paint, cover, c, clip);
      };
      return true;
    case Html: {
      if (self.pages.empty()) return false;
      const auto body = self.pages[0]->sourceBytes();
      leaf.kind = SleepListLeaf::Kind::PreparedBytes;
      leaf.labels[0] = reinterpret_cast<const char*>(body.data());
      using PageFonts = std::optional<FontCacheManager::PrewarmScope>;
      leaf.prepared = {[](GfxRenderer& renderer, const XpUiCommand& c, const SleepListLeaf& leaf) -> void* {
                         Page page(Page::Borrowed{}, reinterpret_cast<const uint8_t*>(leaf.labels[0]),
                                   leaf.prepared.size, leaf.prepared.visibleTextOffset);
                         auto fonts = makeUniqueNoThrow<PageFonts>();
                         if (!fonts || !preparePageFonts(renderer, page, c.font, c.rect, *fonts)) return nullptr;
                         return fonts.release();
                       },
                       [](void* fonts) { delete static_cast<PageFonts*>(fonts); }, nullptr, body.size(),
                       self.pages[0]->visibleTextOffset};
      leaf.custom = [](GfxRenderer& renderer, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip,
                       const SleepListLeaf& leaf) {
        if (frame.recordingList())
          return frame.nativePage({reinterpret_cast<const uint8_t*>(leaf.labels[0]), leaf.prepared.size}, c.font,
                                  c.rect.x, c.rect.y, clip);
        Page page(Page::Borrowed{}, reinterpret_cast<const uint8_t*>(leaf.labels[0]), leaf.prepared.size,
                  leaf.prepared.visibleTextOffset);
        struct Body {
          GfxRenderer& renderer;
          Page& page;
          bool ok = true;
        } body{renderer, page};
        return frame.stamp(
                   ListBandPresentation::Ink::Both,
                   [](void* raw, const XpGlyphTarget*, const XpUiCommand* c, XpUiRect clip) {
                     auto& body = *static_cast<Body*>(raw);
                     body.renderer.setClipRect(clip.x, clip.y, clip.w, clip.h);
                     body.ok &= body.page.render(body.renderer, c->font, c->rect.x, c->rect.y);
                   },
                   &body, c, clip) &&
               body.ok;
      };
      return true;
    }
    default:
      leaf.labels[0] = self.utilityText(c.resource);
      return leaf.labels[0] != nullptr;
  }
}

bool DetailsActivity::replay(void* owner, PresentationSource::Use use, void* context, DetachedRows* rows, bool repeat) {
  auto& self = *static_cast<DetailsActivity*>(owner);
  const auto& receipt = self.detailReceipt;
  if (self.renderer.presentationSource() != &receipt.source || !self.arena) return false;
  auto* commands = reinterpret_cast<XpUiCommand*>(self.arena.get());
  if (repeat && rows) {
    if (!self.temporaryCover)
      return captureSleepList(self.renderer, commands, self.commandCapacity, receipt, owner, describe, *rows);
    if (self.coverLoan) return false;
    auto loan = makeUniqueNoThrow<CoverLoan>();
    if (!loan || !captureSleepList(self.renderer, commands, self.commandCapacity, receipt, owner, describe, loan->rows))
      return false;
    loan->activity = &self;
    self.coverLoan = loan.get();
    rows->adopt(loan.release(), CoverLoan::ops);
    return true;
  }
  if (!self.spec.coverPath.empty() || !self.pages.empty()) {
    DetachedRows frozen;
    if (!captureSleepList(self.renderer, commands, self.commandCapacity, receipt, owner, describe, frozen))
      return false;
    PresentationSource::deliver(frozen, use, context, rows);
    return true;
  }
  return self.replayList(
      {commands, nullptr, self.commandCapacity, 0}, receipt,
      [](void* p, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip) {
        auto& self = *static_cast<DetailsActivity*>(p);
        SleepListLeaf leaf;
        return describe(p, c, leaf) && freezeListLeaf(self.renderer, frame, c, clip, leaf);
      },
      use, context, rows);
}

[[gnu::noinline]] bool DetailsActivity::tryDetailsBands(const XpUiScene& scene) {
  // The source detaches before the scope releases its font generation.
  std::optional<FontCacheManager::PrewarmScope> scope;
  auto frame = makeUniqueNoThrow<ListBandPresentation>(renderer, scene);
  if (!frame) return false;
  ListBandPresentation::Receipt receipt{};
  receipt.source = {this, replay};
  receipt.commands = scene.command_count;
  frame->record(receipt);
  if (!frame->collect(rustResources(), true)) return false;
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
    capture.font = SETTINGS.getReaderFontId();
    auto* commands = reinterpret_cast<XpUiCommand*>(arena.get());
    for (unsigned i = 0; i < scene.command_count; ++i)
      if (commands[i].resource == Html) commands[i].font = capture.font;
    if (!preparePageFonts(renderer, *pages[0], capture.font, c->rect, scope)) return false;
  }
  const auto freeze = [](void* raw, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip) {
    auto& capture = *static_cast<Capture*>(raw);
    auto& self = capture.owner;
    switch (c.resource) {
      case Header:
        return frame.screenHeader(c, clip, self.spec.header.c_str(), nullptr, true);
      case Cover:
        if (capture.cover) {
          if (auto* plan = frame.recordingList()) {
            const auto& cover = *capture.cover;
            return cover.record(plan);
          }
          return frame.borrow(DetailsCover::paint, capture.cover.release(), c, clip,
                              [](void* p) { delete static_cast<DetailsCover*>(p); });
        }
        return frame.stamp(ListBandPresentation::Ink::Both, self.rustResources().resource, &self, c, clip);
      case Html:
        if (self.pages.empty()) return true;
        if (frame.recordingList())
          return frame.nativePage(self.pages[0]->sourceBytes(), capture.font, c.rect.x, c.rect.y, clip);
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
  new (&detailReceipt) ListBandPresentation::Receipt(receipt);
  frame->record(detailReceipt);
  frame->publishRecord();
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
