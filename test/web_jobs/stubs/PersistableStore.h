#pragma once
#include <StoreJson.h>

#include "../../support/StoreWire.h"
#include "Oracle.h"
namespace oracle {
inline std::string deviceId, privHex;
}
template <class T>
class PersistableStore {
 public:
  static T& getInstance() {
    static T value;
    return value;
  }
  bool loadFromFile() {
    oracle::record("load %s", T::getFilePath());
    JsonDocument doc;
    doc["device_id"] = oracle::deviceId;
    doc["priv_obf"] = oracle::privHex;
    return wire_test::load(*static_cast<T*>(this), doc.as<JsonVariantConst>());
  }
  bool saveToFile() {
    JsonDocument doc;
    wire_test::save(*static_cast<T*>(this), doc);
    std::string json;
    serializeJson(doc, json);
    oracle::record("save %s %s", T::getFilePath(), json.c_str());
    return oracle::fault != "save";
  }
};
