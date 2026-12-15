#pragma once
#include <xp_font_registry.h>

#include "EpdFont.h"

class EpdFontFamily {
 public:
  // Bitmask of text style flags carried per-word through layout and serialized in page cache.
  // Bits 0-1 select the font variant (BOLD/ITALIC); bits 2-5 are decoration/positioning overlays
  // applied at render time without changing the underlying font. getFont() ignores all bits
  // above bit 1 so decorations compose freely with bold/italic (e.g. BOLD | UNDERLINE | SUP).
  enum Style : uint8_t {
    REGULAR = 0,
    BOLD = 1,
    ITALIC = 2,
    BOLD_ITALIC = 3,
    UNDERLINE = 4,       // drawn as a line below baseline by the page renderer
    STRIKETHROUGH = 8,   // drawn as a line through midline by the page renderer
    SUP = 16,            // superscript: glyph scaled 50%, raised ~40% of ascender
    SUB = 32,            // subscript: glyph scaled 50%, lowered ~25% of ascender
    RUBY_CONTINUE = 64,  // Group ruby follower marker (used internally by Epub layout)
    SMALL_CAPS = 128,    // lowercase letters drawn as capitals from a smaller font size
  };
  static constexpr uint8_t TEXT_DECORATION_MASK = static_cast<uint8_t>(UNDERLINE | STRIKETHROUGH);

  explicit EpdFontFamily(const EpdFont* regular, const EpdFont* bold = nullptr, const EpdFont* italic = nullptr,
                         const EpdFont* boldItalic = nullptr)
      : EpdFontFamily(0, regular, bold, italic, boldItalic) {}
  EpdFontFamily(uint16_t points, const EpdFont* regular, const EpdFont* bold = nullptr, const EpdFont* italic = nullptr,
                const EpdFont* boldItalic = nullptr)
      : points(points), regular(regular), bold(bold), italic(italic), boldItalic(boldItalic) {}
  ~EpdFontFamily() = default;
  void getTextDimensions(const char* string, int* w, int* h, Style style = REGULAR) const;
  const EpdFontData* getData(Style style = REGULAR) const;
  // Slots alias EpdFont::data cells; their owners stay at stable addresses until unregister.
  XpRegisteredFont registration(int id) const {
    static_assert(sizeof(EpdFont) == sizeof(const EpdFontData*));
    static_assert(offsetof(EpdFont, data) == 0);
    return {id,
            {reinterpret_cast<const void* const*>(regular), reinterpret_cast<const void* const*>(bold),
             reinterpret_cast<const void* const*>(italic), reinterpret_cast<const void* const*>(boldItalic)},
            0,
            points};
  }
  // The EpdFont owner is stable during a synchronous draw; its tables may change.
  const EpdFontData* const* getDataSlot(Style style) const { return &getFont(style)->data; }
  const EpdGlyph* getGlyph(uint32_t cp, EpdGlyph& decoded, Style style = REGULAR) const {
    return getFont(style)->getGlyph(cp, decoded);
  }
  const EpdGlyph* getGlyph(uint32_t cp, Style style = REGULAR) const;
  const EpdGlyph* getGlyphMetrics(uint32_t cp, EpdGlyph& scratch, Style style = REGULAR) const {
    return getFont(style)->getGlyphMetrics(cp, scratch);
  }
  /// Returns true if the resolved style's font can render `cp` directly
  /// (interval coverage only — see EpdFont::hasCodepoint).
  bool hasCodepoint(uint32_t cp, Style style = REGULAR) const;
  int8_t getKerning(uint32_t leftCp, uint32_t rightCp, Style style = REGULAR) const;
  uint32_t applyLigatures(uint32_t cp, const char*& text, Style style = REGULAR) const;
  static constexpr bool hasTextDecoration(const Style style) {
    return (static_cast<uint8_t>(style) & TEXT_DECORATION_MASK) != 0;
  }

 private:
  uint16_t points;
  const EpdFont* regular;
  const EpdFont* bold;
  const EpdFont* italic;
  const EpdFont* boldItalic;

  const EpdFont* getFont(Style style) const;
};
