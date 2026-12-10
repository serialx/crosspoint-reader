#include "PersistableStore.h"

#include <HalStorage.h>
#include <Logging.h>
#include <ObfuscationUtils.h>
#include <StoreBridge.h>
#include <xp_settings.h>

#include <cstring>
#include <limits>

namespace {
struct DocumentIo {
  const char* path;
  store_bridge::Output* output = nullptr;
  store_bridge::Input* input = nullptr;
  String* json = nullptr;
  uint32_t error = 0;

  XpStorePersistOps ops() {
    return {this, [](void* ctx, uint32_t op) {
              auto& self = *static_cast<DocumentIo*>(ctx);
              switch (op) {
                case XP_PERSISTLEAF_EXISTS:
                  return Storage.exists(self.path);
                case XP_PERSISTLEAF_READ:
                  *self.json = Storage.readFile(self.path);
                  return !self.json->isEmpty();
                case XP_PERSISTLEAF_PARSE:
                  self.error = self.input->parse(self.path, {self.json->c_str(), self.json->length()});
                  return !self.error;
                case XP_PERSISTLEAF_MKDIR:
                  Storage.mkdir("/.crosspoint");
                  return true;
                case XP_PERSISTLEAF_SERIALIZE:
                  return self.output->finish();
                case XP_PERSISTLEAF_WRITE:
                  return Storage.writeFile(self.path, self.output->bytes);
                default:
                  return false;
              }
            }};
  }
};
struct ReaderSave {
  std::unique_lock<std::mutex> lock;
  const char* path;
  String bytes;
};
}  // namespace

void PersistableStoreBase::beginReaderSave(const char* path, void* storage, XpStoreSink* sink,
                                           XpStorePersistOps* file) const {
  static_assert(sizeof(ReaderSave) <= 12 * sizeof(uintptr_t) && alignof(ReaderSave) <= alignof(uintptr_t));
  auto* save = ::new (storage) ReaderSave{std::unique_lock(storeMutex), path, {}};
  *sink = {&save->bytes, store_bridge::append};
  *file = {save, [](void* ctx, uint32_t op) {
             auto& owner = *static_cast<ReaderSave*>(ctx);
             if (op == XP_PERSISTLEAF_WRITE) return Storage.writeFile(owner.path, owner.bytes);
             if (op == XP_PERSISTLEAF_MKDIR) Storage.mkdir("/.crosspoint");
             return true;
           }};
}
void PersistableStoreBase::endReaderSave(void* storage) { std::destroy_at(static_cast<ReaderSave*>(storage)); }

bool PersistableStoreBase::writeDocToFile(const char* path, store_bridge::Output& doc) {
  DocumentIo io{path, &doc};
  const auto ops = io.ops();
  if (xp_store_document(&ops, true) != 0) {
    LOG_ERR("PERSIST", "Failed to write %s", path);
    return false;
  }
  return true;
}

bool PersistableStoreBase::readDocFromFile(const char* path, String& bytes, store_bridge::Input& doc) {
  DocumentIo io{path, nullptr, &doc, &bytes};
  const auto ops = io.ops();
  const auto status = xp_store_document(&ops, false);
  if (status == 2) LOG_ERR("PERSIST", "Failed to read %s (empty)", path);
  if (status == 3) {
    constexpr const char* names[] = {"Ok", "EmptyInput", "IncompleteInput", "InvalidInput", "NoMemory", "TooDeep"};
    LOG_ERR("PERSIST", "JSON parse error in %s: %s", path, names[io.error]);
  }
  return status == 0;
}

std::string PersistableStoreBase::extractPassword(const XpStoreJsonOps& doc, bool& needsResave) {
  bool valid = false;
  return extractPassword(doc, needsResave, std::numeric_limits<size_t>::max(), valid);
}

std::string PersistableStoreBase::extractPassword(const XpStoreJsonOps& doc, bool& needsResave, const size_t maxLength,
                                                  bool& valid) {
  bool ok = false;
  bool tooLong = false;
  std::string pass = obfuscation::deobfuscateFromBase64(store_bridge::text(doc, store_bridge::rootKey("password_obf")),
                                                        maxLength, &ok, &tooLong);
  const char* legacyPassword = store_bridge::text(doc, store_bridge::rootKey("password"));
  const size_t legacyLength = strlen(legacyPassword);
  const auto action = xp_store_password_action(ok, tooLong, legacyLength, maxLength);
  valid = action != 0;
  if (!valid) return "";
  if (action == 2) {
    pass.assign(legacyPassword, legacyLength);
    if (!pass.empty()) needsResave = true;
  }
  return pass;
}
