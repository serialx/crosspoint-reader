#include "ListBandPresentation.h"

#if (FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3) || defined(XP_HOME_BAND_TEST)
#ifndef XP_HOME_BAND_TEST
#include <esp_memory_utils.h>

#include "UITheme.h"
#include "components/OptionPopup.h"
#include "fontIds.h"
#endif
#include <Logging.h>
#include <Memory.h>
#include <PreparedScreenText.h>
extern HalDisplay display;

#include <algorithm>
#include <cstdlib>
#include <new>
#include <utility>

namespace {
constexpr int bandRows = residentpanel::bandRows;

// True when every byte equals value. The ESP32-C3 ROM memcmp compares one byte at a time.
bool filled(const uint8_t* row, size_t bytes, uint8_t value) {
  for (; bytes && (reinterpret_cast<uintptr_t>(row) & 3); --bytes)
    if (*row++ != value) return false;
  const uint32_t word = value * 0x01010101u;
  // One branch per 16 bytes: most scanned rows are blank.
  for (; bytes >= 16; bytes -= 16, row += 16) {
    uint32_t w[4];
    memcpy(w, __builtin_assume_aligned(row, 4), 16);
    if ((w[0] ^ word) | (w[1] ^ word) | (w[2] ^ word) | (w[3] ^ word)) return false;
  }
  for (; bytes >= 4; bytes -= 4, row += 4) {
    uint32_t w;
    memcpy(&w, __builtin_assume_aligned(row, 4), 4);
    if (w != word) return false;
  }
  for (; bytes; --bytes)
    if (*row++ != value) return false;
  return true;
}

#ifndef XP_HOME_BAND_TEST
// Order-dependent digest of uploaded rows. Each step is a bijection of the running value, so a frame
// that differs in a single word always gives another result. Word steps cost a sixth of ROM crc32.
uint32_t digest(uint32_t h, const uint8_t* bytes, size_t length) {
  const auto step = [&](uint32_t word) { h = ((h << 5 | h >> 27) ^ word) * 0x9E3779B1u; };
  for (; length >= 4; length -= 4, bytes += 4) {
    uint32_t word;
    if (reinterpret_cast<uintptr_t>(bytes) & 3)
      memcpy(&word, bytes, 4);
    else
      memcpy(&word, __builtin_assume_aligned(bytes, 4), 4);
    step(word);
  }
  for (; length; --length) step(*bytes++);
  return h;
}
#endif
}  // namespace

// The two masks map an incoming byte to (incoming & keep) | set.
// Plain glyphs and monochrome icons need just one of the two masks.
struct ListBandPresentation::Pending {
  XpUiCommand command;
  XpUiRect clip;
};

struct ListBandPresentation::Patch {
  Patch* next;
  uint16_t top;
  uint8_t rows, left, bytes;
  enum class Kind : uint8_t { Pixels, QrModules, Message, FlashMessage } kind;
  Ink ink;
  uint8_t* data() { return reinterpret_cast<uint8_t*>(this + 1); }
};

struct ListBandPresentation::Mask {
  Patch* first = nullptr;
  ~Mask() {
    while (first) {
      auto* patch = first;
      first = patch->next;
      patch->~Patch();
      delete[] reinterpret_cast<uint8_t*>(patch);
    }
  }
};

struct ListBandPresentation::Leaf : Mask {
  std::unique_ptr<Leaf> alternative;
  Leaf* selected = nullptr;
  int16_t leftReserve = 0, rightReserve = 0;
  Paint paint = nullptr;
  std::unique_ptr<PreparedUiLabel> label;
  std::unique_ptr<PreparedScreenText> widget;
  Release release = nullptr;
  void* owner = nullptr;
  ~Leaf() {
    while (alternative) {
      auto next = std::move(alternative->alternative);
      alternative = std::move(next);
    }
    if (release) release(owner);
  }
};

ListBandPresentation::ListBandPresentation(GfxRenderer& renderer, const XpUiScene& scene, const bool invert)
    : renderer(renderer), scene(scene), invert(invert) {}

ListBandPresentation::~ListBandPresentation() {
  if (installed) display.setResidentTextSource(nullptr);
#ifndef XP_HOME_BAND_TEST
  if (releaseRaster) releaseRaster(rasterOwner);
#endif
}

uint8_t ListBandPresentation::valid(void* ctx, uint32_t id, uint32_t generation) {
  const auto& self = *static_cast<ListBandPresentation*>(ctx);
  return !self.pending ||
         (self.resources.resource_valid && self.resources.resource_valid(self.resources.context, id, generation));
}

void ListBandPresentation::resource(void* ctx, const XpGlyphTarget* target, const XpUiCommand* cmd, XpUiRect clip) {
  auto& self = *static_cast<ListBandPresentation*>(ctx);
  if (!self.complete) return;
  if (self.pending) {
    if (self.cursor >= self.count) {
      self.complete = false;
      return;
    }
    self.pending[self.cursor++] = {*cmd, clip};
    return;
  }
  if (self.cursor >= self.count) {
    self.complete = false;
    return;
  }
  const unsigned index = self.cursor++;
  self.paintLeaf(self.leaves[index].selected ? *self.leaves[index].selected : self.leaves[index], target, cmd, clip);
  for (auto* layer = self.statusLayers.get(); layer; layer = layer->next.get())
    if (layer->index == index) layer->paint(*target);
}

void ListBandPresentation::status(std::unique_ptr<StatusLayer> layer) {
  layer->index = cursor;
  auto* tail = &statusLayers;
  while (*tail) tail = &(*tail)->next;
  *tail = std::move(layer);
}

void ListBandPresentation::paintLeaf(const Leaf& leaf, const XpGlyphTarget* target, const XpUiCommand* cmd,
                                     XpUiRect clip) {
  if (leaf.label) {
    const auto previous = renderer.getClipRect();
    renderer.setClipRect(clip.x, clip.y, clip.w, clip.h);
    leaf.label->draw(renderer);
    renderer.setClipRect(previous[0], previous[1], previous[2], previous[3]);
    return;
  }
  if (leaf.paint) {
    if (leaf.widget && !leaf.widget->beginBand()) {
      complete = false;
      return;
    }
    leaf.paint(leaf.owner, target, cmd, clip);
    if (leaf.widget && !leaf.widget->finishPass()) complete = false;
    return;
  }
  applyMask(leaf, target);
}

#ifndef XP_HOME_BAND_TEST
namespace {
const EpdFontData* plainFlashFace(const GfxRenderer& renderer, const char* message, EpdFontFamily::Style style) {
  const auto* face = renderer.getFontMap().data(UI_12_FONT_ID, style);
  if (!face || !esp_ptr_in_drom(face) || !esp_ptr_in_drom(face->glyphTable()) || !esp_ptr_in_drom(face->bitmap) ||
      face->groups || face->glyphMissHandler || face->vectorBitmapHandler)
    return nullptr;
  for (const char* p = message; *p; ++p)
    if (static_cast<unsigned char>(*p) >= 128) return nullptr;
  return face;
}

// A detached popup can outlive the renderer lock. Keep only the box and placements in the built-in face.
struct FlashMessage {
  struct Placement {
    uint16_t glyph;
    int16_t x, y;
  };
  const EpdFontData* face;
  const uint8_t* bitmap;
  XpUiCommand box[2]{};
  uint16_t count = 0;
  bool twoBit, ink;

  Placement* placements() { return reinterpret_cast<Placement*>(this + 1); }

