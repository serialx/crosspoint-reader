#pragma once
#include "xp_page_paint.h"
#include "xp_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct XpStatusGlyphs XpStatusGlyphs;
typedef struct {
  int16_t width, top, height;
} XpStatusInk;
XpStatusGlyphs* xp_ui_status_glyphs(const XpLoadedFonts* fonts, int32_t font);
void xp_ui_status_glyphs_drop(XpStatusGlyphs*);
XpStatusInk xp_ui_status_ink(const XpStatusGlyphs*, const char* value);
void xp_ui_status_draw(const XpStatusGlyphs*, const char* value, const XpGlyphTarget* target, int32_t x, int32_t y);

typedef uint8_t XpSimpleScreen;
enum {
  XP_SIMPLE_KEYBOARD,
  XP_SIMPLE_SETTINGS_ROOT,
  XP_SIMPLE_NETWORK_MODES,
  XP_SIMPLE_DIALOG,
  XP_SIMPLE_WIFI,
  XP_SIMPLE_QR,
  XP_SIMPLE_PERCENT,
  XP_SIMPLE_READER_LIST,
  XP_SIMPLE_MESSAGE,
};

typedef struct {
  uint32_t header, footer;
  XpPageTarget* target;
  XpUiPaint* paint;
} XpSimpleChrome;

struct HeaderSample;
typedef struct {
  const void* owner;
  const void* context;
  const char* (*text)(const void*, const void*, uint32_t, uint8_t);
} XpReaderLabels;
typedef struct {
  const char* (*text)(void*, uint32_t);
  const struct HeaderSample* frozen;
  struct HeaderSample* observed;
  uint8_t kind;
  uint8_t flags;
  void* storage;
  XpReaderLabels labels;
  bool (*rebuild)(const void*, const void*, uint16_t, void*);
  void* delivery;
  uint16_t overlay_count;
} XpReaderListResources;

// The owner copies the descriptor and freezes the resources. Scene arrays remain borrowed through release.
void* xp_native_simple_band_prepare(XpSimpleScreen screen, const void* value, size_t length, const XpUiScene* scene,
                                    const XpUiPaint* resources, void* keyboard);
void xp_native_simple_band_release(void* owner);

// A successful capture is released before publication. Scene and title are borrowed for that call.
void* xp_native_simple_screen(XpSimpleScreen screen, const char* keyboardTitle, const XpUiScene* scene,
                              XpSimpleChrome* out);
void xp_native_simple_chrome(void* context, const XpUiCommand* command, XpUiRect clip);
void xp_native_simple_release(void* context);
#if defined(XP_FBF_COMPARE) && XP_FBF_COMPARE
// First bind scratch to collect text. Subsequent calls bind physical bands after a complete preparation.
uint8_t xp_native_simple_next_band(void* context, bool prepareText);
#endif

#ifdef __cplusplus
}
#endif
