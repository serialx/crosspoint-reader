#include "SerialScreenshot.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {
std::atomic<bool> denySnapshot{false};
}

void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
  if (size == 52272 && denySnapshot.exchange(false)) return nullptr;
  try {
    return ::operator new[](size);
  } catch (const std::bad_alloc&) {
    return nullptr;
  }
}

namespace {
struct Lock {
  enum class Mode { Try };
  static inline std::mutex render;
  std::unique_lock<std::mutex> guard;
  explicit Lock(Mode) : guard(render, std::try_to_lock) {}
  bool ownsLock() const { return guard.owns_lock(); }
};
struct Display {
  std::array<uint8_t, 792 * 528 / 8> pixels{};
  bool available = true;
  mutable unsigned reads = 0;
  unsigned getDisplayWidth() const { return 792; }
  unsigned getDisplayHeight() const { return 528; }
  auto getBufferSize() const { return pixels.size(); }
  const uint8_t* getFrameBuffer() const {
    ++reads;
    return available ? pixels.data() : nullptr;
  }
};
struct Serial {
  unsigned writes = 0;
  std::string markers;
  std::vector<uint8_t> payload;
  std::mutex mutex;
  std::condition_variable changed;
  bool writing = false, replaced = false;
  void printf(const char* literal) { markers += literal; }
  void printf(const char* fmt, unsigned size, unsigned w, unsigned h) {
    char line[64];
    snprintf(line, sizeof(line), fmt, size, w, h);
    markers += line;
  }
  size_t write(const uint8_t* data, size_t size) {
    std::unique_lock lock(mutex);
    ++writes;
    writing = true;
    changed.notify_all();
    changed.wait(lock, [&] { return replaced; });
    assert(size <= 256 && size > 13 && data[0] == '\n' && data[size - 1] == '\n');
    const std::string line(reinterpret_cast<const char*>(data), size);
    assert(line.substr(0, 3) == "\nS:" && line[11] == ':');
    assert(std::stoul(line.substr(3, 8), nullptr, 16) == payload.size());
    for (size_t i = 12; i < size - 1; i += 2) payload.push_back(std::stoul(line.substr(i, 2), nullptr, 16));
    return size;
  }
};
}  // namespace

