#pragma once
#include <xp_ui_text_settings.h>

#include <memory>

#include "components/themes/BaseTheme.h"
class GfxRenderer;
class Page;
namespace textsettings {
struct PreviewLayout {
  PreviewLayout();
  ~PreviewLayout();
  std::unique_ptr<Page> page;
  XpUiTextPreviewKey key{};
};
struct Preview {
  XpUiTextPreviewKey key{};
  XpUiTextPreviewGeometry geometry{};
  int lineHeight = 0;
  const Page* page = nullptr;
  Preview(const GfxRenderer&, int padding, int labelGap, Rect bounds);
  void layOut(const GfxRenderer&, PreviewLayout&);
  void drawCaption(const GfxRenderer&, const char* caption) const;
  bool drawPage(GfxRenderer&) const;
};
void renderPreview(GfxRenderer&, PreviewLayout&, int previewPadding, int labelGap, Rect bounds, const char* caption);
}  // namespace textsettings