  void paint(const XpGlyphTarget& band) {
    const XpUiScene scene{box, nullptr, nullptr, 0, 2, 0, 0, XP_UI_NONE, 0};
    constexpr XpUiPaint none{};
    xp_ui_render(&scene, &band, &none, nullptr);
    for (unsigned i = 0; i < count; ++i) {
      const auto pos = placements()[i];
      EpdGlyph decoded;
      const auto& g = face->glyphAt(pos.glyph, decoded);
      const int left = pos.x + g.left;
      const int top = pos.y - g.top;
      if (!g.width || !g.height || !xp_glyph_intersects_strip(&band, left, top, left + g.width - 1, top + g.height - 1))
        continue;
      XpGlyphDraw draw{};
      static_assert(sizeof(draw.glyph) == sizeof(g));
      memcpy(&draw.glyph, &g, sizeof(g));
      draw.x = pos.x;
      draw.y = pos.y;
      draw.kind = XP_GLYPH_NORMAL;
      draw.twoBit = twoBit;
      draw.state = ink;
      draw.scaleNum = draw.scaleDen = 1;
      draw.scale256 = 256;
      xp_glyph_draw(&band, &draw, bitmap + g.dataOffset, g.dataLength);
    }
  }
};
// A message only changes the box and its glyphs. Pack equal byte operations together
// so detached rows can paint them without borrowing renderer or font state.
enum class MessageOp : uint8_t { Skip, Black, White, Mixed };

MessageOp messageOp(uint8_t onWhite, uint8_t onBlack) {
  if (onWhite == 0xff && onBlack == 0) return MessageOp::Skip;
  if (onWhite == 0 && onBlack == 0) return MessageOp::Black;
  if (onWhite == 0xff && onBlack == 0xff) return MessageOp::White;
  return MessageOp::Mixed;
}

unsigned packMessageRow(const uint8_t* white, const uint8_t* black, uint8_t* output) {
  unsigned used = 0;
  for (int x = 0; x < residentpanel::stride();) {
    const auto op = messageOp(white[x], black[x]);
    int end = x + 1;
    while (end < residentpanel::stride() && end - x < 64 && messageOp(white[end], black[end]) == op) ++end;
    if (output) output[used] = (static_cast<unsigned>(op) << 6) | (end - x - 1);
    ++used;
    if (op == MessageOp::Mixed) {
      for (int i = x; i < end; ++i) {
        if (output) {
          output[used] = white[i];
          output[used + 1] = black[i];
        }
        used += 2;
      }
    }
    x = end;
  }
  return used;
}

void paintMessageRows(const uint8_t* data, unsigned top, unsigned count, const XpGlyphTarget& band) {
  const unsigned first = std::max<unsigned>(top, band.originY);
  const unsigned end = std::min<unsigned>(top + count, band.originY + band.rows);
  if (first >= end) return;
  for (unsigned y = top; y < end; ++y) {
    const unsigned rowBytes = *data++;
    const auto* next = data + rowBytes;
    if (y >= first) {
      auto* out = band.buffer + (y - band.originY) * band.stride;
      while (data < next) {
        const unsigned token = *data++;
        const unsigned n = (token & 63) + 1;
        switch (static_cast<MessageOp>(token >> 6)) {
          case MessageOp::Skip:
            break;
          case MessageOp::Black:
            memset(out, 0, n);
            break;
          case MessageOp::White:
            memset(out, 0xff, n);
            break;
          case MessageOp::Mixed:
            for (unsigned i = 0; i < n; ++i, data += 2) out[i] = (out[i] & data[0]) | data[1];
            break;
        }
        out += n;
      }
    }
    data = next;
  }
}

struct PackedQr {
  XpUiRect bounds;
  uint16_t bytes;
  uint8_t modules;
};
}  // namespace

bool ListBandPresentation::nativePage(std::span<const uint8_t> data, int font, int x, int y, XpUiRect clip) {
  auto* plan = recordingList();
  if (xp_ui_plan_page_source(plan, data.data(), data.size(), font, x, y, clip,
                             {clip.x, clip.y, clip.x + clip.w, clip.y + clip.h}, target.orientation))
    return true;
  nativePageRefused = xp_ui_plan_ready(plan);
  return false;
}

bool ListBandPresentation::qrModules(XpUiRect bounds, XpUiRect clip, const uint8_t* bits, size_t bytes,
                                     uint8_t modules) {
  if (!bits || !modules || bytes > UINT16_MAX || bytes < (size_t(modules) * modules + 7) / 8) return false;
  if (auto* plan = recordingList()) {
    const int size = modules * std::max(1, std::min(bounds.w, bounds.h) / modules);
    const XpUiRect rect{static_cast<int16_t>(bounds.x + (bounds.w - size) / 2),
                        static_cast<int16_t>(bounds.y + (bounds.h - size) / 2), static_cast<int16_t>(size),
                        static_cast<int16_t>(size)};
    const XpPlanImage image{bits, rect, modules, modules, 1, 0, XP_PLAN_PACKED_BITS};
    xp_ui_plan_image(plan, &image, {clip.x, clip.y, clip.x + clip.w, clip.y + clip.h}, target.orientation, false);
    return xp_ui_plan_ready(plan);
  }
  auto storage = makeUniqueNoThrow<uint8_t[]>(sizeof(Patch) + sizeof(PackedQr) + bytes);
  if (!storage) return false;
  auto& leaf = leafAt(cursor);
  auto* patch = new (storage.release()) Patch{leaf.first, 0, 0, 0, 0, Patch::Kind::QrModules, Ink::Black};
  auto* qr = new (patch->data()) PackedQr{bounds, static_cast<uint16_t>(bytes), modules};
  memcpy(qr + 1, bits, bytes);
  leaf.first = patch;
  return true;
}
#endif

void ListBandPresentation::applyMask(const Mask& leaf, const XpGlyphTarget* target) {
  for (Patch* p = leaf.first; p; p = p->next) {
#ifndef XP_HOME_BAND_TEST
    if (p->kind == Patch::Kind::FlashMessage) {
      reinterpret_cast<FlashMessage*>(p->data())->paint(*target);
      continue;
    }
    if (p->kind == Patch::Kind::Message) {
      paintMessageRows(p->data(), p->top, p->rows, *target);
      continue;
    }
    if (p->kind == Patch::Kind::QrModules) {
      const auto* qr = reinterpret_cast<const PackedQr*>(p->data());
      const auto r = qr->bounds;
      xp_assets_qr_band(target, reinterpret_cast<const uint8_t*>(qr + 1), qr->bytes, qr->modules, r.x, r.y, r.w, r.h);
      continue;
    }
#endif
    const int top = std::max<int>(p->top, target->originY);
    const int end = std::min<int>(p->top + p->rows, target->originY + target->rows);
    for (int y = top; y < end; ++y) {
      const auto* a = p->data() + (y - p->top) * p->bytes;
      auto* dst = target->buffer + (y - target->originY) * target->stride + p->left;
      switch (p->ink) {
        case Ink::Black:
          for (int x = 0; x < p->bytes; ++x) dst[x] &= a[x];
          break;
        case Ink::White:
          for (int x = 0; x < p->bytes; ++x) dst[x] |= a[x];
          break;
        case Ink::Both: {
          const auto* b = a + p->rows * p->bytes;
          for (int x = 0; x < p->bytes; ++x) dst[x] = (dst[x] & a[x]) | b[x];
          break;
        }
      }
    }
  }
}

bool ListBandPresentation::pageFontPixels(int font, const char* text, uint8_t styles) {
  loadKerning = true;
  return xp_font_screen_page_pixels(renderer.getFontMap().raw(), font, text, styles);
}

ListBandPresentation::Leaf& ListBandPresentation::leafAt(unsigned index) {
#ifndef XP_HOME_BAND_TEST
  if (index >= count) return popupMasks[index - count];
#endif
  return leaves[index].selected ? *leaves[index].selected : leaves[index];
}

bool ListBandPresentation::headerVariant(int left, int right) {
  auto* link = &leaves[cursor].alternative;
  while (*link) link = &(*link)->alternative;
  *link = makeUniqueNoThrow<Leaf>();
  variant = link->get();
  if (!variant) return false;
  variant->leftReserve = left;
  variant->rightReserve = right;
  if (!leaves[cursor].selected) leaves[cursor].selected = variant;
  return true;
}

