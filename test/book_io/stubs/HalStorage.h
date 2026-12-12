#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "../../hal_fake_strict.h"

namespace booktest {
inline std::map<std::string, std::vector<uint8_t>> files;
inline size_t calls = 0, fail = 0;
inline std::string displayPath(std::string path) {
  const auto begin = path.find("/xtc_");
  if (begin != std::string::npos) {
    const auto end = path.find('/', begin + 1);
    path.replace(begin, end == std::string::npos ? path.size() - begin : end - begin, "/xtc_key");
  }
  return path;
}
inline bool step(const char* op, const std::string& path, uint64_t arg = 0) {
  const bool failed = ++calls == fail;
  std::printf("io %s %s %llu %d\n", op, displayPath(path).c_str(), static_cast<unsigned long long>(arg), failed);
  return !failed;
}
}  // namespace booktest
class HalFile {
 public:
  HalFile() = default;
  HalFile(HalFile&& other) noexcept { *this = std::move(other); }
  HalFile& operator=(HalFile&& other) noexcept {
    if (this == &other) return *this;
    if (initialized && opened) close();
    path = std::move(other.path);
    position = other.position;
    opened = std::exchange(other.opened, false);
    initialized = std::move(other.initialized);
    return *this;
  }
  ~HalFile() {
    if (opened) close();
  }
  bool seek64(uint64_t offset) {
    hal_fake::requireImpl(initialized, "seek64", path.c_str());
    // The parent oracles predate the first-page depth probe. Validate its two
    // operations separately so every legacy failure index still hits the same call.
    if (probe == Probe::Seek) {
      if (offset != firstPage || !opened) std::abort();
      probe = Probe::Read;
      position = offset;
      return true;
    }
    if (!booktest::step("seek", path, offset) || !opened || offset > booktest::files[path].size()) return false;
    position = offset;
    return true;
  }
  bool seek(uint32_t offset) { return seek64(offset); }
  int read(void* out, size_t size) {
    hal_fake::requireImpl(initialized, "read", path.c_str());
    if (probe == Probe::Read) {
      if (size != 4 || !opened || position + size > booktest::files[path].size()) std::abort();
      probe = Probe::None;
    } else if (!booktest::step("read", path, size) || !opened) {
      return -1;
    }
    size = std::min(size, booktest::files[path].size() - position);
    if (size) std::memcpy(out, booktest::files[path].data() + position, size);
    if (position == 0 && size == 56 && std::memcmp(out, "XTC", 3) == 0) probe = Probe::Table;
    if (probe == Probe::Table && size == 16) {
      std::memcpy(&firstPage, out, sizeof(firstPage));
      probe = firstPage <= booktest::files[path].size() - 4 ? Probe::Seek : Probe::None;
    }
    position += size;
    return static_cast<int>(size);
  }
  size_t write(const void* data, size_t size) {
    hal_fake::requireImpl(initialized, "write", path.c_str());
    if (!booktest::step("write", path, size) || !opened) return 0;
    auto& bytes = booktest::files[path];
    bytes.resize(std::max(bytes.size(), position + size));
    if (size) std::memcpy(bytes.data() + position, data, size);
    position += size;
    return size;
  }
  uint64_t fileSize64() const {
    hal_fake::requireImpl(initialized, "fileSize64", path.c_str());
    return opened ? booktest::files[path].size() : 0;
  }
  size_t size() const { return fileSize64(); }
  bool available() const {
    hal_fake::requireImpl(initialized, "available", path.c_str());
    return opened && position < booktest::files[path].size();
  }
  bool isOpen() const { return initialized && opened; }
  explicit operator bool() const { return initialized && opened; }
  void close() {
    hal_fake::requireImpl(initialized, "close", path.c_str());
    booktest::step("close", path);
    opened = false;
  }
  bool open(const std::string& name, bool writing) {
    initialized = true;  // HalStorage installs an impl even when the open fails.
    path = name;
    probe = Probe::None;
    position = 0;
    opened = booktest::step(writing ? "open-write" : "open-read", path) && (writing || booktest::files.count(path));
    if (opened && writing) booktest::files[path].clear();
    return initialized && opened;
  }

 private:
  enum class Probe { None, Table, Seek, Read };
  Probe probe = Probe::None;
  uint64_t firstPage = 0;
  std::string path;
  size_t position = 0;
  bool opened = false;
  hal_fake::Impl initialized;  // Stands in for HalFile::impl: a move leaves the source without one.
};
inline unsigned long millis() { return 0; }
struct HalStorage {
  bool openFileForRead(const char*, const std::string& path, HalFile& file) { return file.open(path, false); }
  bool openFileForWrite(const char*, const std::string& path, HalFile& file) { return file.open(path, true); }
  bool replaceFile(const char* source, const char* target) {
    if (!booktest::step("replace", source)) return false;
    booktest::files[target] = booktest::files[source];
    booktest::files.erase(source);
    return true;
  }
  bool exists(const char* path) { return booktest::step("exists", path) && booktest::files.count(path); }
  bool mkdir(const char* path) { return booktest::step("mkdir", path); }
  bool remove(const char* path) {
    if (!booktest::step("remove", path)) return false;
    booktest::files.erase(path);
    return true;
  }
  bool removeDir(const char* path) { return booktest::step("rmdir", path); }
};
inline HalStorage Storage;
