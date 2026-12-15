#pragma once
#include <ObfuscationUtils.h>

#include "../../support/StoreWire.h"
namespace fake {
inline int resaves = 0;
inline std::string persisted;
}  // namespace fake
template <class T>
class PersistableStore {
 protected:
  void requestResave() { ++fake::resaves; }
  static std::string extractPassword(const XpStoreJsonOps& doc, bool& resave) {
    auto text = [&](const char* key) {
      const XpStoreJsonPath p{key, SIZE_MAX, nullptr, SIZE_MAX, nullptr, false};
      return reinterpret_cast<const char*>(doc.text(doc.ctx, &p).data);
    };
    bool ok = false;
    auto s = obfuscation::deobfuscateFromBase64(text("password_obf"), &ok);
    if (!ok) {
      s = text("password");
      if (!s.empty()) resave = true;
    }
    return s;
  }

 public:
  static T& getInstance() {
    static T t;
    return t;
  }
  bool saveToFile() const {
    fake::persisted = wire_test::write([&](auto& api) { static_cast<const T*>(this)->toJson(api); });
    return true;
  }
};
