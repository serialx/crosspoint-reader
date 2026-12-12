#include <SDCardManager.h>

#include <cassert>
#include <map>
#include <string>

int main() {
  SDCardManager card;
  assert(card.begin());
  fakeSd::filesMode = true;
  using Files = std::map<std::string, std::string>;
  const Files snapshots[] = {
      {{"/a", "old"}, {"/a.tmp", ""}},
      {{"/a", "old"}, {"/a.tmp", "new"}},
      {{"/a.bak", "old"}, {"/a.tmp", "new"}},
      {{"/a.bak", "old"}, {"/a", "new"}},
      {{"/a", "new"}},
  };
  unsigned cut = 0;
  for (const auto& snapshot : snapshots) {
    fakeSd::files = {{"/a", "old"}};
    fakeSd::mutation = 0;
    fakeSd::cutAfter = ++cut;
    try {
      card.writeFile("/a", "new");
      assert(false);
    } catch (unsigned step) {
      assert(step == cut);
    }
    fakeSd::cutAfter = fakeSd::openWriters = 0;
    assert(fakeSd::files == snapshot);
    // Reads prefer the main file, even during the rollback window before .bak removal.
    assert(card.readFile("/a") == (cut < 4 ? "old" : "new"));
    assert(fakeSd::files == snapshot);
    assert(card.recoverWrittenFile("/a"));
    assert(card.readFile("/a") == (cut < 5 ? "old" : "new"));
    assert(card.writeFile("/a", "retry"));
    assert((fakeSd::files == Files{{"/a", "retry"}}));
  }

  // A supplied temporary uses the same rollback even if the backup predates this call.
  fakeSd::files = {{"/a", "current"}, {"/a.bak", "older"}, {"/staged", "next"}};
  fakeSd::renameFailures = {{"/staged", "/a"}};
  assert(!card.replaceFile("/staged", "/a"));
  assert((fakeSd::files == Files{{"/a", "older"}, {"/staged", "next"}}));
}