bool ListBandPresentation::chooseHeaderVariant(unsigned index, int left, int right) {
  auto& root = leaves[index];
  for (auto* item = root.alternative.get(); item; item = item->alternative.get()) {
    if (item->leftReserve == left && item->rightReserve == right) {
      root.selected = item;
      return true;
    }
  }
  return false;
}
bool ListBandPresentation::stamp(Ink ink, Paint paint, void* owner, const XpUiCommand& command, XpUiRect clip,
                                 bool prepareText, Release release, bool retained) {
#ifndef XP_HOME_BAND_TEST
  if (recordingList()) {
    const auto previous = renderer.getClipRect();
    renderer.setClipRect(clip.x, clip.y, clip.w, clip.h);
    paint(owner, &target, &command, clip);
    renderer.setClipRect(previous[0], previous[1], previous[2], previous[3]);
    if (release) release(owner);
    return xp_ui_plan_ready(listPlan.get());
  }
#endif
  auto& leaf = variant ? *variant : leafAt(cursor);
  if (release) {
    leaf.owner = owner;
    leaf.release = release;
  }
  std::unique_ptr<PreparedScreenText> text;
  if (prepareText) {
    text = makeUniqueNoThrow<PreparedScreenText>(renderer);
    if (!text) return false;
    text->beginPreparation();
    renderer.beginStripTarget(scratch.get(), 0, bandRows);
    auto preparation = target;
    preparation.buffer = scratch.get();
    preparation.bufferLen = residentpanel::bandBytes();
    preparation.rows = bandRows;
    preparation.strip = 1;
    paint(owner, &preparation, &command, clip);
    renderer.endStripTarget();
    if (!text->finishPass()) return false;
    if (!ownedCommands && (release || retained) && text->prepareFlashPaint()) {
      leaf.owner = owner;
      leaf.paint = paint;
      leaf.widget = std::move(text);
      return true;
    }
  }
  if (ink == Ink::Both && !second) {
    second = makeUniqueNoThrow<uint8_t[]>(residentpanel::bandBytes());
    if (!second) return false;
  }
  const auto previous = renderer.getClipRect();
  const bool bounded = clip.w > 0 && clip.h > 0;
  for (int y = 0; y < residentpanel::height(); y += bandRows) {
    const int rows = std::min(bandRows, residentpanel::height() - y);
    auto band = target;
    band.originY = y;
    band.rows = rows;
    band.strip = 1;
    if (bounded && !xp_glyph_intersects_strip(&band, clip.x, clip.y, clip.x + clip.w - 1, clip.y + clip.h - 1))
      continue;
    auto paintOn = [&](uint8_t* background, uint8_t initial) {
      if (text && !text->beginBand()) return false;
      memset(background, initial, rows * residentpanel::stride());
      renderer.beginStripTarget(background, y, rows);
      auto layer = band;
      layer.buffer = background;
      layer.bufferLen = rows * residentpanel::stride();
      paint(owner, &layer, &command, clip);
      renderer.endStripTarget();
      renderer.setClipRect(previous[0], previous[1], previous[2], previous[3]);
      return !text || text->finishPass();
    };
    if (!paintOn(scratch.get(), ink == Ink::White ? 0 : 255)) return false;
    if (ink == Ink::Both && !paintOn(second.get(), 0)) return false;
    int left = residentpanel::stride(), right = 0, top = rows, bottom = 0;
    const uint8_t blank = ink == Ink::White ? 0 : 255;
    const size_t planeBytes = rows * residentpanel::stride();
    // A band without ink needs one pass over the plane, not one call per row.
    if (filled(scratch.get(), planeBytes, blank) && (ink != Ink::Both || filled(second.get(), planeBytes, 0))) continue;
    for (int row = 0; row < rows; ++row) {
      const auto* a = scratch.get() + row * residentpanel::stride();
      const auto* b = ink == Ink::Both ? second.get() + row * residentpanel::stride() : nullptr;
      if (filled(a, residentpanel::stride(), blank) && (ink != Ink::Both || filled(b, residentpanel::stride(), 0)))
        continue;
      top = std::min(top, row);
      bottom = row + 1;
      // Most rows stay inside the bounds found so far; only a row that crosses one needs the byte search.
      const auto outside = [&](int from, int bytes) {
        return filled(a + from, bytes, blank) && (ink != Ink::Both || filled(b + from, bytes, 0));
      };
      if (!outside(0, left)) {
        int x = 0;
        while (x < left && a[x] == blank && (ink != Ink::Both || b[x] == 0)) ++x;
        left = x;
      }
      if (!outside(right, residentpanel::stride() - right)) {
        int x = residentpanel::stride();
        while (x > right && a[x - 1] == blank && (ink != Ink::Both || b[x - 1] == 0)) --x;
        right = x;
      }
    }
    if (top == rows) continue;
    const int bytes = right - left, span = (bottom - top) * bytes;
    auto storage = makeUniqueNoThrow<uint8_t[]>(sizeof(Patch) + span * (ink == Ink::Both ? 2 : 1));
    if (!storage) return false;
    auto* patch = new (storage.release()) Patch{leaf.first,
                                                static_cast<uint16_t>(y + top),
                                                static_cast<uint8_t>(bottom - top),
                                                static_cast<uint8_t>(left),
                                                static_cast<uint8_t>(bytes),
                                                Patch::Kind::Pixels,
                                                ink};
    leaf.first = patch;
    for (int row = top; row < bottom; ++row) {
      uint8_t* dest = patch->data() + (row - top) * bytes;
      memcpy(dest, scratch.get() + row * residentpanel::stride() + left, bytes);
      if (ink == Ink::Both) memcpy(dest + span, second.get() + row * residentpanel::stride() + left, bytes);
    }
  }
  return true;
}

XpUiRect ListBandPresentation::inside(XpUiRect clip, XpUiRect rect) {
  if (clip.w <= 0 || clip.h <= 0) return rect;
  const int left = std::max(clip.x, rect.x), top = std::max(clip.y, rect.y);
  const int right = std::min(clip.x + clip.w, rect.x + rect.w), bottom = std::min(clip.y + clip.h, rect.y + rect.h);
  if (rect.w <= 0 || rect.h <= 0 || right <= left || bottom <= top) return clip;
  return {static_cast<int16_t>(left), static_cast<int16_t>(top), static_cast<int16_t>(right - left),
          static_cast<int16_t>(bottom - top)};
}

bool ListBandPresentation::text(const XpUiCommand& command, XpUiRect clip, const char* value) {
  if (!value) return false;
#ifndef XP_HOME_BAND_TEST
  if (recordingList()) {
    renderer.drawUiText(command, clip, value);
    return xp_ui_plan_ready(listPlan.get());
  }
#endif
  auto prepared = makeUniqueNoThrow<PreparedUiLabel>();
  if (!prepared || !prepared->prepare(renderer, command, value)) return false;
  if (!ownedCommands && prepared->prepareFlashPaint(renderer)) {
    leaves[cursor].label = std::move(prepared);
    return true;
  }
  prepared.reset();
  struct Label {
    GfxRenderer& renderer;
    const char* value;
  } label{renderer, value};
  return stamp(
      command.paint == 1 ? Ink::White : Ink::Black,
      [](void* p, const XpGlyphTarget*, const XpUiCommand* c, XpUiRect clip) {
        auto& label = *static_cast<Label*>(p);
        label.renderer.drawUiText(*c, clip, label.value);
      },
      &label, command, clip, true);
}
XpUiPaint ListBandPresentation::services() {
  // Both discovery and replay render into a physical strip. Inline text uses the same frozen leaves as handles.
  return {this, [](void*, const XpGlyphTarget* t) { memset(t->buffer, 0xff, t->stride * t->rows); },
          [](void* p, const XpGlyphTarget* t, const XpUiCommand* c, XpUiRect r, const char*) { resource(p, t, c, r); },
          nullptr, nullptr};
}

bool ListBandPresentation::ownScene() {
  if (!scene.commands || !scene.command_count || (scene.text_len && !scene.text)) return false;
  ownedCommands = makeUniqueNoThrow<XpUiCommand[]>(scene.command_count);
  if (!ownedCommands) return false;
  std::copy_n(scene.commands, scene.command_count, ownedCommands.get());
  scene.commands = ownedCommands.get();
  scene.interactions = nullptr;
  scene.interaction_count = 0;
  return true;
}

// Owns only immutable scene operands. The activity, renderer and HAL are never borrowed by the serial transport.
struct ListBandPresentation::Frozen {
  XpUiScene scene{};
  XpGlyphTarget target{};
  std::unique_ptr<XpUiCommand[]> commands;
  std::unique_ptr<Mask[]> masks;
  std::unique_ptr<uint8_t[]> scratch;
  const DetachedRows* underlay = nullptr;
#ifndef XP_HOME_BAND_TEST
  OwnedPlan listPlan;
  std::unique_ptr<OwnedPlan[]> popupPlans;
  unsigned popupCount = 0;
#endif
  uint16_t count = 0, cursor = 0;
  bool invert = false;
#ifndef XP_HOME_BAND_TEST
  uint16_t planBytes = 0;
#endif
  bool paint(int first, int rows) {
    auto t = target;
    t.buffer = scratch.get();
    t.bufferLen = rows * residentpanel::stride();
    t.originY = first;
    t.rows = rows;
    t.strip = 1;
    if (underlay) {
      const auto* base = underlay->band(first, rows);
      if (!base) return false;
      memcpy(t.buffer, base, t.bufferLen);
    }
    cursor = 0;
    const XpUiPaint paint{nullptr,
                          [](void*, const XpGlyphTarget* target) { memset(target->buffer, 255, target->bufferLen); },
                          nullptr, nullptr, nullptr};
    const XpUiPaint resources{this, nullptr, nullptr, [](void*, uint32_t, uint32_t) -> uint8_t { return 1; },
                              [](void* ctx, const XpGlyphTarget* strip, const XpUiCommand*, XpUiRect) {
                                auto& f = *static_cast<Frozen*>(ctx);
                                if (f.cursor < f.count) applyMask(f.masks[f.cursor], strip);
                                ++f.cursor;
                              }};
#ifndef XP_HOME_BAND_TEST
    if (listPlan) {
      if (!xp_ui_plan_replay(listPlan.get(), &t)) return false;
    } else
#endif
        if (!xp_ui_replay_band(&scene, &t, &paint, &resources) || cursor != count)
      return false;
#ifndef XP_HOME_BAND_TEST
    if (popupCount && !popupPlans) {
      for (unsigned i = 0; i < popupCount; ++i) applyMask(masks[count + i], &t);
    } else
      for (unsigned i = 0; i < popupCount; ++i)
        if (!xp_ui_plan_replay(popupPlans[i].get(), &t)) return false;
#endif
    if (invert)
      for (size_t i = 0; i < t.bufferLen; ++i) t.buffer[i] = ~t.buffer[i];
    return true;
  }
  static const uint8_t* band(void* raw, int first, int rows) {
    auto& f = *static_cast<Frozen*>(raw);
    if (!f.paint(first, rows)) abort();
    return f.scratch.get();
  }
};

