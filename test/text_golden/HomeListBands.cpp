#include <BoardConfig.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <FreeInkUIIcon.h>
#include <Memory.h>
#include <PreparedGfxTarget.h>
#include <builtinFonts/all.h>
#include <fontIds.h>
#include <xp_hal.h>
#include <xp_simple_screen.h>
#include <xp_ui_boot.h>
#include <xp_ui_home.h>

#include <cassert>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include "../panel_reference/BandPaint.h"
#include "ScreenHeap.h"
#include "Trace.h"
#include "components/HeaderBackTapTarget.h"
#include "components/ListBandPresentation.h"
#include "components/PreparedHeader.h"
#include "components/UIScale.h"
#include "components/icons/headerIcons.h"
#include "components/themes/lyra/Lyra3CoversTheme.h"
#include "components/themes/roundedraff/RoundedRaffTheme.h"
#include "images/Logo120.h"

namespace fui = freeink::ui;
#include "HeaderFixtureHardware.h"
#include "LegacyChrome.inc"
#include "clock_methods.inc"
constexpr int cornerRadius = 6, hPaddingInSelection = 8, kBottomRadius = 15, kGuideFontId = SMALL_FONT_ID;
#include "theme_footers.inc"

static const struct {
  int homeThemeKind() const { return 0; }
} headerTheme;
#define GUI headerTheme
#include "screen_header.inc"
#undef GUI

HalDisplay display;
void textGoldenGlyph(const EpdFontFamily&, uint32_t, int, int, EpdFontFamily::Style) {}
void textGoldenScaled(int, uint32_t, int, int, EpdFontFamily::Style) {}

namespace {
struct Fixture {
  GfxRenderer renderer{display};
  std::map<uint32_t, std::string> labels;
  bool valid = true;
  bool boot = false;
  const char* testTitle = nullptr;
  const char* trailing = nullptr;
  size_t freezes = 0;

