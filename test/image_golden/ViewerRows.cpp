#include <xp_ffi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "../panel_reference/BandPaint.h"

namespace {
void checkSleepOverlay(uint8_t orientation, uint8_t plane) {
  constexpr int width = 792, height = 528, stride = width / 8;
  constexpr int inputWidth = 237, inputHeight = 97, top = 43;
  constexpr int packed = (inputWidth + 3) / 4, coverageStride = (inputWidth + 7) / 8;
  std::array<uint8_t, packed * inputHeight> source{};
  std::array<uint8_t, coverageStride * inputHeight> mask{};
  std::vector<uint8_t> underlay(stride * height);
  for (size_t i = 0; i < underlay.size(); ++i) underlay[i] = static_cast<uint8_t>(i * 197 + i / stride);
  for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i * 31 + i / 3);
  for (size_t i = 0; i < mask.size(); ++i) mask[i] = static_cast<uint8_t>(i * 41 + 183);
  auto expected = underlay;
  for (int y = 0; y < inputHeight; ++y) {
    for (int x = 0; x < inputWidth; ++x) {
      if (!(mask[y * coverageStride + x / 8] & (0x80 >> (x % 8)))) continue;
      const unsigned level = (source[y * packed + x / 4] >> (6 - 2 * (x % 4))) & 3;
      const bool white = level == 3 || (plane && level == plane);
      const int ly = top + y;
      const std::array<int, 4> px = {ly, width - 1 - x, width - 1 - ly, x};
      const std::array<int, 4> py = {height - 1 - x, height - 1 - ly, x, ly};
      const uint8_t bit = 0x80 >> (px[orientation] % 8);
      auto& dest = expected[py[orientation] * stride + px[orientation] / 8];
      if (white)
        dest |= bit;
      else
        dest &= ~bit;
    }
  }
  checkBandPaint(expected, height, stride, 0xff, [&](uint8_t* dest, int first, int count) {
    std::copy_n(underlay.data() + first * stride, count * stride, dest);
    const XpImageTarget target{
        dest,        static_cast<size_t>(count * stride), stride, first, count, width, height, plane,
        orientation, static_cast<uint8_t>(plane != 0)};
    for (int y = 0; y < inputHeight; y += 24) {
      xp_sleep_overlay_rows(&target, top + y, inputWidth, std::min(24, inputHeight - y), source.data() + y * packed,
                            mask.data() + y * coverageStride);
    }
  });
}
}  // namespace

int main() {
  static constexpr int width = 792, height = 528, stride = width / 8;
  static constexpr int srcWidth = 237, srcHeight = 143, rowBytes = (srcWidth + 3) / 4;
  static constexpr int left = 49, top = 71;
  std::array<uint8_t, rowBytes * srcHeight> source{};
  for (unsigned i = 0; i < source.size(); ++i) source[i] = (i * 29 + i / 7 + 17) & 255;
  for (uint8_t orientation = 0; orientation < 4; ++orientation) {
    for (uint8_t plane = 0; plane < 3; ++plane) {
      checkSleepOverlay(orientation, plane);
      std::vector<uint8_t> expected(stride * height, 0xff);
      for (int y = 0; y < srcHeight; ++y) {
        for (int x = 0; x < srcWidth; ++x) {
          const int level = (source[y * rowBytes + x / 4] >> (6 - 2 * (x % 4))) & 3;
          const bool black = level != 3 && !(plane != 0 && level == plane);
          if (!black) continue;
          const int lx = left + x, ly = top + y;
          const std::array<int, 4> px = {ly, width - 1 - lx, width - 1 - ly, lx};
          const std::array<int, 4> py = {height - 1 - lx, height - 1 - ly, lx, ly};
          expected[py[orientation] * stride + px[orientation] / 8] &=
              static_cast<uint8_t>(~(0x80 >> (px[orientation] % 8)));
        }
      }
      checkBandPaint(expected, height, stride, 0xff, [&](uint8_t* dest, int first, int rows) {
        const XpImageTarget target{
            dest,        static_cast<size_t>(rows * stride), stride, first, rows, width, height, plane,
            orientation, static_cast<uint8_t>(plane != 0)};
        constexpr int chunkRows = 8192 / rowBytes;
        for (int i = 0; i < srcHeight; i += chunkRows) {
          xp_viewer_packed_rows(&target, left, top + i, srcWidth, std::min(chunkRows, srcHeight - i),
                                source.data() + i * rowBytes, false);
        }
      });
    }
  }
}