bool ListBandPresentation::releaseDetachedRows(DetachedRows& out) {
  if (!complete || statusLayers) return false;
#ifndef XP_HOME_BAND_TEST
  if (!ownedCommands && !listPlan) return false;
#else
  if (!ownedCommands) return false;
#endif
  for (unsigned i = 0; i < count; ++i) {
    const auto& leaf = leafAt(i);
    if (leaf.paint || leaf.label || leaf.widget) return false;
  }
  auto frozen = makeUniqueNoThrow<Frozen>();
  if (!frozen) return false;
  frozen->count = count;
#ifndef XP_HOME_BAND_TEST
  if (raster && !detachedUnderlay) return false;
  frozen->underlay = detachedUnderlay;
  frozen->popupCount = popupCount;
  frozen->planBytes = planBytes();
#endif
  unsigned n = count;
#ifndef XP_HOME_BAND_TEST
  if (popupMasks) n += popupCount;
#endif

  if (n) {
    frozen->masks = makeUniqueNoThrow<Mask[]>(n);
    if (!frozen->masks) return false;
    for (unsigned i = 0; i < n; ++i) frozen->masks[i].first = std::exchange(leafAt(i).first, nullptr);
  }
#ifndef XP_HOME_BAND_TEST
  frozen->listPlan = std::move(listPlan);
  frozen->popupPlans = std::move(popupPlans);
#endif
  frozen->commands = std::move(ownedCommands);
  if (frozen->commands) frozen->scene = scene;
  frozen->target = target;
  frozen->target.buffer = nullptr;
  frozen->scratch = std::move(scratch);
  frozen->invert = invert;
#ifndef XP_HOME_BAND_TEST
  // checkPixels() already painted these masks into every band. Frozen::paint replays the same ones.
  const bool painted = frozen->listPlan || (checkedPopups == popupCount && !raster && !immediateMessages);
#else
  constexpr bool painted = false;
#endif
  for (int y = 0; !painted && y < residentpanel::height(); y += bandRows) {
    if (!frozen->paint(y, std::min(bandRows, residentpanel::height() - y))) return false;
  }
  static constexpr DetachedRows::Operations ops{
      Frozen::band,
      [](void* p) { delete static_cast<Frozen*>(p); },
      nullptr,
      nullptr,
      [](void* p) -> uint8_t* {
        auto& f = *static_cast<Frozen*>(p);
#ifndef XP_HOME_BAND_TEST
        if (f.listPlan) return f.scratch.get();
#endif
        return f.underlay || (f.scene.command_count && f.scene.commands[0].kind == XP_UI_CLEAR) ? f.scratch.get()
                                                                                                : nullptr;
      }
#ifndef XP_HOME_BAND_TEST
      ,
      [](void* p) -> size_t { return static_cast<Frozen*>(p)->planBytes; }
#endif
  };
  static constexpr auto prepared = [] {
    auto value = ops;
    value.allBandsPrepared = true;
    return value;
  }();
  const bool guaranteed = !frozen->underlay || frozen->underlay->allBandsPrepared();
  out.adopt(frozen.release(), guaranteed ? prepared : ops);
  return true;
}

bool ListBandPresentation::deliver(std::unique_ptr<ListBandPresentation> frame, PresentationSource::Use use,
                                   void* context, DetachedRows* serial) {
#ifndef XP_HOME_BAND_TEST
  if (frame->original) {
    // A popup request may replace the saved popup. Restore it only when rows are read.
    if (serial && !frame->restorePopups()) return false;
    frame->popupsDeferred = !serial;
  }
#endif
  if (serial) {
    if (!frame->releaseDetachedRows(*serial)) return false;
    return true;
  }
  PresentationRows rows{frame.get(), [](void* owner, uint8_t* dst, int first, int count) {
                          auto& frame = *static_cast<ListBandPresentation*>(owner);
#ifndef XP_HOME_BAND_TEST
                          if (frame.popupsDeferred && !frame.restorePopups()) return false;
#endif
                          return frame.paintRows(dst, first, count);
                        }};
#ifndef XP_HOME_BAND_TEST
  rows.popup = [](void* owner, const PopupRequest& request) {
    auto& frame = *static_cast<ListBandPresentation*>(owner);
    return frame.original && frame.submitPopup(request);
  };
#endif
  use(context, rows);
  return true;
}

bool ListBandPresentation::prepare(XpUiPaint bindings, Freeze capture, bool allowOutputInversion) {
  return capture && collect(bindings, allowOutputInversion) && freezeResources(capture, bindings.context);
}

bool ListBandPresentation::collect(XpUiPaint bindings, bool allowOutputInversion) {
  wireInverted = display.isInverted();
  if (!scene.commands || !display.usesBandPath() || (wireInverted && !allowOutputInversion) || scene.command_count == 0)
    return false;
#ifndef XP_HOME_BAND_TEST
  if (!raster && scene.commands[0].kind != XP_UI_CLEAR) return false;
#else
  if (scene.commands[0].kind != XP_UI_CLEAR) return false;
#endif
  XpPageTarget page{};
  renderer.pageTarget(page);
  target = page.glyphs;
  if (target.width != residentpanel::width() || target.height != residentpanel::height() ||
      target.stride != residentpanel::stride() || target.strip || target.scanning || target.plane != GfxRenderer::BW)
    return false;
#ifndef XP_HOME_BAND_TEST
  if (preferListPlan && usesRecordedPainter()) {
    if (!scratch) scratch = makeUniqueNoThrow<uint8_t[]>(residentpanel::bandBytes());
    resources = bindings;
    complete = scratch != nullptr;
    return complete;
  }
#endif
  for (unsigned i = 0; i < scene.command_count; ++i) {
    switch (scene.commands[i].kind) {
      case XP_UI_TEXT:
      case XP_UI_BITMAP:
      case XP_UI_PAGE:
      case XP_UI_TEXT_HANDLE:
      case XP_UI_HINT_TEXT:
        ++count;
        break;
      default:
        break;
    }
  }
  commands = makeUniqueNoThrow<Pending[]>(count);
  leaves = makeUniqueNoThrow<Leaf[]>(count);
  if (!scratch) scratch = makeUniqueNoThrow<uint8_t[]>(residentpanel::bandBytes());
  if (!commands || !leaves || !scratch) return false;
  resources = bindings;
  pending = commands.get();
  complete = true;
  // Geometry during collection goes to a disposable strip. Resource stamps borrow their own targets.
  auto collecting = target;
  collecting.buffer = scratch.get();
  collecting.bufferLen = residentpanel::bandBytes();
  collecting.rows = bandRows;
  collecting.strip = 1;
  const XpUiPaint callbacks{this, nullptr, nullptr, valid, resource};
  const auto paint = services();
  complete = xp_ui_render(&scene, &collecting, &paint, &callbacks) && complete;
  pending = nullptr;
  return complete = complete && cursor == count;
}

const XpUiCommand* ListBandPresentation::collectedResource(uint32_t handle) const {
  if (complete && commands) {
    for (unsigned i = 0; i < count; ++i)
      if (commands[i].command.resource == handle) return &commands[i].command;
  }
#ifndef XP_HOME_BAND_TEST
  if (complete && preferListPlan) {
    for (unsigned i = 0; i < scene.command_count; ++i) {
      const auto& c = scene.commands[i];
      if ((c.kind == XP_UI_PAGE || c.kind == XP_UI_BITMAP || c.kind == XP_UI_TEXT_HANDLE) && c.resource == handle)
        return &c;
    }
  }
#endif
  return nullptr;
}

#ifndef XP_HOME_BAND_TEST
bool ListBandPresentation::usesRecordedPainter() {
  return display.getController() == HalDisplay::Controller::UC8253 || BoardConfig::usesUc8279dBandPath();
}

