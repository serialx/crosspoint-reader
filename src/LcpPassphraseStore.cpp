#include "LcpPassphraseStore.h"

#include <Logging.h>
#include <ObfuscationUtils.h>

#include <algorithm>

namespace {
// A hex sha256 is exactly 64 chars; anything longer is a malformed file.
constexpr size_t MAX_HASH_CHARS = 64;
}  // namespace

void LcpPassphraseStore::toJson(const XpStoreJsonOps& doc) const {
  const auto array = store_bridge::rootKey("passphrases");
  doc.put(doc.ctx, &array, XP_JSONWRITE_ARRAY, 0, {});
  for (size_t i = 0; i < entries.size(); ++i) {
    store_bridge::put(doc, store_bridge::rowField("passphrases", i, "provider"), entries[i].provider);
    const String encoded = obfuscation::obfuscateToBase64(entries[i].userKeyHex);
    store_bridge::putEncoded(doc, store_bridge::rowField("passphrases", i, "key_obf"), entries[i].userKeyHex.size(),
                             encoded);
  }
}

bool LcpPassphraseStore::fromJson(const XpStoreJsonOps& doc) {
  entries.clear();
  const auto array = store_bridge::rootKey("passphrases");
  const auto count = static_cast<size_t>(doc.number(doc.ctx, &array, XP_JSONQUERY_ARRAYSIZE, 0));
  entries.reserve(std::min(count, MAX_PROVIDERS));
  for (size_t i = 0; i < count && entries.size() < MAX_PROVIDERS; ++i) {
    Entry entry;
    entry.provider = store_bridge::text(doc, store_bridge::rowField("passphrases", i, "provider"));
    if (entry.provider.empty()) continue;
    bool ok = false, tooLong = false;
    entry.userKeyHex = obfuscation::deobfuscateFromBase64(
        store_bridge::text(doc, store_bridge::rowField("passphrases", i, "key_obf")), MAX_HASH_CHARS, &ok, &tooLong);
    if (!entry.userKeyHex.empty()) entries.push_back(std::move(entry));
  }
  LOG_DBG("LCPPASS", "Loaded %zu LCP passphrase entries", entries.size());
  return true;
}

std::string LcpPassphraseStore::get(const std::string& provider) const {
  const auto it =
      std::find_if(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.provider == provider; });
  return it == entries.end() ? std::string{} : it->userKeyHex;
}

bool LcpPassphraseStore::put(const std::string& provider, const std::string& userKeyHex) {
  const auto it = std::find_if(entries.begin(), entries.end(), [&](const Entry& e) { return e.provider == provider; });

  if (userKeyHex.empty()) {
    if (it == entries.end()) return true;
    entries.erase(it);
    return saveToFile();
  }

  if (it != entries.end()) {
    if (it->userKeyHex == userKeyHex) return true;  // unchanged: skip the SD write
    it->userKeyHex = userKeyHex;
    return saveToFile();
  }

  if (entries.size() >= MAX_PROVIDERS) {
    // Full: evict the oldest entry so a new library can still be remembered.
    entries.erase(entries.begin());
  }
  entries.push_back(Entry{provider, userKeyHex});
  return saveToFile();
}
