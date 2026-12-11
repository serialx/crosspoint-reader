#pragma once

#include "../../../test/support/StoreWire.h"
#include "BlePageTurnerJson.h"

namespace bleturner {
inline bool readJson(Config& config, JsonVariantConst fixture) {
  std::string bytes;
  serializeJson(fixture, bytes);
  return wire_test::read("settings.json", bytes, [&](const auto& ops) { return readJson(config, ops); });
}
inline void writeJson(const Config& config, JsonDocument& doc) {
  const auto bytes = wire_test::write([&](const auto& ops) { writeJson(config, ops); });
  deserializeJson(doc, bytes);
}
}  // namespace bleturner
