#pragma once

#include <cstdint>
#include <cstring>
#include <utility>

struct Rect;
class GfxRenderer;
class OptionPopup;
struct PopupRequest {
  const char* message;  // A progress update refers to the current message.
  const Rect& bounds;
  int progress;
  void (*refresh)(const GfxRenderer&);
  const OptionPopup* options = nullptr;
};

// Both handles are borrowed under the render lock.
struct PresentationRows {
  void* owner;
  bool (*paint)(void*, uint8_t*, int, int);
  bool (*popup)(void*, const PopupRequest&) = nullptr;
  bool paintRows(uint8_t* dest, int first, int rows) const { return paint(owner, dest, first, rows); }
};

// Frozen commands and masks can outlive the render lock and their activity.
struct DetachedRows {
  struct Operations {
    const uint8_t* (*band)(void*, int first, int count);
    void (*release)(void*);
    bool (*prepare)(void*) = nullptr;
    void (*releasePixels)(void*) = nullptr;
  };
  static constexpr int stride = 99, height = 528, bandHeight = 80;
  DetachedRows() = default;
  DetachedRows(DetachedRows&& other) noexcept : owner(other.owner), operations(other.operations) {
    other.owner = nullptr;
    other.operations = nullptr;
  }
  void swap(DetachedRows& other) {
    std::swap(owner, other.owner);
    std::swap(operations, other.operations);
  }
  DetachedRows(const DetachedRows&) = delete;
  DetachedRows& operator=(const DetachedRows&) = delete;
  ~DetachedRows() { reset(); }
  void adopt(void* frame, const Operations& ops) {
    reset();
    owner = frame;
    operations = &ops;
  }
  explicit operator bool() const { return operations != nullptr; }
  bool prepare() {
    if (!operations) return false;
    if (!operations->prepare || operations->prepare(owner)) return true;
    reset();
    return false;
  }
  bool canReleasePixels() const { return operations && operations->releasePixels; }
  bool releasePixels() {
    if (!operations || !operations->releasePixels) return false;
    operations->releasePixels(owner);
    return true;
  }
  const uint8_t* band(int first, int count) const { return operations->band(owner, first, count); }
  void reset() {
    if (operations) operations->release(owner);
    owner = nullptr;
    operations = nullptr;
  }

 private:
  void* owner = nullptr;
  const Operations* operations = nullptr;
};

struct PresentationSource {
  using Use = void (*)(void*, PresentationRows&);
  using Replay = bool (*)(void*, Use, void*, DetachedRows*, bool repeat);
  void* owner;
  Replay replay;
  static void deliver(DetachedRows& rows, Use use, void* context, DetachedRows* detached) {
    if (detached) {
      detached->swap(rows);
      return;
    }
    PresentationRows source{&rows, [](void* p, uint8_t* out, int first, int count) {
                              const auto* data = static_cast<const DetachedRows*>(p)->band(first, count);
                              if (!data) return false;
                              memcpy(out, data, count * DetachedRows::stride);
                              return true;
                            }};
    use(context, source);
  }
  bool captureDetachedRows(DetachedRows& out, bool repeat = false) const {
    return replay(owner, nullptr, nullptr, &out, repeat);
  }
  bool withPresentationRows(Use use, void* context) const { return replay(owner, use, context, nullptr, false); }
};