  unsigned theme = 0;
  static bool header(uint32_t id) {
    return id == 0x80000001u || (id >= XP_UI_FILE_HEADER_FOLDER && id <= XP_UI_FILE_HEADER_PICKER) ||
           id == XP_UI_LIBRARY_HEADER;
  }
  static bool footer(uint32_t id) { return id == 0x80000002u || id == XP_UI_FILE_FOOTER || id == XP_UI_LIBRARY_FOOTER; }
  const char* title(uint32_t id) const {
    if (testTitle) return testTitle;
    if (id == 0x80000001u) return theme == 3 ? "Current book" : nullptr;
    return id == XP_UI_FILE_HEADER_PICKER ? "Select firmware file" : id == XP_UI_LIBRARY_HEADER ? "Library" : "Books";
  }
  void hints(bool legacy) {
    const auto paint = theme == 0   ? (legacy ? legacyDrawButtonHints : drawBaseHints)
                       : theme == 3 ? RoundedRaffThemeDrawButtonHints
                                    : LyraThemeDrawButtonHints;
    paint(renderer, "Back", "Select", "Up", "Down");
  }
  static void resetClock() { halClock.reset(); }
  const char* label(uint32_t id) const {
    auto i = labels.find(id);
    return i == labels.end() ? "An actual row with a wrapped title" : i->second.c_str();
  }
  static void resource(void* ctx, const XpGlyphTarget*, const XpUiCommand* c, XpUiRect clip) {
    auto& self = *static_cast<Fixture*>(ctx);
    auto& r = self.renderer;
    if (self.boot && c->resource == XP_UI_BOOT_LOGO) {
      r.drawImage(Logo120, c->rect.x, c->rect.y, c->rect.w, c->rect.h);
      return;
    }
    if (header(c->resource)) {
      resetClock();
      const auto b = c->rect;
      legacyDrawHeader(r, Rect{b.x, b.y, b.w, b.h}, self.title(c->resource), self.trailing, c->resource != 0x80000001u);
      return;
    }
    if (footer(c->resource)) {
      self.hints(true);
      return;
    }
    if (c->kind == XP_UI_TEXT_HANDLE || c->kind == XP_UI_HINT_TEXT) {
      r.drawUiText(*c, clip, self.label(c->resource));
      return;
    }
    // The fixture draws directly through the renderer, so apply the scene clip to partly visible rows.
    const auto previous = r.getClipRect();
    r.setClipRect(clip.x, clip.y, clip.w, clip.h);
    // Two inks exercise compositing over the selection and over previously drawn art.
    const auto rect = c->rect;
    r.fillRect(rect.x, rect.y, std::max<int>(1, rect.w), std::max<int>(1, rect.h), false);
    r.drawLine(rect.x, rect.y, rect.x + rect.w - 1, rect.y + rect.h - 1);
    r.setClipRect(previous[0], previous[1], previous[2], previous[3]);
  }
  static bool freeze(void* ctx, ListBandPresentation& frame, const XpUiCommand& c, XpUiRect clip) {
    auto& self = *static_cast<Fixture*>(ctx);
    ++self.freezes;
    if (self.boot && c.resource == XP_UI_BOOT_LOGO) {
      return frame.stamp(resource, ctx, c, clip);
    }
    if (header(c.resource))
      return frame.screenHeader(c, clip, self.title(c.resource), self.trailing, c.resource != 0x80000001u);
    if (footer(c.resource)) {
      return frame.stamp(
          [](void* p, const XpGlyphTarget*, const XpUiCommand*, XpUiRect) { static_cast<Fixture*>(p)->hints(false); },
          ctx, c, clip, [](void*) {});
    }
    if (c.kind == XP_UI_TEXT_HANDLE || c.kind == XP_UI_HINT_TEXT) return frame.text(c, clip, self.label(c.resource));
    return frame.stamp(resource, ctx, c, clip);
  }
  XpUiPaint bindings() {
    return {this, nullptr, nullptr,
            [](void* ctx, uint32_t, uint32_t g) -> uint8_t { return g == 1 && static_cast<Fixture*>(ctx)->valid; },
            resource};
  }
  void compareInvertedList(const XpUiScene& scene) {
    const auto source = bindings();
    display.inverted = true;
    assert(renderer.drawUiScene(scene, &source));
    const auto logical = display.pixels;
    resetClock();
    display.pixels.fill(0x51);
    const auto untouched = display.pixels;
    {
      ListBandPresentation frame(renderer, scene);
      assert(frame.prepare(source, freeze, true) && frame.install());
      auto& resident = *display.source;
      for (unsigned repeat = 0; repeat < 2; ++repeat) {
        for (int first = 480; first >= 0; first -= resident.rows) {
          const int rows = std::min<int>(resident.rows, display.DISPLAY_HEIGHT - first);
          assert(resident.paint(resident.ctx, resident.scratch, first, rows) == XP_DISPLAY_OK);
          const size_t offset = first * display.DISPLAY_WIDTH_BYTES;
          for (int i = 0; i < rows * display.DISPLAY_WIDTH_BYTES; ++i) {
            assert(resident.scratch[i] == static_cast<uint8_t>(~logical[offset + i]));
          }
        }
        assert(display.pixels == untouched);
      }
    }
    ListBandPresentation stale(renderer, scene);
    assert(stale.prepare(source, freeze, true));
    display.inverted = false;
    assert(!stale.install() && !display.source);
  }
  void compare(const XpUiScene& scene, bool faults) {
    const auto bindings = this->bindings();
    assert(renderer.drawUiScene(scene, &bindings));
    const auto oracle = display.pixels;
    resetClock();
    display.pixels.fill(0xba);
    const auto previous = display.pixels;
    size_t attempts;
    {
      screenHeap::beginSource(SIZE_MAX);
      auto owner = makeUniqueNoThrow<ListBandPresentation>(renderer, scene);
      assert(owner);
      auto& frame = *owner;
      assert(frame.prepare(bindings, freeze));
      const auto polls = gpio.samples;
      assert(frame.install() && display.source);
      attempts = screenHeap::endSource();
      assert(display.pixels == previous);
      const auto before = freezes;
      checkBandPaint(oracle, display.DISPLAY_HEIGHT, display.DISPLAY_WIDTH_BYTES, 0x93,
                     [&](uint8_t* dest, int first, int rows) {
                       screenHeap::beginBand();
                       assert(frame.paintRows(dest, first, rows));
                       screenHeap::endBand();
                     });
      assert(freezes == before && display.pixels == previous && gpio.samples == polls);
    }
    assert(!display.source);
    if (!faults) return;
    assert(attempts >= 2);
    for (size_t denied = 0; denied < attempts; ++denied) {
      const auto polls = gpio.samples;
      screenHeap::beginSource(denied);
      auto owner = makeUniqueNoThrow<ListBandPresentation>(renderer, scene);
      if (owner) {
        if (owner->prepare(bindings, freeze)) {
          // A refused item can leave a replayable prefix, starting with the scene clear.
          assert(owner->install());
          auto prefix = previous;
          assert(owner->paintRows(prefix.data(), 0, display.DISPLAY_HEIGHT));
          auto again = oracle;
          assert(owner->paintRows(again.data(), 0, display.DISPLAY_HEIGHT));
          assert(prefix == again);
        } else {
          assert(!owner->install());
        }
      }
      assert(screenHeap::endSource() > denied && gpio.samples - polls <= 1);
      owner.reset();
      screenHeap::requireReleased();
      assert(!display.source && display.pixels == previous);
      assert(renderer.drawUiScene(scene, &bindings) && display.pixels == oracle);
      display.pixels = previous;
      valid = false;
      assert(!renderer.drawUiScene(scene, &bindings) && display.pixels == previous);
      valid = true;
    }
    display.refuseInstall = true;
    {
      ListBandPresentation frame(renderer, scene);
      assert(frame.prepare(bindings, freeze));
      const auto polls = gpio.samples;
      assert(!frame.install() && gpio.samples == polls);
    }
    assert(!display.source && display.pixels == previous);
    display.refuseInstall = false;
    display.onInstall = [] { ++fontTableGeneration; };
    {
      ListBandPresentation frame(renderer, scene);
      assert(frame.prepare(bindings, freeze));
      const auto polls = gpio.samples;
      assert(!frame.install() && !display.source && gpio.samples == polls);
    }
    display.onInstall = nullptr;
    {
      ListBandPresentation frame(renderer, scene);
      assert(frame.prepare(bindings, freeze));
      ++fontTableGeneration;
      assert(!frame.install() && !display.source && display.pixels == previous);
    }
    valid = false;
    ListBandPresentation rejected(renderer, scene);
    assert(!rejected.prepare(bindings, freeze) && !renderer.drawUiScene(scene, &bindings));
    assert(!display.source && display.pixels == previous);
    valid = true;
    assert(renderer.drawUiScene(scene, &bindings) && display.pixels == oracle);
  }
};

void setHeaderTheme(const ThemeMetrics& metrics) {
  UITheme::metrics = &metrics;
  auto& tokens = fixtureHeaderTokens();
  tokens.headerSidePadding = metrics.headerSidePadding;
  tokens.headerUnderline = metrics.headerUnderlineSize;
  tokens.headerTitleAlign = static_cast<fui::TextAlign>(metrics.headerTitleAlign);
}

void committedHeader(Fixture& f) {
  setHeaderTheme(BaseMetrics::values);
  XpUiCommand commands[2]{};
  commands[0].kind = XP_UI_CLEAR;
  commands[1].kind = XP_UI_BITMAP;
  commands[1].resource = XP_UI_LIBRARY_HEADER;
  commands[1].generation = 1;
  commands[1].rect = {0, 0, int16_t(f.renderer.getScreenWidth()), int16_t(UITheme::metrics->headerHeight)};
  const XpUiScene scene{commands, nullptr, nullptr, 1, 2, 0, 0, XP_UI_FAST, 0};
  // A short band forces the title and trailing text to share the strip with changing sensor labels.
  f.testTitle = "A long title across the clock and the battery reserve";
  f.trailing = "2/3";
  commands[1].rect.w = 340;
  commands[1].rect.h = 36;
  for (const auto* theme : {&BaseMetrics::values, &LyraMetrics::values, &RoundedRaffMetrics::values}) {
    auto metrics = *theme;
    setHeaderTheme(metrics);
    for (int side : {0, 1}) {
      metrics.headerBatterySide = side;
      for (unsigned level = 0; level <= 100; ++level) {
        powerManager.percent = level;
        for (bool charging : {false, true}) {
          gpio.charging = charging;
          SETTINGS.clockShowInHeader = true;
          SETTINGS.clockFormat = charging;
          halClock.valid = level != 1;
          f.compare(scene, level == 100 && charging && side == 0);
        }
      }
    }
  }
  setHeaderTheme(RoundedRaffMetrics::values);
  // Move the RTC across a minute boundary between the two uploads.
  SETTINGS.clockFormat = 0;
  halClock.valid = true;
  const auto bindings = f.bindings();
  auto upload = [&](int minute) {
    halClock.fixedMinute = minute;
    assert(f.renderer.drawUiScene(scene, &bindings));
    const auto expected = display.pixels;
    halClock.reset();
    powerManager.samples = gpio.samples = 0;
    ListBandPresentation frame(f.renderer, scene);
    assert(frame.prepare(bindings, Fixture::freeze) && frame.install());
    auto& source = *display.source;
    for (int pass = 0; pass < 2; ++pass) {
      halClock.fixedMinute = minute + pass;
      for (int first = residentpanel::first(); first >= 0; first -= source.rows) {
        const int rows = std::min<int>(source.rows, display.DISPLAY_HEIGHT - first);
        assert(source.paint(source.ctx, source.scratch, first, rows) == XP_DISPLAY_OK);
        assert(!memcmp(source.scratch, expected.data() + first * display.DISPLAY_WIDTH_BYTES,
                       rows * display.DISPLAY_WIDTH_BYTES));
      }
    }
    assert(halClock.samples == 1 && powerManager.samples == 1 && gpio.samples == 1);
    return expected;
  };
  const auto before = upload(599);
  assert(upload(600) != before);
  f.renderer.setClipRect(16, 0, 180, 36);
  for (const char* title : {"A", "A changing title too long for this narrow header"}) {
    f.testTitle = title;
    f.compare(scene, false);
  }
  f.renderer.setClipRect(0, 0, f.renderer.getScreenWidth(), f.renderer.getScreenHeight());
  for (unsigned minute = 0; minute < 24 * 60; ++minute) {
    halClock.fixedMinute = minute;
    for (bool twelve : {false, true}) {
      SETTINGS.clockFormat = twelve;
      f.compare(scene, false);
    }
  }
  halClock.fixedMinute = -1;
  f.testTitle = nullptr;
  f.trailing = nullptr;
  setHeaderTheme(BaseMetrics::values);
  halClock.valid = true;
  SETTINGS.clockFormat = 0;
  powerManager.percent = 63;
  SETTINGS.clockShowInHeader = true;
}

void splash(Fixture& f) {
  f.boot = true;
  f.labels = {{XP_UI_BOOT_VERSION, "1.2.3"}, {XP_UI_BOOT_TITLE, "CrossPoint"}, {XP_UI_BOOT_SUBTITLE, "Booting…"}};
  XpUiCommand commands[5]{};
  XpUiBuffer buffer{commands, nullptr, 5, 0};
  XpUiBootLayout layout{};
  layout.view = XP_UI_BOOT_SPLASH;
  layout.refresh = XP_UI_FAST;
  layout.screen = {0, 0, int16_t(f.renderer.getScreenWidth()), int16_t(f.renderer.getScreenHeight())};
  layout.title_font = UI_10_FONT_ID;
  layout.small_font = SMALL_FONT_ID;
  layout.line_height = f.renderer.getLineHeight(UI_10_FONT_ID);
  const XpUiBootMetrics metrics{&f, [](void* p, uint32_t id, int32_t font, uint8_t style) -> int32_t {
                                  auto& owner = *static_cast<Fixture*>(p);
                                  return owner.renderer.getTextWidth(font, owner.label(id),
                                                                     EpdFontFamily::Style(style));
                                }};
  XpUiScene scene{};
  assert(xp_ui_boot_view(&layout, &metrics, &buffer, &scene));
  f.compare(scene, true);
  f.boot = false;
}

void home(Fixture& f, const char* file, int w) {
  std::ifstream source(file);
  std::string line;
  unsigned matched = 0;
  while (std::getline(source, line)) {
    std::istringstream header(line);
    std::string sceneName;
    unsigned count;
    int width, theme, books;
    assert(header >> sceneName >> width >> theme >> books >> count);
    assert(sceneName == "scene" && count <= XP_UI_MAX_COMMANDS);
    std::vector<XpUiCommand> commands(count);
    f.labels.clear();
    for (auto& c : commands) {
      assert(std::getline(source, line));
      auto cut = line.find('|');
      std::istringstream row(line.substr(0, cut));
      unsigned kind, paint, radius, stroke, style, align, lines, corners;
      assert(row >> kind >> c.rect.x >> c.rect.y >> c.rect.w >> c.rect.h >> c.resource >> c.generation >> c.font >>
             paint >> radius >> stroke >> style >> align >> lines >> corners);
      c.kind = kind;
      c.paint = paint;
      c.radius = radius;
      c.width = stroke;
      c.style = style;
      c.align = align;
      c.max_lines = lines;
      c.corners = corners;
      if (kind == XP_UI_TEXT_HANDLE || kind == XP_UI_HINT_TEXT) f.labels[c.resource] = line.substr(cut + 1);
    }
    if (w != width) continue;
    f.theme = theme;
    const ThemeMetrics* metrics[] = {&BaseMetrics::values, &LyraMetrics::values, &Lyra3CoversMetrics::values,
                                     &RoundedRaffMetrics::values};
    setHeaderTheme(*metrics[theme]);
    const XpUiScene scene{commands.data(), nullptr, nullptr, 1, static_cast<uint16_t>(count), 0, 0, XP_UI_FAST, 0};
    f.compare(scene, !theme && !books);
    ++matched;
  }
  assert(matched == 12);
}

void lists(Fixture& f) {
  f.theme = 0;
  setHeaderTheme(BaseMetrics::values);
  const auto w = static_cast<int16_t>(f.renderer.getScreenWidth()),
             h = static_cast<int16_t>(f.renderer.getScreenHeight());
  XpUiReaderTheme theme{};
  theme.screen = theme.safe = {0, 0, w, h};
  theme.body_font = theme.small_font = theme.title_font = theme.help_font = UI_10_FONT_ID;
  theme.row_min = 48;
  theme.row_gap = 6;
  theme.row_padding = 8;
  theme.header_height = 64;
  theme.spacing = 6;
  theme.scroll_width = 4;
  XpUiCommand commands[XP_UI_MAX_COMMANDS]{};
  const XpUiBuffer buffer{commands, nullptr, XP_UI_MAX_COMMANDS, 0};
  XpUiHomeListHits hits{};
  const XpUiHomeRows rows{nullptr,
                          [](void*, uint16_t, uint16_t) -> uint8_t { return 1; },
                          [](void*, uint16_t i, XpUiHomeRow* row) -> uint8_t {
                            *row = {uint32_t(i) + 1, 40, 0, 50, uint32_t(i % 3 ? 0 : 60), 24, 0};
                            return 1;
                          },
                          [](void*, uint32_t, int32_t, uint8_t) -> int32_t { return 72; },
                          [](void*, uint32_t, int32_t, uint8_t, uint8_t, int16_t) -> int32_t { return 18; },
                          [](void*, int32_t) -> int32_t { return 18; },
                          reinterpret_cast<const uint8_t*>("/Books"),
                          6,
                          [](void*, int32_t, uint16_t, uint8_t) -> uint8_t { return 1; }};
  f.labels.clear();
  for (unsigned picker : {0, 1})
    for (unsigned books : {0, 12}) {
      XpUiFileState file{};
      xp_ui_file_init(&file, picker);
      XpUiFileLayout layout{theme, 48, 10, 0};
      XpUiFileFacts facts{};
      facts.count = books;
      facts.root = !picker;
      XpUiFileFeedback feedback{};
      XpUiScene scene{};
      assert(xp_ui_file_view(&file, &facts, &layout, &rows, &buffer, &feedback, &hits, &scene) == XP_UI_HOME_VIEW_OK);
      f.compare(scene, !books);
      f.compareInvertedList(scene);
    }
  for (unsigned variant = 0; variant < 6; ++variant) {
    XpUiLibraryState state{};
    xp_ui_library_init(&state);
    state.active_tab = variant % 3;
    state.collapsed = variant == 2;
    state.queried = variant == 3 || variant == 5;
    state.degraded = variant == 4;
    XpUiLibraryFacts facts{};
    facts.count = facts.books = variant < 3 ? 12 : 0;
    XpUiLibraryLayout layout{};
    layout.theme = theme;
    layout.content = theme.safe;
    layout.hints_height = 48;
    layout.tabs = {theme.screen, theme.safe, theme.body_font, theme.small_font, 40, 6, 12, 1, 6, 0, 0, 4, 0, {}};
    XpUiLibraryFeedback feedback{};
    XpUiScene scene{};
    assert(xp_ui_library_view(&state, &facts, &layout, &rows, &buffer, &feedback, &hits, &scene) == XP_UI_HOME_VIEW_OK);
    f.compare(scene, !facts.books);
    f.compareInvertedList(scene);
  }
}
}  // namespace

int main(int argc, char** argv) {
  assert(argc == 2);
  Fixture f;
  f.renderer.begin();
  static EpdFont regular(&ubuntu_10_regular), bold(&ubuntu_10_bold);
  for (int id : {8, 10, 12, UI_10_FONT_ID, UI_12_FONT_ID, SMALL_FONT_ID})
    f.renderer.insertFont(id, EpdFontFamily(&regular, &bold));
  FontDecompressor decompressor;
  assert(decompressor.init());
  FontCacheManager cache(f.renderer.getFontMap(), f.renderer.getSdCardFonts(), f.renderer.getTtfFonts());
  cache.setFontDecompressor(&decompressor);
  f.renderer.setFontCacheManager(&cache);
  for (int orientation = 0; orientation < 4; ++orientation) {
    f.renderer.setOrientation(static_cast<GfxRenderer::Orientation>(orientation));
    f.renderer.setClipRect(0, 0, f.renderer.getScreenWidth(), f.renderer.getScreenHeight());
    splash(f);
    committedHeader(f);
    for (bool charging : {false, true}) {
      gpio.charging = charging;
      home(f, argv[1], f.renderer.getScreenWidth());
      lists(f);
    }
  }
}