bool ListBandPresentation::recordList(Freeze freeze, void* owner) {
  const auto used = planBytes();
  if (!freeze || used >= 24 * 1024) return false;
  const auto* fonts = renderer.getFontMap().raw();
  struct Resources {
    ListBandPresentation& frame;
    Freeze freeze;
    void* owner;
  } context{*this, freeze, owner};
  const XpUiRecorder bindings{
      &context,
      [](void* raw, uint32_t handle, uint32_t generation) {
        const auto& source = static_cast<Resources*>(raw)->frame.resources;
        return source.resource_valid && source.resource_valid(source.context, handle, generation);
      },
      [](void* raw, XpUiPlan*, const XpUiCommand* command, XpUiRect clip, const uint8_t* text, size_t) {
        auto& c = *static_cast<Resources*>(raw);
        if (command->kind == XP_UI_TEXT) return c.frame.text(*command, clip, reinterpret_cast<const char*>(text));
        return c.freeze(c.owner, c.frame, *command, clip);
      }};
  for (unsigned pass = 0; pass < 2; ++pass) {
    listPlan.reset(xp_ui_plan_create(target.width, target.height, 24 * 1024 - used));
    if (!listPlan || !(pass ? xp_font_screen_pin_resident(fonts) : xp_font_screen_scan_pixels(fonts))) return false;
    fontGeneration = fontTableGeneration.load(std::memory_order_acquire);
    nativePageRefused = false;
    preparingList = true;
    bool ready;
    {
      GfxRenderer::RecordScope scope(renderer, *listPlan);
      ready = xp_ui_plan_scene(listPlan.get(), &scene, target.orientation, target.clip, &bindings);
    }
    preparingList = false;
    if (!pass) {
      const auto admission = xp_font_screen_load_pixels(fonts, true);
      if (admission == XP_FONT_SCREEN_FAILED) return false;
      if (admission == XP_FONT_SCREEN_RELOADED) {
        statusLayers.reset();
        listPlan.reset();
        continue;
      }
    } else if (!xp_font_screen_end(fonts)) {
      return false;
    }
    if (!ready || !xp_ui_plan_ready(listPlan.get()) ||
        fontTableGeneration.load(std::memory_order_acquire) != fontGeneration)
      return false;
    return paintRows(strip(), residentpanel::first(), residentpanel::firstRows());
  }
  return false;
}
#endif

bool ListBandPresentation::freezeResources(Freeze capture, void* owner, bool* missingSdPixels) {
  if (missingSdPixels) *missingSdPixels = false;
#ifndef XP_HOME_BAND_TEST
  checkedPopups = UINT_MAX;
#endif
#ifndef XP_HOME_BAND_TEST
  if (preferListPlan && complete && !commands) {
    if (recordList(capture, owner)) return true;
    if (nativePageRefused && !BoardConfig::usesUc8279dBandPath()) return false;
    listPlan.reset();
    statusLayers.reset();
    preferListPlan = false;
    cursor = 0;
    LOG_INF("FBF", "List plan fallback");
    if (original && !ownedCommands && BoardConfig::usesUc8279dBandPath() && !ownScene()) return false;
    if (!collect(resources, true)) return false;
  }
#endif
  if (!complete || !commands || !capture) return false;
  // Collection retained commands and clips only. A preview can prewarm its fonts before we pin them here.
  fontGeneration = fontTableGeneration.load(std::memory_order_acquire);
  const auto* fonts = renderer.getFontMap().raw();
  for (cursor = 0; cursor < count; ++cursor) {
    const auto& [command, clip] = commands[cursor];
    auto freeze = [&] {
      return command.kind == XP_UI_TEXT
                 ? text(command, clip, reinterpret_cast<const char*>(scene.text + command.text_start))
                 : capture(owner, *this, command, clip);
    };
    loadKerning = false;
    if (!xp_font_screen_scan_pixels(fonts)) return complete = false;
    if (!freeze() || fontTableGeneration.load(std::memory_order_acquire) != fontGeneration) {
      const bool valid = xp_font_screen_end(fonts);
      if (missingSdPixels) *missingSdPixels = !valid;
      return complete = false;
    }
    // The SDK header and shaping calls have unwound. Only this shallow frame enters storage.
    const auto result = xp_font_screen_load_pixels(fonts, loadKerning);
    if (result == XP_FONT_SCREEN_RESIDENT) continue;
    if (result == XP_FONT_SCREEN_RELOADED) {
      // Cold measurements can change truncation and positions. Drop every provisional pixel for this leaf.
      auto* tail = &statusLayers;
      while (*tail && (*tail)->index != cursor) tail = &(*tail)->next;
      tail->reset();
      std::destroy_at(&leaves[cursor]);
      std::construct_at(&leaves[cursor]);
      fontGeneration = fontTableGeneration.load(std::memory_order_acquire);
      if (!xp_font_screen_pin_resident(fonts)) return complete = false;
      const bool captured = freeze();
      if (xp_font_screen_end(fonts) && captured) continue;
    }
    if (missingSdPixels) *missingSdPixels = true;
    LOG_INF("FBF", "List band refused: SD font pixels unavailable");
    return complete = false;
  }
  if (!complete) return false;
  commands.reset();
  second.reset();
  if (ownedCommands && scene.text_len) {
    // Inline labels now have frozen leaves. Their text arena dies with the builder.
    for (unsigned i = 0; i < scene.command_count; ++i)
      if (ownedCommands[i].kind == XP_UI_TEXT) ownedCommands[i].kind = XP_UI_TEXT_HANDLE;
    scene.text = nullptr;
    scene.text_len = 0;
  }
  return complete = paintRows(scratch.get(), residentpanel::first(), residentpanel::firstRows());
}

bool ListBandPresentation::paintRows(uint8_t* dest, int first, int rows) {
  if (!complete || !dest || first < 0 || rows <= 0 || rows > residentpanel::height() ||
      first > residentpanel::height() - rows)
    return false;
  auto t = target;
  t.buffer = dest;
  t.bufferLen = residentpanel::stride() * rows;
  t.originY = first;
  t.rows = rows;
  t.strip = 1;
  cursor = 0;
  const XpUiPaint callbacks{this, nullptr, nullptr, valid, resource};
  bool painted;
#ifndef XP_HOME_BAND_TEST
  if (raster && !raster(rasterOwner, t)) return false;
  if (listPlan) {
    painted = xp_ui_plan_replay(listPlan.get(), &t);
  } else if (raster && !scene.command_count) {
    painted = true;
  } else
#endif
      if (ownedCommands) {
    const XpUiPaint paint{nullptr,
                          [](void*, const XpGlyphTarget* strip) { memset(strip->buffer, 255, strip->bufferLen); },
                          nullptr, nullptr, nullptr};
    painted = xp_ui_replay_band(&scene, &t, &paint, &callbacks);
  } else {
    const auto paint = services();
    renderer.beginStripTarget(t.buffer, first, rows);
    painted = xp_ui_replay_band(&scene, &t, &paint, &callbacks);
    renderer.endStripTarget();
  }
#ifndef XP_HOME_BAND_TEST
  if (immediateMessages) {
    paintImmediateMessages(t);
  } else if (popupMasks) {
    for (unsigned i = 0; i < popupCount; ++i) applyMask(popupMasks[i], &t);
  } else {
    for (unsigned i = 0; i < popupCount; ++i)
      if (!xp_ui_plan_replay(popupPlans[i].get(), &t)) return false;
  }
#endif
  if (invert) {
    for (int i = 0; i < residentpanel::stride() * rows; ++i) dest[i] = ~dest[i];
  }
  return painted && complete && cursor == count;
}

uint32_t ListBandPresentation::feed(void* ctx, uint8_t* dest, uint16_t first, uint16_t rows) {
  auto& self = *static_cast<ListBandPresentation*>(ctx);
  const bool firstBand = self.calls == 0;
  // Replay the validated first band when it contains a committed status layer.
  if (dest != self.strip() || !rows || rows > bandRows || first + rows > residentpanel::height() ||
      (firstBand && (first != residentpanel::first() || rows != residentpanel::firstRows())) ||
      ((!firstBand || self.statusLayers) && !self.paintRows(dest, first, rows))) {
    display.abandonResidentText();
    return XP_DISPLAY_INVALID;
  }
  if ((residentpanel::forward() ? first : residentpanel::height() - first - rows) == self.completedRows) {
#ifndef XP_HOME_BAND_TEST
    if (self.recording && !self.recording->operationDigest)
      self.recording->pixelDigest = digest(self.recording->pixelDigest, dest, rows * residentpanel::stride());
#endif
    self.completedRows += rows;
  }
  if (self.wireInverted) {
    for (int i = 0; i < rows * residentpanel::stride(); ++i) dest[i] = ~dest[i];
  }
  ++self.calls;
  return 0;
}

