#include <xp_ffi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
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
// Compare the borrowed band on a patterned underlay, including untouched edge bits.
void checkPackedRows(int packing, int left, int top, uint8_t orientation, uint8_t mode, bool absolute) {
  constexpr int width = 93, height = 89, pitch = 13;
  constexpr int w = 53, h = 35;
  const int stride = packing == 2 ? (((w + 4) / 5) * 12 + 7) / 8 : packing == 1 ? (w + 7) / 8 : (w + 3) / 4;
  std::vector<uint8_t> source(stride * h);
  std::vector<uint8_t> coverage(((w + 7) / 8) * h);
  for (size_t i = 0; i < source.size(); ++i) source[i] = static_cast<uint8_t>(i * 117 + i / 3);
  for (size_t i = 0; i < coverage.size(); ++i) coverage[i] = static_cast<uint8_t>(i * 31 + i / 7);
  for (int first = 0; first < height; first += 11) {
    const int rows = std::min(11, height - first);
    std::vector<uint8_t> actual(rows * pitch);
    for (size_t i = 0; i < actual.size(); ++i) actual[i] = static_cast<uint8_t>(i * 149 + i / 5);
    auto expected = actual;
    XpImageTarget t{actual.data(), actual.size(), pitch, first,       rows,
                    width,         height,        mode,  orientation, static_cast<uint8_t>(absolute)};
    if (packing == 3)
      xp_sleep_overlay_rows(&t, top, w, h, source.data(), coverage.data());
    else
      xp_viewer_packed_rows(&t, left, top, w, h, source.data(), packing);
    for (int dy = 0; dy < h; ++dy) {
      const auto* row = source.data() + dy * stride;
      for (int dx = 0; dx < w; ++dx) {
        if (packing == 3 && !(coverage[dy * ((w + 7) / 8) + dx / 8] & (0x80 >> (dx % 8)))) continue;
        int level = 0;
        if (packing != 1 && packing != 2) level = (row[dx / 4] >> (6 - 2 * (dx % 4))) & 3;
        if (packing == 1) {
          if (row[dx / 8] & (0x80 >> (dx % 8))) continue;
          level = 0;
        } else if (packing == 2) {
          const int group = dx / 5, at = group * 3 / 2;
          const int word = ((row[at] | (row[at + 1] << 8)) >> ((group % 2) * 4)) & 4095;
          constexpr int place[] = {1, 5, 25, 125, 625};
          const int digit = word / place[dx % 5] % 5;
          level = digit == 0 ? 3 : digit == 4 && mode == 0 ? 0 : digit - 1;
        }
        const int x = (packing == 3 ? 0 : left) + dx, y = top + dy;
        const std::array<int, 4> px = {y, width - 1 - x, width - 1 - y, x}, py = {height - 1 - x, height - 1 - y, x, y};
        if (px[orientation] < 0 || px[orientation] >= width || py[orientation] < first ||
            py[orientation] >= first + rows)
          continue;
        bool black;
        if (mode == 0 || mode == 3) {
          constexpr int thresholds[] = {0, 2, 3, 1};
          const int threshold = thresholds[(y & 1) * 2 + (x & 1)];
          black = mode == 0 ? level < 3 : level == 0 || (level == 1 && threshold < 3) || (level == 2 && threshold == 0);
          if (!black && packing != 3) continue;
        } else if (mode < 3 && absolute)
          black = level != 3 && level != mode;
        else if (mode == 1 || mode == 2) {
          if (level != 1 && !(mode == 2 && level == 2)) continue;
          black = false;
        } else
          continue;
        const uint8_t bit = 0x80 >> (px[orientation] % 8);
        auto& out = expected[(py[orientation] - first) * pitch + px[orientation] / 8];
        if (black)
          out &= ~bit;
        else
          out |= bit;
      }
    }
    if (actual != expected) std::abort();
  }
}
}  // namespace

int main() {
  for (int packing = 0; packing < 4; ++packing)
    for (uint8_t orientation = 0; orientation < 4; ++orientation)
      for (uint8_t mode = 0; mode < 5; ++mode)
        for (bool absolute : {false, true})
          for (int offset : {-3, 0, 7, 57}) checkPackedRows(packing, offset, offset, orientation, mode, absolute);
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
