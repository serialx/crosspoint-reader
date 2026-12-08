#pragma once

#include <PresentationSource.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>

enum class SerialScreenshotState : uint8_t { Idle, WaitForDraw, RetrySource };

// Only freeze the source under the render lock. Painting and USB can block.
template <class Lock, class Display, class Port, class Freeze, class Ready>
[[gnu::noinline]] SerialScreenshotState writeSerialScreenshot(
    Display& display, Port& serial, Freeze freeze, Ready ready,
    SerialScreenshotState state = SerialScreenshotState::Idle) {
  const auto size = display.getBufferSize();
  std::unique_ptr<uint8_t[]> snapshot;
  DetachedRows rows;
  bool captured;
  {
    Lock lock(Lock::Mode::Try);
    if (!lock.ownsLock())
      return state == SerialScreenshotState::RetrySource ? state : SerialScreenshotState::WaitForDraw;
    captured = freeze(rows);
  }
  if (!captured) {
    serial.printf("SCREENSHOT_ERROR:source unavailable\n");
    return SerialScreenshotState::Idle;
  }
  snapshot.reset(new (std::nothrow) uint8_t[size]);
  if (!snapshot) {
    serial.printf("SCREENSHOT_ERROR:out of memory\n");
    return SerialScreenshotState::Idle;
  }
  bool complete = rows.prepare();
  if (complete) ready();
  for (int first = 0; complete && first < rows.height; first += rows.bandHeight) {
    const int count = std::min(rows.bandHeight, rows.height - first);
    const auto* band = rows.band(first, count);
    complete = band != nullptr;
    if (band) memcpy(snapshot.get() + first * rows.stride, band, count * rows.stride);
  }
  rows.reset();
  if (!complete) {
    if (state != SerialScreenshotState::RetrySource) return SerialScreenshotState::RetrySource;
    serial.printf("SCREENSHOT_ERROR:source unavailable\n");
    return SerialScreenshotState::Idle;
  }
  serial.printf("SCREENSHOT_START:%u\n", static_cast<unsigned>(size));
  serial.write(snapshot.get(), size);
  serial.printf("SCREENSHOT_END\n");
  return SerialScreenshotState::Idle;
}

template <class Lock, class Display, class Port, class Freeze>
SerialScreenshotState writeSerialScreenshot(Display& display, Port& serial, Freeze freeze) {
  return writeSerialScreenshot<Lock>(display, serial, freeze, [] {});
}