#ifndef XP_HOME_BAND_TEST
bool ListBandPresentation::prepareOverlay(Raster underlay, void* page, XpUiPaint bindings, Release release) {
  raster = underlay;
  rasterOwner = page;
  releaseRaster = release;
  if (!ownScene() || !collect(bindings, true)) return false;
  auto stampResource = [](void* ctx, ListBandPresentation& frame, const XpUiCommand& command, XpUiRect clip) {
    const auto& bindings = *static_cast<const XpUiPaint*>(ctx);
    return frame.stamp(Ink::Both, bindings.resource, bindings.context, command, clip, command.kind != XP_UI_BITMAP);
  };
  return freezeResources(stampResource, &bindings);
}

bool ListBandPresentation::prepareRaster(Raster paint, void* owner, Release release, uint8_t* sharedStrip) {
  raster = paint;
  rasterOwner = owner;
  releaseRaster = release;
  XpPageTarget page{};
  renderer.pageTarget(page, false);
  target = page.glyphs;
  if (target.width != residentpanel::width() || target.height != residentpanel::height() ||
      target.stride != residentpanel::stride() || target.strip || target.scanning || target.plane != GfxRenderer::BW)
    return false;
  wireInverted = display.isInverted();
  fontGeneration = fontTableGeneration.load(std::memory_order_acquire);
  borrowedStrip = sharedStrip;
  if (!borrowedStrip) scratch = makeUniqueNoThrow<uint8_t[]>(residentpanel::bandBytes());
  return complete = strip() != nullptr;
}

bool ListBandPresentation::prepareWhite() {
  return prepareRaster(
      [](void*, const XpGlyphTarget& band) {
        memset(band.buffer, 255, band.bufferLen);
        return true;
      },
      nullptr, nullptr);
}

bool ListBandPresentation::showWhitePopup(GfxRenderer& renderer, const PopupRequest& request) {
  auto frame = makeUniqueNoThrow<ListBandPresentation>(renderer, XpUiScene{});
  if (!frame || !frame->prepareWhite()) return false;
  Receipt white{};
  frame->replay(white, false);
  return frame->submitPopup(request);
}

namespace {
// The heap header and the nontrivial array destructor count precede the elements.
constexpr size_t planArrayOverhead = 8 + sizeof(size_t);
}  // namespace

size_t ListBandPresentation::planBytes() const {
  size_t bytes = underlayPlanBytes;
  if (listPlan) bytes += xp_ui_plan_bytes(listPlan.get());
  if (popupPlans) bytes += sizeof(OwnedPlan) * planCapacity + planArrayOverhead;
  for (unsigned i = 0; i < planCapacity; ++i)
    if (popupPlans[i]) bytes += xp_ui_plan_bytes(popupPlans[i].get());
  return bytes;
}

bool ListBandPresentation::reservePopupPlans(unsigned length) {
  if (planCapacity >= length) return true;
  if (length > UINT8_MAX) return false;
  const size_t used = planBytes();
  if (used + planArrayOverhead > 24 * 1024 || length > (24 * 1024 - used - planArrayOverhead) / sizeof(OwnedPlan))
    return false;
  auto plans = makeUniqueNoThrow<OwnedPlan[]>(length);
  if (!plans) return false;
  for (unsigned i = 0; i < planCapacity; ++i) plans[i] = std::move(popupPlans[i]);
  popupPlans = std::move(plans);
  planCapacity = length;
  return true;
}

bool ListBandPresentation::captureFlashMessage(Mask& mask, const char* message, const Rect& bounds) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto style = metrics.popupTextBold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
  const auto* face = plainFlashFace(renderer, message, style);
  const size_t len = strlen(message);
  if (!face || len > UINT16_MAX) return false;
  auto storage =
      makeUniqueNoThrow<uint8_t[]>(sizeof(Patch) + sizeof(FlashMessage) + len * sizeof(FlashMessage::Placement));
  if (!storage) return false;
  auto* patch = new (storage.get()) Patch{mask.first, 0, 0, 0, 0, Patch::Kind::FlashMessage, Ink::Both};
  auto& result = *new (patch->data()) FlashMessage{};
  result.face = face;
  result.bitmap = face->bitmap;
  result.twoBit = face->is2Bit;
  result.ink = metrics.popupTextInverted;
  const int radius = metrics.popupCornerRadius;
  const int frame = metrics.popupFrameThickness;
  if (bounds.x < INT16_MIN + frame || bounds.y < INT16_MIN + frame || bounds.x > INT16_MAX || bounds.y > INT16_MAX ||
      bounds.width > INT16_MAX - 2 * frame || bounds.height > INT16_MAX - 2 * frame)
    return false;
  for (int i = 0; i < 2; ++i) {
    auto& box = result.box[i];
    const int inset = i ? 0 : frame;
    box.rect = {static_cast<int16_t>(bounds.x - inset), static_cast<int16_t>(bounds.y - inset),
                static_cast<int16_t>(bounds.width + 2 * inset), static_cast<int16_t>(bounds.height + 2 * inset)};
    box.kind = XP_UI_FILL;
    box.radius = radius ? radius + inset : 0;
    box.paint = radius ? !i : i;
  }
  struct Layout {
    const EpdFontData* face;
    FlashMessage& result;
    size_t capacity;
    int x, y;
    bool valid = true;
  } layout{
      face, result, len, bounds.x + metrics.popupMarginX,
      bounds.y + metrics.popupMarginY + metrics.popupTextBaselineOffsetY + renderer.getFontAscenderSize(UI_12_FONT_ID)};
  const auto provider = renderer.textProvider();
  xp_native_draw(
      &provider, UI_12_FONT_ID, reinterpret_cast<const uint8_t*>(message), len, style, 0, -1, 0, &layout,
      [](void* ctx, const uint8_t*, size_t) {
        return reinterpret_cast<const void* const*>(&static_cast<Layout*>(ctx)->face);
      },
      [](void* ctx, const XpGlyphPlacement* p) {
        auto& l = *static_cast<Layout*>(ctx);
        const auto address = reinterpret_cast<uintptr_t>(p->glyph);
        const auto base = reinterpret_cast<uintptr_t>(l.face->glyphTable());
        const auto stride = l.face->glyphStride();
        const int x = l.x + p->x, y = l.y + p->y;
        if (!p->glyph || address < base || (address - base) % stride || (address - base) / stride > UINT16_MAX ||
            p->scaleNum != p->scaleDen || x < INT16_MIN || x > INT16_MAX || y < INT16_MIN || y > INT16_MAX ||
            l.result.count >= l.capacity) {
          l.valid = false;
          return;
        }
        l.result.placements()[l.result.count++] = {static_cast<uint16_t>((address - base) / stride),
                                                   static_cast<int16_t>(x), static_cast<int16_t>(y)};
      });
  if (!layout.valid) return false;
  mask.first = patch;
  storage.release();
  return true;
}

bool ListBandPresentation::capturePackedPopup(Mask& mask, const Popup& popup, const Rect& bounds, uint8_t* strip,
                                              bool ownStrip) {
  if (popup.kind == Popup::Kind::Message && captureFlashMessage(mask, popup.message, bounds)) return true;
  auto draw = [&] {
    if (popup.kind == Popup::Kind::ReaderDialog) {
      popup.options->paintFrozenDialog(renderer, popup.value);
    } else if (popup.kind == Popup::Kind::SavedReaderDialog) {
      popup.saved->paint(renderer, popup.value, false);
    } else {
      BaseTheme::paintPopup(renderer, popup.message, bounds);
    }
  };
  if (!strip) return false;
  PreparedScreenText text(renderer);
  text.beginPreparation();
  renderer.beginStripTarget(strip, 0, bandRows);
  draw();
  renderer.endStripTarget();
  if (!text.finishPass()) return false;

  // Every probe draws the whole dialog. A transient second band strip (7,920 B on X3, freed on return)
  // halves the probes; without it each half of the band strip takes one probe.
  // Each immutable block still describes at most eight rows.
  static_assert(2 * residentpanel::maxStride + (residentpanel::maxStride + 1) / 2 + 2 <= UINT8_MAX);
  const int stride = residentpanel::stride();
  const int height = residentpanel::height();
  constexpr int chunk = 8;
  static_assert(bandRows % (2 * chunk) == 0);
  std::unique_ptr<uint8_t[]> blackStrip;
  if (ownStrip) blackStrip = makeUniqueNoThrow<uint8_t[]>(residentpanel::bandBytes());
  const int slice = blackStrip ? bandRows : bandRows / 2;
  auto* white = strip;
  auto* black = blackStrip ? blackStrip.get() : white + stride * slice;
  for (int top = 0; top < height; top += slice) {
    const int sliceRows = std::min(slice, height - top);
    const auto paint = [&](uint8_t* pixels, uint8_t background) {
      if (!text.beginBand()) return false;
      memset(pixels, background, sliceRows * stride);
      renderer.beginStripTarget(pixels, top, sliceRows);
      draw();
      renderer.endStripTarget();
      return text.finishPass();
    };
    if (!paint(white, 0xff) || !paint(black, 0)) return false;
    for (int y = top; y < top + sliceRows; y += chunk) {
      const int rows = std::min(chunk, top + sliceRows - y);
      const auto* whiteRows = white + (y - top) * stride;
      const auto* blackRows = black + (y - top) * stride;
      unsigned sizes[chunk]{};
      unsigned bytes = 0;
      bool touched = false;
      for (int row = 0; row < rows; ++row) {
        const auto* a = whiteRows + row * stride;
        const auto* b = blackRows + row * stride;
        if (!filled(a, stride, 0xff) || !filled(b, stride, 0)) {
          sizes[row] = packMessageRow(a, b, nullptr);
          touched = true;
        }
        bytes += 1 + sizes[row];
      }
      if (!touched) continue;
      auto block = makeUniqueNoThrow<uint8_t[]>(sizeof(Patch) + bytes);
      if (!block) return false;
      auto* patch = new (block.release()) Patch{
          mask.first, static_cast<uint16_t>(y), static_cast<uint8_t>(rows), 0, 0, Patch::Kind::Message, Ink::Both};
      mask.first = patch;
      auto* out = patch->data();
      for (int row = 0; row < rows; ++row) {
        *out++ = static_cast<uint8_t>(sizes[row]);
        if (sizes[row]) out += packMessageRow(whiteRows + row * stride, blackRows + row * stride, out);
      }
    }
  }
  return true;
}

