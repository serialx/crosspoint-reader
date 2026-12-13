#pragma once

class GfxRenderer;

namespace sdGuard {
void begin(GfxRenderer&, const char* name, int width);
void finish();
void expectPaint(unsigned cp);
void checkCoverage();
void summary();
}  // namespace sdGuard
