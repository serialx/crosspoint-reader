#include <BoardConfig.h>
#include <BuildScratch.h>
#include <PngToBmpConverter.h>
#include <Print.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

class Output : public Print {
 public:
  std::vector<uint8_t> bytes;
  size_t write(uint8_t byte) override {
    bytes.push_back(byte);
    return 1;
  }
};

namespace {
bool rejectScratch = false;
size_t scratchAttempts = 0;
}  // namespace

void* operator new[](std::size_t bytes, const std::nothrow_t&) noexcept {
  ++scratchAttempts;
  return rejectScratch ? nullptr : ::operator new[](bytes);
}

int main(int argc, char** argv) {
  if (argc != 3 && argc != 4) return 2;
  alignas(uintptr_t) static uint8_t scratch[60000];
  const bool owned = argc == 4 && !std::strcmp(argv[3], "owned");
  rejectScratch = argc == 4 && !std::strcmp(argv[3], "fallback");
  if (owned || rejectScratch) BoardConfig::ACTIVE.displayController = BoardConfig::DisplayController::UC8253;
  std::fill_n(scratch, sizeof(scratch), 0xa5);
  if (argc == 4) buildscratch::lend(scratch, sizeof(scratch));
  HalFile file;
  if (!file.open(argv[1], "rb")) return 2;
  Output out;
  const int mode = std::atoi(argv[2]);
  bool ok;
  if (mode < 4)
    ok = PngToBmpConverter::pngFileToBmpStream(file, out, mode & 1, mode & 2);
  else if (mode == 4)
    ok = PngToBmpConverter::pngFileToBmpStreamWithSize(file, out, 37, 53);
  else
    ok = PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(file, out, 37, 53);
  if ((owned || rejectScratch) && scratchAttempts != 1) std::abort();
  if (ok && argc == 4 &&
      (owned || rejectScratch) != std::all_of(std::begin(scratch), std::end(scratch), [](auto b) { return b == 0xa5; }))
    std::abort();
  if (argc == 4) {
    auto* loan = buildscratch::claim(sizeof(scratch));
    if (loan != scratch) std::abort();
    buildscratch::release(loan);
    buildscratch::reclaim();
  }
  std::putchar(ok);
  std::fwrite(out.bytes.data(), 1, out.bytes.size(), stdout);
}