bool ListBandPresentation::captureLegacyPopup(const Popup& popup, unsigned index, uint8_t* sharedStrip) {
  checkedPopups = UINT_MAX;
  if (!popupMasks) popupMasks = makeUniqueNoThrow<Leaf[]>(2);
  if (!popupMasks) return false;
  const auto* fonts = renderer.getFontMap().raw();
  if (!xp_font_screen_pin_resident(fonts)) return false;
  struct Capture {
    GfxRenderer& renderer;
    const Popup& popup;
    Rect box;
  } capture{renderer, popup,
            popup.kind == Popup::Kind::Message ? BaseTheme::popupBounds(renderer, popup.message) : Rect{}};
  cursor = count + index;
  auto& mask = popupMasks[index];
  std::destroy_at(&mask);
  std::construct_at(&mask);
  if ((popup.kind == Popup::Kind::Message && popup.value == INT16_MIN) || popup.kind == Popup::Kind::ReaderDialog ||
      popup.kind == Popup::Kind::SavedReaderDialog) {
    const bool ready = capturePackedPopup(mask, popup, capture.box, sharedStrip ? sharedStrip : strip(),
                                          !sharedStrip && !borrowedStrip);
    if (!ready) LOG_ERR("FBF", "Cannot freeze popup rows");
    return xp_font_screen_end(fonts) && ready;
  }
  const bool ready = stamp(
      Ink::Both,
      [](void* ctx, const XpGlyphTarget*, const XpUiCommand*, XpUiRect) {
        const auto& c = *static_cast<Capture*>(ctx);
        if (c.popup.kind == Popup::Kind::SavedOptions) {
          c.popup.saved->paint(c.renderer, c.popup.value);
          return;
        }
        if (c.popup.kind == Popup::Kind::Options) {
          c.popup.options->paintFrozen(c.renderer, c.popup.value);
          return;
        }
        if (c.popup.kind == Popup::Kind::Progress) {
          BaseTheme::paintPopupProgress(c.renderer, *c.popup.progressBounds, c.popup.value);
          return;
        }
        BaseTheme::paintPopup(c.renderer, c.popup.message, c.box);
        if (c.popup.value != INT16_MIN) BaseTheme::paintPopupProgress(c.renderer, c.box, c.popup.value);
      },
      &capture, {}, {}, true);
  second.reset();
  return xp_font_screen_end(fonts) && ready;
}

bool ListBandPresentation::capturePopup(const Popup& popup, unsigned index, uint8_t* sharedStrip, const Popup* first) {
  if (!usesRecordedPainter()) return captureLegacyPopup(popup, index, sharedStrip);

  if (popupMasks) return captureLegacyPopup(popup, index, sharedStrip);
  if (recordPopups(&popup, 1, index)) return true;
  if (!listPlan && !BoardConfig::usesUc8279dBandPath()) return false;
  if (!first && original) first = original->popups;
  if (index && !first) return false;
  // A large admitted list can leave too little space for the picker above it.
  popupPlans.reset();
  planCapacity = 0;
  for (unsigned i = 0; i < index; ++i) {
    if (!captureLegacyPopup(first[i], i, sharedStrip)) return false;
  }
  LOG_INF("FBF", "List popup plan fallback");
  return captureLegacyPopup(popup, index, sharedStrip);
}

bool ListBandPresentation::recordPopups(const Popup* popups, unsigned length, unsigned index) {
  // Adding an overlay preserves the verified prefix below it.
  if (checkedPopups > index) checkedPopups = UINT_MAX;
  if (!reservePopupPlans(index + 1)) return false;
  popupPlans[index].reset();
  const size_t used = planBytes();
  if (used >= 24 * 1024) return false;
  const size_t budget = 24 * 1024 - used;
  const auto* fonts = renderer.getFontMap().raw();
  auto paint = [&](XpUiPlan& plan) {
    GfxRenderer::RecordScope record(renderer, plan);
    for (unsigned i = 0; i < length; ++i) {
      const auto& popup = popups[i];
      switch (popup.kind) {
        case Popup::Kind::Message: {
          const auto bounds = BaseTheme::popupBounds(renderer, popup.message);
          BaseTheme::paintPopup(renderer, popup.message, bounds);
          if (popup.value != INT16_MIN) BaseTheme::paintPopupProgress(renderer, bounds, popup.value);
          break;
        }
        case Popup::Kind::Progress:
          BaseTheme::paintPopupProgress(renderer, *popup.progressBounds, popup.value);
          break;
        case Popup::Kind::Options:
          popup.options->paintFrozen(renderer, popup.value);
          break;
        case Popup::Kind::ReaderDialog:
          popup.options->paintFrozenDialog(renderer, popup.value);
          break;
        case Popup::Kind::SavedOptions:
          popup.saved->paint(renderer, popup.value);
          break;
        case Popup::Kind::SavedReaderDialog:
          popup.saved->paint(renderer, popup.value, false);
          break;
        case Popup::Kind::Empty:
          break;
      }
    }
  };
  OwnedPlan plan(xp_ui_plan_create(residentpanel::width(), residentpanel::height(), budget));
  if (!plan || !xp_font_screen_pin_resident(fonts)) return false;
  const auto generation = fontTableGeneration.load(std::memory_order_acquire);
  paint(*plan);
  if (!xp_font_screen_end(fonts) || generation != fontTableGeneration.load(std::memory_order_acquire) ||
      !xp_ui_plan_ready(plan.get()))
    return false;
  popupPlans[index] = std::move(plan);
  return true;
}

void ListBandPresentation::useDetachedUnderlay(const DetachedRows& page) {
  accountUnderlay(page.planBytes());
  detachedUnderlay = &page;
  rasterOwner = const_cast<DetachedRows*>(&page);
  raster = [](void* owner, const XpGlyphTarget& band) {
    const auto* rows = static_cast<const DetachedRows*>(owner)->band(band.originY, band.rows);
    if (!rows) return false;
    memcpy(band.buffer, rows, band.bufferLen);
    return true;
  };
}

void ListBandPresentation::paintImmediateMessages(const XpGlyphTarget& band) {
  const auto previous = renderer.getOrientation();
  renderer.setOrientation(static_cast<GfxRenderer::Orientation>(band.orientation));
  renderer.beginStripTarget(band.buffer, band.originY, band.rows);
  for (unsigned i = 0; i < popupCount; ++i) {
    const char* label = immediateMessages[i].message;
    BaseTheme::paintPopup(renderer, label, BaseTheme::popupBounds(renderer, label));
  }
  renderer.endStripTarget();
  renderer.setOrientation(previous);
}

