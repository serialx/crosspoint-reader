#pragma once

#include <xp_epub_session.h>

// Native layout operands used with the pinned SMALL_FONT_ID alphabet.
struct DefinitionBandHeader {
  XpUiRect band;
  int16_t inset, strip, glyphWidth, glyphHeight, gap;
  uint8_t left, centered, percentage;
  int32_t font;
};
struct DefinitionBand;
extern "C" {
DefinitionBand* xp_native_definition_band_prepare(const XpDefinitionPayloadStorage*, XpUiRect header, int32_t page,
                                                  int32_t pages, int32_t font, DefinitionBandHeader* style,
                                                  XpAppText* body);
void xp_native_definition_band_drop(DefinitionBand*);
void xp_native_definition_band_title(const DefinitionBand*);
void xp_native_definition_band_sample(const DefinitionBand*, uint16_t* percentage, bool* charging, char clock[10]);
void xp_native_definition_band_battery(const DefinitionBand*, int16_t x, uint16_t percentage, bool charging);
}
