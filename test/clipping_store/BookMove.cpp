#include <BookKey.h>
#include <HalStorage.h>

#include "clipping_store/reader_storage.h"
#include "owner_tables.h"
#include "reader_lifecycle/read_folder_session_fixture.h"

namespace {
using Adapter = clipping_fixture::StorageAdapter;
using Volume = decltype(fake::files);
using Pair = std::pair<std::string, std::string>;
const std::string source = "/books/book.epub";
std::string target, current;
std::vector<Volume> snapshots;
std::vector<Pair> operations;
void* reader;
unsigned updates;

XpAppText wire(const std::string& value) { return {reinterpret_cast<const uint8_t*>(value.data()), value.size()}; }
std::string hash(const std::string& name) { return std::to_string(std::hash<std::string>{}(name)); }
std::string cache(const std::string& name) { return "/.crosspoint/epub_" + hash(name); }
std::vector<std::string> paths(const std::string& name) {
  const auto clip = "/.crosspoint/clippings/epub_" + hash(name) + ".bin";
  std::string stem = name.substr(1, name.size() - 6);
  std::replace(stem.begin(), stem.end(), '/', '_');
  const auto bookmark = "/.crosspoint/bookmarks/" + stem + ".json";
  return {bookmark, bookmark + ".bak", bookmark + ".tmp", name + ".key",     name + ".rights",      name + ".meta.json",
          clip,     clip + ".bak",     clip + ".tmp",     clip + ".deleted", clip + ".migrate.bak", cache(name),
          name};
}
enum class Route { Local, Finished, Web, Dav };
bool moveBook(Route route) {
  switch (route) {
    case Route::Local:
      return xp_clippings_p17_p18_move_book(wire(source), wire(target));
    case Route::Finished:
      assert(xp_epub_test_read_folder_move(reader, wire(source), wire(target), wire(cache(source))));
      return current == target;
    case Route::Web:
    case Route::Dav:
      return xp_clippings_p17_p18_move_network_book(wire(source), wire(target));
  }
  std::abort();
}
void run(Route route, const std::string& destination) {
  target = destination;
  const auto old = paths(source), next = paths(target);
  fake::reset();
  uint8_t key[32]{1, 2, 3};
  booktest::files.clear();
  assert(bookkey::write(source, key, sizeof(key), 12345));
  for (const auto& name : old) fake::add(name, name);
  fake::files.at(source + ".key")->bytes = booktest::files.at(source + ".key");
  fake::files.at(cache(source))->directory = true;
  fake::add(cache(source) + "/progress.bin", "position");
  fake::add(cache(source) + "/sections/1", "page");
  const auto before = fake::files;
  auto restore = [&](const Volume& files) {
    fake::files = files;
    current = source;
    updates = 0;
    snapshots.clear();
    operations.clear();
    fake::failRename = -1;
  };
  restore(before);
  assert(moveBook(route) && current == target && updates == 1 && operations.size() == old.size());
  for (size_t i = 0; i < old.size(); ++i) {
    assert(operations[i] == Pair(old[i], next[i]));
    assert(!fake::files.count(old[i]) && fake::files.at(next[i]) == before.at(old[i]));
  }
  for (const auto suffix : {"/progress.bin", "/sections/1"})
    assert(fake::files.at(cache(target) + suffix) == before.at(cache(source) + suffix));
  booktest::files.clear();
  booktest::files[target + ".key"] = fake::files.at(target + ".key")->bytes;
  uint8_t actual[32]{};
  int64_t expiry = 0;
  assert(bookkey::read(target, actual, &expiry) == sizeof(key) && expiry == 12345 &&
         std::memcmp(key, actual, sizeof(key)) == 0);
  const auto cuts = snapshots;
  for (size_t i = 0; i < old.size(); ++i) {
    restore(before);
    fake::failRename = int(i);
    assert(!moveBook(route) && updates == 0 && current == source && fake::files == before);
    assert(operations.size() == 2 * i + 1);
    for (size_t j = 0; j < i; ++j) assert(operations[i + 1 + j] == Pair(next[i - 1 - j], old[i - 1 - j]));
    restore(before);
    fake::add(next[i], "occupied");
    const auto occupied = fake::files;
    assert(!moveBook(route) && operations.empty() && updates == 0 && fake::files == occupied);
    if (i + 1 == old.size()) break;
    // Restore only the card contents at the cut. The transaction has no persistent journal.
    restore(cuts[i]);
    for (size_t j = 0; j < old.size(); ++j) {
      const auto& path = j <= i ? next[j] : old[j];
      assert(fake::files.at(path) == before.at(old[j]));
      assert(!fake::files.count(j <= i ? old[j] : next[j]));
    }
    assert(fake::files.at(cache(i >= old.size() - 2 ? target : source) + "/progress.bin") ==
           before.at(cache(source) + "/progress.bin"));
    assert(!moveBook(route) && operations.empty() && updates == 0 && fake::files == cuts[i]);
  }
}
}  // namespace

int main() {
  auto leaves = retirement_fixture::leavesDefaults();
  auto resources = retirement_fixture::resourcesDefaults();
  auto runtime = retirement_fixture::modelRuntime();
  Adapter storage(leaves, resources);
  storage.quietLog = true;
  leaves.log_enabled = [](uint8_t) -> uint8_t { return 0; };
  resources.path_exists = [](XpAppText path) -> uint8_t {
    return ClippingTestStorage::getInstance().exists(Adapter::text(path).c_str());
  };
  leaves.path_rename = [](XpAppText from, XpAppText to) -> uint8_t {
    operations.emplace_back(Adapter::text(from), Adapter::text(to));
    const bool ok = ClippingTestStorage::getInstance().rename(Adapter::text(from).c_str(), Adapter::text(to).c_str());
    snapshots.push_back(fake::files);
    return ok;
  };
  leaves.recents_update_path = [](XpAppText from, XpAppText to, XpAppText old, XpAppText next) {
    assert(Adapter::text(from) == source && Adapter::text(to) == target);
    assert(Adapter::text(old) == cache(source) && Adapter::text(next) == cache(target));
    assert(fake::files.count(target) && !fake::files.count(source));
    ++updates;
  };
  leaves.state_open_path = []() { return wire(current); };
  leaves.state_set_open_path = [](XpAppText path) { current = Adapter::text(path); };
  leaves.state_save = []() { assert(current == target); };
  XpAppLegacy legacy{};
  XpAppPlatform platform{&legacy, &resources, &runtime, &leaves};
  XpAppCompatibility compatibility{};
  assert(xp_app_init(&platform, &compatibility) == XP_APP_OK);
  reader = xp_epub_test_read_folder_create(&leaves, &runtime, &resources);
  assert(reader);
  run(Route::Local, "/books/new.epub");
  run(Route::Finished, "/read/book.epub");
  run(Route::Web, "/web/book.epub");
  run(Route::Dav, "/dav/book.epub");
  xp_epub_test_read_folder_destroy(reader);
  assert(storage.files.empty());
}
