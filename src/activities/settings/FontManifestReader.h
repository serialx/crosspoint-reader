#pragma once

#include <HalStorage.h>
#include <Memory.h>
#include <xp_json.h>

#include <algorithm>
#include <cstring>
#include <memory>

// Views refer to the downloaded manifest and remain valid until its file is closed.
class FontManifestReader {
 public:
  explicit FontManifestReader(HalFile& file)
      : file_(file), input_{this, read, file.size()}, cache_(makeUniqueNoThrow<uint8_t[]>(WINDOW)) {
    good_ = xp_json_document(&input_, 10, &root);
  }
  FontManifestReader(const FontManifestReader&) = delete;
  FontManifestReader& operator=(const FontManifestReader&) = delete;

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
  // Nearby field queries revisit the same bytes. Keep one SD sector's worth
  // of input, independent of catalog size. Rust owns JSON parsing and spans.
  static constexpr size_t WINDOW = 512;
  static bool read(void* ctx, size_t offset, uint8_t* dest, size_t len) {
    auto& self = *static_cast<FontManifestReader*>(ctx);
    if (offset > self.input_.size || len > self.input_.size - offset) return false;
    if (!self.cache_ || len > WINDOW) return self.readFile(offset, dest, len);
    if (offset < self.start_ || offset + len > self.end_) {
      const size_t count = std::min(WINDOW, self.input_.size - offset);
      self.end_ = 0;
      if (!self.readFile(offset, self.cache_.get(), count)) return false;
      self.start_ = offset;
      self.end_ = offset + count;
    }
    std::memcpy(dest, self.cache_.get() + (offset - self.start_), len);
    return true;
  }
  bool readFile(size_t offset, uint8_t* dest, size_t len) {
    return (file_.position() == offset || file_.seek(offset)) && file_.read(dest, len) == static_cast<int>(len);
  }
  HalFile& file_;
  size_t start_ = 0;
  size_t end_ = 0;
  XpJsonInput input_;
  std::unique_ptr<uint8_t[]> cache_;
  bool good_ = false;
};
