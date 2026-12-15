#include "SdGlyphGuard.h"

#include <GfxRenderer.h>
#include <Utf8.h>
#include <fontIds.h>
#include <xp_sd_physical.h>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <set>
#include <string_view>
#include <tuple>
#include <vector>

extern "C" void xp_test_screen_glyphs(void (*)(int32_t, uint8_t, uint32_t, bool));

namespace {
// Tiny 1-bpp pixels keep the fixture about glyph selection. The advances
// differ from the built-in face used for speculative layout.
std::vector<uint8_t> makeFont(bool blankSpace = false, uint8_t ascender = 19) {
  constexpr uint32_t ranges[][2] = {{32, 255},        {0x301, 0x301},   {0x5d0, 0x5ea},  {0x2018, 0x2026},
                                    {0xac00, 0xd7a3}, {0xfb01, 0xfb01}, {0xfffd, 0xfffd}};
  std::vector<uint8_t> bytes(96);
  auto put = [&](size_t at, uint32_t n) {
    for (unsigned i = 0; i < 4; ++i) bytes[at + i] = n >> (8 * i);
  };
  std::memcpy(bytes.data(), "CPFONT", 6);
  bytes[8] = 4;
  bytes[12] = 2;
  unsigned count = 0;
  for (auto& range : ranges) {
    const auto at = bytes.size();
    bytes.resize(at + 12);
    put(at, range[0]);
    put(at + 4, range[1]);
    put(at + 8, count);
    count += range[1] - range[0] + 1;
  }
  for (int style : {0, 1}) {
    const int toc = 32 + style * 32;
    bytes[toc] = style;
    put(toc + 4, std::size(ranges));
    put(toc + 8, count);
    bytes[toc + 12] = 24;
    bytes[toc + 13] = ascender;
    bytes[toc + 23] = 1;
    put(toc + 24, 96);
  }
  for (auto& range : ranges)
    for (unsigned cp = range[0]; cp <= range[1]; ++cp) {
      const auto at = bytes.size();
      bytes.resize(at + 16);
      bytes[at] = 8;
      bytes[at + 1] = 1;
      put(at + 2, (cp >= 0xac00 ? 24 : 8 + cp % 6) * 16);
      if (blankSpace && cp == ' ') {
        bytes[at] = bytes[at + 1] = 0;
        continue;
      }
      bytes[at + 6] = 1;
      bytes[at + 8] = 1;
      put(at + 12, (at - 96 - 12 * std::size(ranges)) / 16);
    }
  const auto pair = bytes.size();
  bytes.resize(pair + 8);
  put(pair, ('f' << 16) | 'i');
  put(pair + 4, 0xfb01);
  bytes.resize(bytes.size() + count, 0x80);
  return bytes;
}
auto font = makeFont();
unsigned failedReads;
int readsLeft = -1;
bool readsForbidden;
using Key = std::tuple<int32_t, uint8_t, uint32_t>;
std::set<Key> admitted;
std::vector<Key> paint;
const char* screen;
int width;
size_t cases, pixels, keys, peak, errors, ligatures, rtl, ellipses;

void observe(int32_t id, uint8_t style, uint32_t cp, bool pixel) {
  if (pixel)
    paint.emplace_back(id, style, cp);
  else
    admitted.emplace(id, style, cp);
}
}  // namespace

extern "C" void xp_native_sd_handle_init(XpSdFileSlot* slot) { *slot = {}; }
extern "C" void xp_native_sd_handle_destroy(XpSdFileSlot*) {}
extern "C" int32_t xp_native_sd_directory_open(XpSdFileSlot* slot, const char* path) {
  *slot = {};
  slot->words[1] = !std::strcmp(path, "/.fonts");
  return slot->words[1] || !std::strcmp(path, "/.fonts/Guard");
}
extern "C" bool xp_native_sd_directory_next(XpSdFileSlot* slot, char* name, bool* dir, bool) {
  const auto index = slot->words[0]++;
  *dir = slot->words[1];
  if (index >= (*dir ? 1u : 3u)) return false;
  if (*dir)
    std::strcpy(name, "Guard");
  else
    std::snprintf(name, 128, "Guard_%u.cpfont", 8 + 2 * unsigned(index));
  return true;
}
extern "C" bool xp_native_sd_path_exists(const char*) { return true; }
extern "C" uint8_t xp_native_sd_file_open(XpSdFileSlot* slot, const char*, uint32_t* size) {
  slot->words[0] = 0;
  *size = font.size();
  return 1;
}
extern "C" int32_t xp_native_sd_file_read(XpSdFileSlot* slot, uint8_t* out, size_t n) {
  assert(!readsForbidden);
  if (readsLeft == 0) {
    ++failedReads;
    return -1;
  }
  if (readsLeft > 0) --readsLeft;
  auto& pos = slot->words[0];
  assert(n <= font.size() - pos);
  std::memcpy(out, font.data() + pos, n);
  pos += n;
  return n;
}
extern "C" uint8_t xp_native_sd_file_seek(XpSdFileSlot* slot, uint32_t pos) {
  assert(pos <= font.size());
  slot->words[0] = pos;
  return 1;
}
extern "C" void xp_native_sd_file_close(XpSdFileSlot*) {}