int main() {
  using State = SerialScreenshotState;
  Display display;
  const auto unavailable = [](DetachedRows&) { return false; };
  Serial serial;
  std::mutex mutex;
  std::condition_variable changed;
  bool halfway = false, resume = false;
  std::thread draw([&] {
    std::lock_guard guard(Lock::render);
    auto mid = display.pixels.begin() + display.pixels.size() / 2;
    std::fill(mid, display.pixels.end(), 0x36);
    std::unique_lock lock(mutex);
    halfway = true;
    changed.notify_all();
    changed.wait(lock, [&] { return resume; });
    std::fill(display.pixels.begin(), mid, 0x36);
  });
  {
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return halfway; });
    assert(writeSerialScreenshot<Lock>(display, serial, unavailable) == State::WaitForDraw);
    assert(serial.markers.empty() && serial.payload.empty());
    resume = true;
    changed.notify_all();
  }
  draw.join();
  struct ColorRows {
    uint8_t color;
    std::array<uint8_t, DetachedRows::stride * DetachedRows::bandHeight> scratch;
  };
  auto freeze = [&](DetachedRows& rows) {
    static constexpr DetachedRows::Operations ops{[](void* p, int, int) -> const uint8_t* {
                                                    auto& source = *static_cast<ColorRows*>(p);
                                                    source.scratch.fill(source.color);
                                                    return source.scratch.data();
                                                  },
                                                  [](void* p) { delete static_cast<ColorRows*>(p); },
                                                  [](void*) {
                                                    assert(Lock::render.try_lock());
                                                    Lock::render.unlock();
                                                    return true;
                                                  }};
    rows.adopt(new ColorRows{display.pixels.front(), {}}, ops);
    return true;
  };
  std::thread nextDraw([&] {
    std::unique_lock lock(serial.mutex);
    serial.changed.wait(lock, [&] { return serial.writing; });
    assert(Lock::render.try_lock());
    display.pixels.fill(0x93);
    Lock::render.unlock();
    serial.replaced = true;
    serial.changed.notify_all();
  });
  assert(writeSerialScreenshot<Lock>(display, serial, freeze) == State::Idle);
  nextDraw.join();
  assert(serial.markers == "\nSCREENSHOT_BEGIN:52272:792:528\n\nSCREENSHOT_END\n");
  assert(serial.payload == std::vector<uint8_t>(52272, 0x36));

  serial.payload.clear();
  serial.markers.clear();
  const auto readCount = display.reads;
  const auto priorWrites = serial.writes;
  assert(writeSerialScreenshot<Lock>(display, serial, freeze) == State::Idle);
  assert(display.reads == readCount && serial.writes > priorWrites + 1);
  assert(serial.payload == std::vector<uint8_t>(52272, 0x93));
  assert(serial.markers == "\nSCREENSHOT_BEGIN:52272:792:528\n\nSCREENSHOT_END\n");

  // A later draw can own the mutex while a card-backed snapshot discovers that its source changed.
  struct Changing {
    std::mutex mutex;
    std::condition_variable changed;
    bool preparing = false, halfPainted = false, finishDraw = false;
  } changing;
  serial.markers.clear();
  serial.payload.clear();
  const auto readsBeforeLoss = display.reads;
  const auto writesBeforeLoss = serial.writes;
  std::thread drawDuringPrepare([&] {
    std::unique_lock state(changing.mutex);
    changing.changed.wait(state, [&] { return changing.preparing; });
    std::lock_guard render(Lock::render);
    auto middle = display.pixels.begin() + display.pixels.size() / 2;
    std::fill(middle, display.pixels.end(), 0x65);
    changing.halfPainted = true;
    changing.changed.notify_all();
    changing.changed.wait(state, [&] { return changing.finishDraw; });
    std::fill(display.pixels.begin(), middle, 0x65);
  });
  auto lostOnCard = [&](DetachedRows& rows) {
    static constexpr DetachedRows::Operations ops{nullptr, [](void*) {},
                                                  [](void* raw) {
                                                    auto& state = *static_cast<Changing*>(raw);
                                                    std::unique_lock lock(state.mutex);
                                                    state.preparing = true;
                                                    state.changed.notify_all();
                                                    state.changed.wait(lock, [&] { return state.halfPainted; });
                                                    return false;
                                                  }};
    rows.adopt(&changing, ops);
    return true;
  };
  auto retry = writeSerialScreenshot<Lock>(display, serial, lostOnCard);
  assert(retry == State::RetrySource);
  assert(display.reads == readsBeforeLoss && serial.writes == writesBeforeLoss && serial.markers.empty());
  {
    std::lock_guard lock(changing.mutex);
    changing.finishDraw = true;
  }
  changing.changed.notify_all();
  drawDuringPrepare.join();
  assert(writeSerialScreenshot<Lock>(display, serial, freeze, [] {}, retry) == State::Idle);
  assert(serial.payload == std::vector<uint8_t>(52272, 0x65));
  assert(serial.markers == "\nSCREENSHOT_BEGIN:52272:792:528\n\nSCREENSHOT_END\n");

  display.available = false;
  denySnapshot = true;
  serial.markers.clear();
  serial.payload.clear();
  assert(writeSerialScreenshot<Lock>(display, serial, freeze) == State::Idle);
  assert(denySnapshot && serial.payload == std::vector<uint8_t>(52272, 0x65));
  denySnapshot = false;

  serial.markers.clear();
  serial.payload.clear();
  assert(writeSerialScreenshot<Lock>(display, serial, unavailable) == State::Idle);
  assert(serial.payload.empty() && serial.markers == "SCREENSHOT_ERROR:source unavailable\n");
  // An unpublished live screen can change as soon as the USB write starts.
  static std::array<uint8_t, 52272> live;
  live.fill(0xa7);
  auto unpublished = []() -> const uint8_t* { return live.data(); };
  Serial buffered;
  std::thread replaceBuffered([&] {
    std::unique_lock lock(buffered.mutex);
    buffered.changed.wait(lock, [&] { return buffered.writing; });
    assert(Lock::render.try_lock());
    live.fill(0xb8);
    Lock::render.unlock();
    buffered.replaced = true;
    buffered.changed.notify_all();
  });
  assert(writeSerialScreenshot<Lock>(display, buffered, unavailable, [] {}, State::Idle, unpublished) == State::Idle);
  replaceBuffered.join();
  assert(buffered.writes > 1 && buffered.payload == std::vector<uint8_t>(52272, 0xa7));
  assert(buffered.markers == "\nSCREENSHOT_BEGIN:52272:792:528\n\nSCREENSHOT_END\n");
  const auto bufferedWrites = buffered.writes;
  buffered.markers.clear();
  buffered.payload.clear();
  denySnapshot = true;
  assert(writeSerialScreenshot<Lock>(display, buffered, unavailable, [] {}, State::Idle, unpublished) == State::Idle);
  assert(!denySnapshot && buffered.writes == bufferedWrites && buffered.payload.empty());
  assert(buffered.markers == "SCREENSHOT_ERROR:out of memory\n");
}
