#include <cstdlib>

#include "../../src/components/ProgressWindow.h"

namespace {
struct Receipt {
  int source;
  struct Popup {
    enum class Kind { Empty, Message } kind;
  } popups[2];
  uint32_t popupOrOutsideDigest;
};
struct Window {
  int x, y, w, h;
  bool valid;
};
void check(bool condition) {
  if (!condition) std::abort();
}
}  // namespace

int main() {
  using namespace ProgressWindow;
  uint8_t screen[16]{};
  Window window{8, 1, 16, 2, true};
  auto hash = [&] { return outside(window, 4, 4, 2, [&](int first, int) { return screen + first * 4; }); };
  Receipt receipt{}, other{};
  check(!previous(static_cast<int*>(nullptr), receipt));
  check(!previous(&receipt.source, receipt));
  receipt.popupOrOutsideDigest = hash();
  check(!previous(&other.source, receipt));
  receipt.popups[0].kind = Receipt::Popup::Kind::Message;
  check(!previous(&receipt.source, receipt));
  receipt.popups[0].kind = Receipt::Popup::Kind::Empty;
  const auto shown = previous(&receipt.source, receipt);
  check(shown && shown == hash());
  for (int i = 0; i < 16; ++i) {
    screen[i] ^= 1;
    check((hash() == shown) == (i == 5 || i == 6 || i == 9 || i == 10));
    screen[i] ^= 1;
  }
  window.y = 0;
  check(hash() != shown);
  window.valid = false;
  check(!hash());
  window.valid = true;
  check(!outside(window, 4, 4, 2, [](int, int) -> uint8_t* { return nullptr; }));
}
