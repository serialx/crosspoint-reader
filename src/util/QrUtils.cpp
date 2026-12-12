#include "QrUtils.h"

#include <Memory.h>
#include <qrcode.h>
#include <xp_ffi.h>

#include "Logging.h"
namespace {
bool encode(void* context, const uint8_t* text, size_t len, uint8_t version, uint8_t* modules) {
  const auto sizes = qrcode_getScratchSizes(version, ECC_LOW);
  const size_t bytes = sizes.codewords + sizes.functionGrid + sizes.errorCorrection;
  const auto scratch = makeUniqueNoThrow<uint8_t[]>(bytes);
  if (!scratch) {
    if (context) *static_cast<bool*>(context) = true;
    LOG_ERR("QR", "Failed to allocate QR scratch (%u bytes)", static_cast<unsigned>(bytes));
    return false;
  }
  QRCode code;
  return qrcode_initBytes(&code, modules, version, ECC_LOW, const_cast<uint8_t*>(text), static_cast<uint16_t>(len),
                          scratch.get(), scratch.get() + sizes.codewords,
                          scratch.get() + sizes.codewords + sizes.functionGrid) == 0;
}
// cppcheck-suppress constParameterCallback // The Rust C ABI requires a mutable void context.
void draw(void* context, int32_t x, int32_t y, int32_t size) {
  static_cast<const GfxRenderer*>(context)->fillRect(x, y, size, size, true);
}
}  // namespace
bool QrUtils::encodeQrBitmap(const std::string& text, uint8_t* bitmap, size_t capacity, uint8_t& modules) {
  return xp_assets_qr_bitmap(reinterpret_cast<const uint8_t*>(text.data()), text.size(), bitmap, capacity, &modules,
                             nullptr, encode);
}
void QrUtils::drawQrCode(const GfxRenderer& renderer, const Rect& bounds, const std::string& text) {
  drawQrBytes(renderer, bounds, reinterpret_cast<const uint8_t*>(text.data()), text.size());
}
void QrUtils::drawQrBytes(const GfxRenderer& renderer, const Rect& bounds, const uint8_t* text, size_t textLength) {
  uint8_t version = 0;
  size_t length = 0;
  const size_t bytes = xp_assets_qr_plan(text, textLength, &version, &length);
  const auto bitmap = makeUniqueNoThrow<uint8_t[]>(bytes);
  if (!bitmap) {
    LOG_ERR("QR", "Failed to allocate QR bitmap (%u bytes)", static_cast<unsigned>(bytes));
    return;
  }
  uint8_t size = 0;
  bool scratchAllocationFailed = false;
  if (!xp_assets_qr_bitmap(text, textLength, bitmap.get(), bytes, &size, &scratchAllocationFailed, encode)) {
    if (!scratchAllocationFailed) LOG_ERR("QR", "Text too large for QR Code version %d", version);
    return;
  }
  xp_assets_qr_draw(bitmap.get(), bytes, size, bounds.x, bounds.y, bounds.width, bounds.height,
                    const_cast<GfxRenderer*>(&renderer), draw);
}

#if (FREEINK_DRIVER_UC8253_X3 && CONFIG_IDF_TARGET_ESP32C3) || defined(XP_HOME_BAND_TEST)
#include "components/ListBandPresentation.h"

bool QrUtils::makeModules(const uint8_t* data, size_t count, std::unique_ptr<uint8_t[]>& bits, size_t& bytes,
                          uint8_t& modules) {
  uint8_t version = 0;
  size_t length = 0;
  bytes = xp_assets_qr_plan(data, count, &version, &length);
  bits = makeUniqueNoThrow<uint8_t[]>(bytes);
  return bits && xp_assets_qr_bitmap(data, count, bits.get(), bytes, &modules, nullptr, encode);
}

static bool prepareQr(ListBandPresentation& presentation, GfxRenderer& renderer, const uint8_t* data, size_t count,
                      const XpUiCommand& command, XpUiRect clip, bool detached) {
  struct Bitmap {
    GfxRenderer& renderer;
    std::unique_ptr<uint8_t[]> bits;
    size_t bytes = 0;
    uint8_t modules = 0;
  };
  auto qr = makeUniqueNoThrow<Bitmap>(renderer);
  if (!qr) return false;
  if (!QrUtils::makeModules(data, count, qr->bits, qr->bytes, qr->modules)) return false;
#ifndef XP_HOME_BAND_TEST
  if (presentation.recordingList())
    return presentation.qrModules(command.rect, clip, qr->bits.get(), qr->bytes, qr->modules);
#endif
  auto paint = [](void* p, const XpGlyphTarget*, const XpUiCommand* c, XpUiRect) {
    const auto& qr = *static_cast<Bitmap*>(p);
    const auto& r = c->rect;
    xp_assets_qr_draw(qr.bits.get(), qr.bytes, qr.modules, r.x, r.y, r.w, r.h, &qr.renderer, draw);
  };
  if (detached) return presentation.stamp(ListBandPresentation::Ink::Black, paint, qr.get(), command, clip);
  return presentation.borrow(paint, qr.release(), command, clip, [](void* p) { delete static_cast<Bitmap*>(p); });
}
bool QrUtils::freeze(ListBandPresentation& frame, GfxRenderer& renderer, const uint8_t* data, size_t size,
                     const XpUiCommand& command, XpUiRect clip) {
  return prepareQr(frame, renderer, data, size, command, clip, false);
}

bool QrUtils::freezeForReplay(ListBandPresentation& frame, GfxRenderer& renderer, const uint8_t* data, size_t size,
                              const XpUiCommand& command, XpUiRect clip) {
  return prepareQr(frame, renderer, data, size, command, clip, true);
}
#endif
