#pragma once

#include <FreeInkUIGfxRenderer.h>

#if (FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3) || defined(XP_HOME_BAND_TEST)
// SDK metrics and text layout remain authoritative. Preserve bitmap inputs before
// GfxRendererTarget expands their scaling, polarity and element rotation into pixels.
class RecordingUiTarget : public freeink::ui::DrawTarget {
  using Rect = freeink::ui::Rect;
  using Paint = freeink::ui::Paint;
  using Point = freeink::ui::Point;
  using FontId = freeink::ui::FontId;
  using TextStyle = freeink::ui::TextStyle;
  freeink::ui::GfxRendererTarget& target;
  const GfxRenderer& renderer;

 protected:
  freeink::ui::GfxRendererTarget& native() { return target; }

 public:
  RecordingUiTarget(freeink::ui::GfxRendererTarget& target, const GfxRenderer& renderer)
      : target(target), renderer(renderer) {}
  Rect clipRect() const override { return target.clipRect(); }
  bool setClipRect(Rect r) override { return target.setClipRect(r); }
  freeink::ui::Size measureText(FontId font, const char* value, TextStyle style) const override {
    return target.measureText(font, value, style);
  }
  int16_t lineHeight(FontId font) const override { return target.lineHeight(font); }
  Rect inkBounds(FontId font, const char* value, TextStyle style) const override {
    return target.inkBounds(font, value, style);
  }
  void text(Rect r, const char* value, TextStyle style) override { target.text(r, value, style); }
  void fill(Rect r, Paint paint, uint8_t radius, uint8_t corners) override {
    if (paint.kind == freeink::ui::PaintKind::Bitmap)
      bitmap(r, paint.bitmap.bitmap, paint.bitmap.mode, Paint::solid(freeink::ui::Color::Black),
             freeink::ui::Rotation::None);
    else
      target.fill(r, paint, radius, corners);
  }
  void stroke(Rect r, Paint p, uint8_t w, uint8_t radius, uint8_t corners) override {
    target.stroke(r, p, w, radius, corners);
  }
  void line(Point a, Point b, uint8_t w, Paint p) override { target.line(a, b, w, p); }
  void triangle(Point a, Point b, Point c, Paint p) override { target.triangle(a, b, c, p); }
  void bitmap(Rect r, freeink::ui::BitmapRef b, freeink::ui::BitmapMode mode, Paint foreground,
              freeink::ui::Rotation rotation) override {
    namespace fui = freeink::ui;
    if (!b || r.empty() || (b.format != fui::BitmapFormat::BW1 && b.format != fui::BitmapFormat::Mask1)) return;
    const uint8_t flags = (b.format == fui::BitmapFormat::Mask1) | ((foreground.color == fui::Color::White) << 1);
    const XpPlanImage image{b.data,   {r.x, r.y, r.width, r.height}, b.width,
                            b.height, static_cast<uint8_t>(mode),    static_cast<uint8_t>(rotation),
                            flags};
    if (!renderer.recordUiImage(image)) target.bitmap(r, b, mode, foreground, rotation);
  }
};
#endif
