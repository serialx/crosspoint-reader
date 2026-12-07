#pragma once

#include "xp_epub_session.h"
#include "xp_ui_boot.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct XpXtcStatus XpXtcStatus;
XpXtcStatus* xp_xtc_status_prepare(XpEpubStatusFacts*, const XpEpubStatus*, const XpUiXtcOverlay*);
typedef struct XpFrozenXtcStatus XpFrozenXtcStatus;
void xp_xtc_frozen_status_overlay(const XpFrozenXtcStatus*, const XpGlyphTarget*);
void xp_xtc_frozen_status_drop(XpFrozenXtcStatus*);
XpFrozenXtcStatus* xp_xtc_status_reproduce(const XpEpubStatusFacts*, const XpEpubStatus*, const XpUiXtcOverlay*,
                                           const XpPageTarget*);
void xp_xtc_status_commit(XpXtcStatus*, const XpEpubStatusFacts*);
void xp_xtc_status_overlay(const XpXtcStatus*, const XpGlyphTarget*);
void xp_xtc_status_drop(XpXtcStatus*);

#ifdef __cplusplus
}
#endif
