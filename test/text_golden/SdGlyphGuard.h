#pragma once

class GfxRenderer;

namespace sdGuard {
void begin(GfxRenderer&, const char* name, int width);
void finish();
void expectPaint(unsigned cp);
void checkTitleEdge(const char* tail);
void failAfterReads(int count);
void shortFace();
void blankSpace(bool enabled);
void forbidReads(bool enabled);
void checkCoverage();
void summary();
}  // namespace sdGuard
