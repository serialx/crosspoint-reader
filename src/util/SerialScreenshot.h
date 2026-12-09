#pragma once

#include <PresentationSource.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>

enum class SerialScreenshotState : uint8_t { Idle, WaitForDraw, RetrySource };

// A chunk fits in one HWCDC write and in its 256-byte TX ring. The leading
// newline terminates any unfinished diagnostic before this record.
template <class Port>
[[gnu::noinline]] bool writeScreenshotChunks(Port& serial, const uint8_t* data, size_t size, unsigned offset) {
  constexpr size_t chunkSize = 112;
  constexpr char digits[] = "0123456789abcdef";
  char line[12 + chunkSize * 2 + 1] = "\nS:00000000:";
  while (size) {
    for (unsigned i = 0; i < 8; ++i) line[10 - i] = digits[(offset >> (4 * i)) & 15];
    const size_t count = std::min(size, chunkSize);
    char* cursor = line + 12;
    for (size_t i = 0; i < count; ++i) {
      *cursor++ = digits[data[i] >> 4];
      *cursor++ = digits[data[i] & 15];
    }
    *cursor++ = '\n';
    const size_t length = cursor - line;
    if (serial.write(reinterpret_cast<const uint8_t*>(line), length) != length) return false;
    offset += count;
    data += count;
    size -= count;
  }
  return true;
}

template <class Display, class Port>
void writeScreenshotHeader(Display& display, Port& serial, size_t size) {
  serial.printf("\nSCREENSHOT_BEGIN:%u:%u:%u\n", static_cast<unsigned>(size),
                static_cast<unsigned>(display.getDisplayWidth()), static_cast<unsigned>(display.getDisplayHeight()));
}

template <class Port>
void writeScreenshotTrailer(Port& serial, bool sent) {
  serial.printf(sent ? "\nSCREENSHOT_END\n" : "\nSCREENSHOT_ERROR:transfer interrupted\n");
}

// Only freeze the source under the render lock. Painting and USB can block.
template <class Lock, class Display, class Port, class Freeze, class Ready>
[[gnu::noinline]] SerialScreenshotState writeSerialScreenshot(Display& display, Port& serial, Freeze freeze,
                                                              Ready ready,
                                                              SerialScreenshotState state = SerialScreenshotState::Idle,
                                                              const uint8_t* (*unpublished)() = nullptr) {
  const auto size = display.getBufferSize();
  std::unique_ptr<uint8_t[]> snapshot;
  DetachedRows rows;
  bool captured;
  {
    Lock lock(Lock::Mode::Try);
    if (!lock.ownsLock())
      return state == SerialScreenshotState::RetrySource ? state : SerialScreenshotState::WaitForDraw;
    if (const auto* pixels = unpublished ? unpublished() : nullptr) {
      snapshot.reset(new (std::nothrow) uint8_t[size]);
      if (snapshot) memcpy(snapshot.get(), pixels, size);
      captured = true;
    } else {
      captured = freeze(rows);
    }
  }
  if (!captured) {
    serial.printf("SCREENSHOT_ERROR:source unavailable\n");
    return SerialScreenshotState::Idle;
  }
  if (!rows && !snapshot) {
    serial.printf("SCREENSHOT_ERROR:out of memory\n");
    return SerialScreenshotState::Idle;
  }
  if (rows) {
    bool complete = rows.prepare();
    if (complete) ready();
    // Exercise every row range before START. A prepared detached presentation
    // owns its inputs and redraws the same ranges without further preparation.
    for (int y = 0; complete && y < rows.height; y += rows.bandHeight)
      complete = rows.band(y, std::min(rows.bandHeight, rows.height - y)) != nullptr;
    if (!complete) {
      if (state != SerialScreenshotState::RetrySource) return SerialScreenshotState::RetrySource;
      serial.printf("SCREENSHOT_ERROR:source unavailable\n");
      return SerialScreenshotState::Idle;
    }
  }
  writeScreenshotHeader(display, serial, size);
  bool sent = true;
  if (rows) {
    for (int y = 0; sent && y < rows.height; y += rows.bandHeight) {
      const int count = std::min(rows.bandHeight, rows.height - y);
      const uint8_t* band = rows.band(y, count);
      sent = band && writeScreenshotChunks(serial, band, count * rows.stride, y * rows.stride);
    }
  } else {
    sent = writeScreenshotChunks(serial, snapshot.get(), size, 0);
  }
  writeScreenshotTrailer(serial, sent);
  return SerialScreenshotState::Idle;
}

template <class Lock, class Display, class Port, class Freeze>
SerialScreenshotState writeSerialScreenshot(Display& display, Port& serial, Freeze freeze) {
  return writeSerialScreenshot<Lock>(display, serial, freeze, [] {});
}
