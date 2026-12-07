#pragma once

#include <PresentationSource.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>

enum class SerialScreenshotState : uint8_t { Idle, WaitForDraw, BufferedRetry };

// A pending request yields while a draw owns the lock. The serial port
// may block. Only the last-resort live-buffer write can overlap a later draw.
template <class Lock, class Display, class Port, class Freeze, class Ready>
[[gnu::noinline]] SerialScreenshotState writeSerialScreenshot(
    Display& display, Port& serial, Freeze freeze, Ready ready,
    SerialScreenshotState state = SerialScreenshotState::Idle) {
  const auto size = display.getBufferSize();
  std::unique_ptr<uint8_t[]> snapshot;
  const uint8_t* pixels = nullptr;
  bool sourceAvailable;
  {
    DetachedRows rows;
    {
      Lock lock(Lock::Mode::Try);
      if (!lock.ownsLock())
        return state == SerialScreenshotState::BufferedRetry ? state : SerialScreenshotState::WaitForDraw;
      sourceAvailable = state != SerialScreenshotState::BufferedRetry && freeze(rows);
      if (!sourceAvailable) pixels = display.getFrameBuffer();
      if (sourceAvailable || pixels) {
        snapshot.reset(new (std::nothrow) uint8_t[size]);
        if (!snapshot && sourceAvailable) pixels = display.getFrameBuffer();
        if (snapshot && pixels) memcpy(snapshot.get(), pixels, size);
      }
    }
    if (snapshot && sourceAvailable) {
      sourceAvailable = rows.prepare();
      if (sourceAvailable) ready();
      for (int first = 0; sourceAvailable && first < rows.height; first += rows.bandHeight) {
        const int count = std::min(rows.bandHeight, rows.height - first);
        const auto* band = rows.band(first, count);
        sourceAvailable = band != nullptr;
        if (band) memcpy(snapshot.get() + first * rows.stride, band, count * rows.stride);
      }
    }
    if (snapshot && !sourceAvailable && !pixels) {
      Lock lock(Lock::Mode::Try);
      if (!lock.ownsLock()) return SerialScreenshotState::BufferedRetry;
      pixels = display.getFrameBuffer();
      if (pixels)
        memcpy(snapshot.get(), pixels, size);
      else
        snapshot.reset();
    }
  }
  if (snapshot) pixels = snapshot.get();
  if (!pixels) {
    serial.printf(sourceAvailable ? "SCREENSHOT_ERROR:out of memory\n" : "SCREENSHOT_ERROR:source unavailable\n");
    return SerialScreenshotState::Idle;
  }
  serial.printf("SCREENSHOT_START:%u\n", static_cast<unsigned>(size));
  serial.write(pixels, size);
  serial.printf("SCREENSHOT_END\n");
  return SerialScreenshotState::Idle;
}

template <class Lock, class Display, class Port, class Freeze>
SerialScreenshotState writeSerialScreenshot(Display& display, Port& serial, Freeze freeze) {
  return writeSerialScreenshot<Lock>(display, serial, freeze, [] {});
}