namespace sdGuard {
void shortFace() { font = makeFont(false, 16); }
void blankSpace(bool enabled) { font = makeFont(enabled); }
void forbidReads(bool enabled) { readsForbidden = enabled; }
void begin(GfxRenderer& renderer, const char* name, int w) {
  screen = name;
  width = w;
  const auto* owner = renderer.getFontMap().raw();
  constexpr int32_t ids[] = {SMALL_FONT_ID, UI_10_FONT_ID, UI_12_FONT_ID};
  if (!cases) assert(xp_sd_catalog_dirty(owner, XP_SD_DISCOVER, false));
  // Start cold so the speculative pass cannot bypass the sealed batches.
  assert(xp_sd_bind_ui(owner, "Guard", ids));
  admitted.clear();
  paint.clear();
  xp_test_screen_glyphs(observe);
}

void expectPaint(unsigned cp) {
  assert(std::any_of(paint.begin(), paint.end(), [&](const Key& k) { return std::get<2>(k) == cp; }));
}

void checkTitleEdge(const char* tail) {
  std::set<Key> allowed(paint.begin(), paint.end());
  auto* p = reinterpret_cast<const unsigned char*>(tail);
  for (unsigned i = 0; i < 2 && *p; ++i) allowed.emplace(UI_12_FONT_ID, 0, utf8NextCodepoint(&p));
  for (const auto& key : admitted) assert(allowed.count(key));
}

void failAfterReads(int count) {
  readsLeft = count;
  if (count >= 0) {
    xp_test_screen_glyphs(nullptr);
    failedReads = 0;
  } else {
    assert(failedReads == 1);
  }
}
void checkCoverage() { assert(peak == 512 && ligatures && rtl && ellipses); }

void finish() {
  xp_test_screen_glyphs(nullptr);
  if (paint.empty() || admitted.empty()) {
    std::fprintf(stderr, "%s width=%d admitted=%zu painted=%zu\n", screen, width, admitted.size(), paint.size());
    ++errors;
  }
  for (const auto& key : paint) {
    auto [id, style, cp] = key;
    ligatures += cp == 0xfb01;
    rtl += cp == 0x5d0;
    ellipses += cp == 0x2026;
    if (admitted.count(key)) continue;
    std::fprintf(stderr, "%s width=%d font=%d style=%u U+%04X missing from %zu admitted keys\n", screen, width, id,
                 style, cp, admitted.size());
    ++errors;
  }
  if (!std::strcmp(screen, "Library cuts") || !std::strcmp(screen, "Font picker") ||
      !std::strcmp(screen, "Status picker")) {
    std::set<Key> expected(paint.begin(), paint.end());
    expected.emplace(UI_12_FONT_ID, 0, 'H');
    if (!std::strcmp(screen, "Font picker")) expected.emplace(SMALL_FONT_ID, 0, '0');
    if (!std::strcmp(screen, "Status picker")) {
      for (char ch : std::string_view("0123456789%: APM")) expected.emplace(SMALL_FONT_ID, 0, ch);
    }
    assert(expected == admitted);
  }
  if (!std::strcmp(screen, "Full batch"))
    assert(admitted.size() == 512 && std::set<Key>(paint.begin(), paint.end()) == admitted);
  if (!std::strcmp(screen, "Boot") || !std::strcmp(screen, "Header") || !std::strcmp(screen, "Files dense") ||
      !std::strcmp(screen, "Library") || !std::strcmp(screen, "Home") || !std::strcmp(screen, "Cover Grid") ||
      !std::strcmp(screen, "File picker") || !std::strcmp(screen, "Settings") ||
      !std::strcmp(screen, "Settings section") || !std::strcmp(screen, "Chapter picker") ||
      !std::strcmp(screen, "Message popup") || !std::strcmp(screen, "Confirmation") ||
      !std::strcmp(screen, "StartupMessage") || !std::strcmp(screen, "Bookmarks") ||
      !std::strcmp(screen, "Clippings") || !std::strcmp(screen, "End of book")) {
    assert(admitted.size() < 512 && std::set<Key>(paint.begin(), paint.end()) == admitted);
    std::printf("%s: admitted=%zu painted=%zu\n", screen, admitted.size(), paint.size());
  }
  if (!std::strcmp(screen, "Network") || !std::strcmp(screen, "Keyboard") || !std::strcmp(screen, "Toolbar") ||
      !std::strcmp(screen, "Reader menu") || !std::strcmp(screen, "Menu percent")) {
    std::set<Key> expected(paint.begin(), paint.end());
    const int font = !std::strcmp(screen, "Keyboard")  ? SMALL_FONT_ID
                     : !std::strcmp(screen, "Toolbar") ? UI_12_FONT_ID
                                                       : UI_10_FONT_ID;
    expected.emplace(font, 0, ' ');
    if (!std::strcmp(screen, "Menu percent")) expected.emplace(font, 1, ' ');
    assert(expected == admitted);
  }
  if (cases == 0) std::printf("%s: admitted=%zu painted=%zu\n", screen, admitted.size(), paint.size());
  ++cases;
  pixels += paint.size();
  keys += admitted.size();
  peak = std::max(peak, admitted.size());
}

void summary() {
  std::printf("screens=%zu admitted=%zu peak=%zu paint=%zu errors=%zu\n", cases, keys, peak, pixels, errors);
  if (ligatures) std::printf("fi=%zu aleph=%zu ellipses=%zu\n", ligatures, rtl, ellipses);
  assert(!errors);
}
}  // namespace sdGuard