bool ListBandPresentation::prepareMessages(const Popup* messages, unsigned length, bool immediate,
                                           uint8_t* sharedStrip) {
  checkedPopups = UINT_MAX;
  bool ready = usesRecordedPainter() && recordPopups(messages, length, 0);
  if (!ready && display.getController() != HalDisplay::Controller::UC8253) {
    popupPlans.reset();
    planCapacity = 0;
    popupMasks = makeUniqueNoThrow<Leaf[]>(length);
    ready = popupMasks != nullptr;
    for (unsigned i = 0; ready && i < length; ++i) ready = captureLegacyPopup(messages[i], i, sharedStrip);
  }
  if (!ready) {
    const auto style = UITheme::getInstance().getMetrics().popupTextBold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    if (!immediate || !std::all_of(messages, messages + length, [&](const Popup& p) {
          return p.kind == Popup::Kind::Message && p.value == INT16_MIN && plainFlashFace(renderer, p.message, style);
        })) {
      LOG_ERR("FBF", "Popup source unavailable before panel transfer");
      return false;
    }
    // Only a synchronous panel update may read the renderer and its caller's labels again.
    popupMasks.reset();
    popupPlans.reset();
    planCapacity = 0;
    immediateMessages = messages;
    LOG_INF("FBF", "Plain popup allocation refused, drawing directly on each band");
  }
  popupCount = popupPlans ? 1 : length;
  return true;
}

bool ListBandPresentation::prepareOption(const Popup& popup) {
  if (!capturePopup(popup, 0)) return false;
  popupCount = 1;
  return true;
}

bool ListBandPresentation::prepareSavedReaderDialog(const SavedOptionDialog& popup, int selection) {
  Popup dialog{};
  dialog.kind = Popup::Kind::SavedReaderDialog;
  dialog.saved = &popup;
  dialog.value = selection;
  return prepareOption(dialog);
}

bool ListBandPresentation::deferBaseline(HalDisplay::DeferredBaseline* baseline) {
  if (!installed || !display.deferResidentBaseline(baseline)) return false;
  installed = false;
  return true;
}

bool ListBandPresentation::prepareReaderDialog(const OptionPopup& popup) {
  Popup dialog{};
  dialog.kind = Popup::Kind::ReaderDialog;
  dialog.options = &popup;
  dialog.value = popup.currentSelection();
  if (!capturePopup(dialog, 0)) return false;
  popupCount = 1;
  return paintRows(scratch.get(), residentpanel::first(), residentpanel::firstRows());
}

bool ListBandPresentation::presentMessage(const char* message) {
  Popup popup{};
  popup.kind = Popup::Kind::Message;
  popup.message = message;
  if (!prepareMessages(&popup, 1, true, strip())) return false;
  const int first = residentpanel::first();
  // Sleep artwork replaces this popup or composites over the frame that preceded it.
  const bool ready = preparedBand(first, residentpanel::firstRows()) && install();
  if (ready) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    LOG_INF("FBF", "Sleep entry popup bands=%u", calls);
  }
  immediateMessages = nullptr;
  return ready;
}

bool ListBandPresentation::restorePopups() {
  popupsDeferred = false;
  if (!original) return false;
  while (popupCount < 2 && original->popups[popupCount].kind != Popup::Kind::Empty) {
    if (!capturePopup(original->popups[popupCount], popupCount)) return false;
    ++popupCount;
  }
  return !publishPopup || popupCount == 0 || checkPixels(original->popupDigest);
}

bool ListBandPresentation::submitPopup(const PopupRequest& request) {
  unsigned index = popupCount;
  if (popupsDeferred) {
    while (index < 2 && original->popups[index].kind != Popup::Kind::Empty) ++index;
  }
  const unsigned previousCount = index;
  Popup next{};
  if (request.options) {
    if (index && original->popups[index - 1].kind == Popup::Kind::Options &&
        original->popups[index - 1].options == request.options)
      --index;
    next.kind = Popup::Kind::Options;
    next.options = request.options;
    next.value = static_cast<int16_t>(request.progress);
  } else if (request.message) {
    next.kind = Popup::Kind::Message;
    next.message = request.message;
  } else {
    if (!index || request.progress <= INT16_MIN || request.progress > INT16_MAX) return false;
    next = original->popups[--index];
    if (next.kind != Popup::Kind::Message || request.progress < next.value) return false;
    const auto bounds = BaseTheme::popupBounds(renderer, next.message);
    if (bounds.x != request.bounds.x || bounds.y != request.bounds.y || bounds.width != request.bounds.width ||
        bounds.height != request.bounds.height)
      return false;
    next.value = static_cast<int16_t>(request.progress);
  }
  if (index >= 2) return false;
  if (popupsDeferred) {
    // Replacing the only popup leaves the verified list frame below. Otherwise check the restored stack.
    if (index == 0) {
      popupsDeferred = false;
    } else if (!restorePopups()) {
      return false;
    }
  }
  if (!capturePopup(next, index)) return false;
  popupCount = index + 1;
  if (!paintRows(scratch.get(), residentpanel::first(), residentpanel::firstRows())) return false;
  Receipt commit{};
  record(commit);
  if (!install() || (original->listWindows && !listWindow(WindowScreen::Popup))) return false;
  if (index == previousCount) homeSource.window.previous = 0;
  if (request.options) request.options->publishGeometry();
  request.refresh(renderer);
  if (completedRows == residentpanel::height() && complete && (request.options || esp_ptr_in_drom(next.message))) {
    original->popups[index] = next;
    original->popupDigest = commit.pixelDigest;
    if (publishPopup) renderer.publishPresentation(&original->source);
  }
  LOG_INF("FBF", "%s popup bands=%u", request.options ? "Option" : "Action", calls);
  return true;
}

PresentationSource* ListBandPresentation::publishRecord() {
  if (!recording || completedRows != residentpanel::height() || !complete) return nullptr;
  renderer.publishPresentation(&recording->source);
  return &recording->source;
}

bool ListBandPresentation::reproducesOriginal() {
  if (!original || (!BoardConfig::usesUc8279dBandPath() && original->planned != static_cast<bool>(listPlan)))
    return false;
  return !statusLayers && checkPixels(original->pixelDigest);
}

bool ListBandPresentation::operationSignature(uint32_t& value) const {
  // UC8279d can reopen a recorded list using legacy leaves after a plan refusal.
  if (BoardConfig::usesUc8279dBandPath() || !listPlan || raster || immediateMessages || (popupCount && !popupPlans))
    return false;
  // A verified list remains frozen while the popup is recorded.
  if (popupCount && checkedPopups == 0 && original && original->operationDigest)
    value = original->pixelDigest;
  else
    value = xp_ui_plan_signature(listPlan.get(), 2166136261u ^ static_cast<uint32_t>(invert));
  for (unsigned i = 0; i < popupCount; ++i) {
    if (!popupPlans[i]) return false;
    value = xp_ui_plan_signature(popupPlans[i].get(), value);
  }
  return true;
}

bool ListBandPresentation::checkPixels(uint32_t expected) {
  uint32_t value = 0;
  if (operationSignature(value)) {
    if (value != expected) return false;
    checkedPopups = popupCount;
    return true;
  }
  for (int y = residentpanel::first(); y >= 0 && y < residentpanel::height();
       y += residentpanel::forward() ? bandRows : -bandRows) {
    const int rows = std::min(bandRows, residentpanel::height() - y);
    if (!paintRows(scratch.get(), y, rows)) return false;
    value = digest(value, scratch.get(), rows * residentpanel::stride());
  }
  if (value != expected) return false;
  checkedPopups = popupCount;
  return true;
}
#endif

bool ListBandPresentation::install(bool replacePendingBaseline) {
  if (!complete || display.isInverted() != wireInverted ||
      fontTableGeneration.load(std::memory_order_acquire) != fontGeneration)
    return false;
  auto& source = homeSource.source;
  source = {sizeof(source),
            this,
            strip(),
            static_cast<uint32_t>(residentpanel::bandBytes()),
            bandRows,
            static_cast<uint16_t>(residentpanel::width()),
            feed};
  installed = display.setResidentTextSource(&source, replacePendingBaseline);
  if (!installed) return false;
  if (fontTableGeneration.load(std::memory_order_acquire) != fontGeneration) {
    display.setResidentTextSource(nullptr);
    installed = false;
    return false;
  }
  HeaderSample* header = nullptr;
#ifndef XP_HOME_BAND_TEST
  if (recording) header = &recording->status;
#endif
  for (auto* layer = statusLayers.get(); layer; layer = layer->next.get()) layer->commit(header);
#ifndef XP_HOME_BAND_TEST
  if (recording) {
    recording->planned = listPlan != nullptr;
    recording->operationDigest = operationSignature(recording->pixelDigest);
  }
#endif
  return true;
}
bool ListBandPresentation::borrow(Paint paint, void* owner, const XpUiCommand& command, XpUiRect clip,
                                  Release release) {
#ifndef XP_HOME_BAND_TEST
  if (recordingList()) return stamp(Ink::Both, paint, owner, command, clip, false, release);
#endif
  leaves[cursor].release = release;
  leaves[cursor].paint = paint;
  leaves[cursor].owner = owner;
  return true;
}

#endif
