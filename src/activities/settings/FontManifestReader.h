#pragma once

#include <HalStorage.h>
#include <xp_json.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <new>
#include <string>

// Views refer to the downloaded manifest and remain valid until its file is closed.
class FontManifestReader {
 public:
  explicit FontManifestReader(HalFile& file)
      : input_{&file,
               [](void* ctx, size_t offset, uint8_t* dest, size_t len) {
                 auto& file = *static_cast<HalFile*>(ctx);
                 return (file.position() == offset || file.seek(offset)) &&
                        file.read(dest, len) == static_cast<int>(len);
               },
               file.fileSize()} {
    constexpr size_t cacheLimit = 40 * 1024;
    const size_t capacity = std::min(input_.size, cacheLimit);
    if (capacity) cache_.reset(new (std::nothrow) uint8_t[capacity]);
    if (cache_) {
      size_t used = 0;
      if (input_.size <= capacity) {
        if (file.read(cache_.get(), input_.size) != static_cast<int>(input_.size)) return;
        used = input_.size;
      } else if (!compact(file, capacity, used)) {
        return;
      }
      if (used <= capacity) {
        input_.ctx = cache_.get();
        input_.size = used;
        input_.read = [](void* ctx, size_t offset, uint8_t* dest, size_t len) {
          std::memcpy(dest, static_cast<const uint8_t*>(ctx) + offset, len);
          return true;
        };
      } else {
        cache_.reset();
      }
    }
    good_ = xp_json_document(&input_, 10, &root);
  }

  XpJsonSpan root{};
  bool good() const { return good_; }
  XpJsonSpan field(const XpJsonSpan& object, const char* key) {
    XpJsonSpan value{};
    good_ = good_ && xp_json_member(&input_, object, reinterpret_cast<const uint8_t*>(key), std::strlen(key), &value);
    return value;
  }
  bool next(const XpJsonSpan& array, size_t& cursor, XpJsonSpan& element) {
    good_ = good_ && xp_json_element(&input_, array, &cursor, &element);
    return good_ && element.kind != XP_JSON_MISSING;
  }
  bool number(const XpJsonSpan& value, uint32_t& out) const { return xp_json_u32(&input_, value, &out); }
  size_t string(const XpJsonSpan& value, char* dst = nullptr, size_t cap = 0) {
    size_t size = 0;
    good_ = good_ && xp_json_cstring(&input_, value, reinterpret_cast<uint8_t*>(dst), cap, &size);
    return size;
  }
  bool equalsTag(const XpJsonSpan& left, size_t tagStart) {
    // The validated tag decoder stops at its closing quote.
    const XpJsonSpan right{tagStart, input_.size, XP_JSON_STRING};
    bool result = false;
    good_ = good_ && xp_json_text_equal(&input_, left, right, &result);
    return result;
  }

 private:
  // Remove only insignificant whitespace. Keep a separator between adjacent
  // scalar fragments so malformed tokens cannot become valid after compaction.
  bool compact(HalFile& file, size_t capacity, size_t& used) {
    uint8_t block[128];
    bool quoted = false, escaped = false, space = false;
    auto punctuation = [](uint8_t c) {
      return c == '{' || c == '}' || c == '[' || c == ']' || c == ':' || c == ',' || c == '"';
    };
    size_t remaining = input_.size;
    while (remaining) {
      const size_t count = std::min(remaining, sizeof(block));
      if (file.read(block, count) != static_cast<int>(count)) return false;
      remaining -= count;
      for (size_t i = 0; i < count; ++i) {
        const uint8_t c = block[i];
        if (!quoted && (c == ' ' || c == '\n' || c == '\r' || c == '\t')) {
          space = true;
          continue;
        }
        if (space && used && !punctuation(cache_[used - 1]) && !punctuation(c)) {
          if (++used > capacity) return true;
          cache_[used - 1] = ' ';
        }
        space = false;
        if (++used > capacity) return true;
        cache_[used - 1] = c;
        if (quoted && escaped)
          escaped = false;
        else if (quoted && c == '\\')
          escaped = true;
        else if (c == '"')
          quoted = !quoted;
      }
    }
    return true;
  }
  XpJsonInput input_;
  std::unique_ptr<uint8_t[]> cache_;
  bool good_ = false;
};
