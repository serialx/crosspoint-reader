// The released length-aware serializer is the wire oracle for generated identity and display fields.
#pragma once

#include <stdexcept>

#include "../support/StoreWire.h"

namespace {
void checkReleasedField(const char* file, const XpStoreJsonPath& path) {
  for (unsigned i = 0; i < 256; ++i) {
    JsonDocument old;
    const std::string value{'a', static_cast<char>(i), 'z'};
    auto root = old[path.key];
    if (path.index == SIZE_MAX)
      root = value;
    else if (path.subindex == SIZE_MAX)
      root[path.index][path.field] = value;
    else
      root[path.index][path.field][path.subindex][path.subfield] = value;
    std::string bytes;
    serializeJson(old, bytes);
    const bool equal = wire_test::read(file, bytes, [&](const auto& doc) {
      const auto text = doc.text(doc.ctx, &path);
      return std::string_view(reinterpret_cast<const char*>(text.data), text.len) == std::string_view(value.c_str());
    });
    if (!equal) throw std::runtime_error(std::string(file) + " " + path.key + " byte " + std::to_string(i));
  }
}
void checkReleasedFields() {
  auto root = [](const char* file, const char* key) {
    checkReleasedField(file, {key, SIZE_MAX, nullptr, SIZE_MAX, nullptr, true});
  };
  auto row = [](const char* file, const char* key, const char* field) {
    checkReleasedField(file, {key, 0, field, SIZE_MAX, nullptr, true});
  };
  root("state.json", "openEpubPath");
  for (auto key : {"path", "title", "author", "coverBmpPath"}) row("recent.json", "books", key);
  root("wifi.json", "lastConnectedSsid");
  row("wifi.json", "credentials", "ssid");
  for (auto key : {"name", "username", "url"}) row("opds.json", "servers", key);
  checkReleasedField("opds.json", {"servers", 0, "headers", 0, "name", true});
  for (auto key : {"url", "refresh_url"}) row("opds_tokens.json", "tokens", key);
  row("lcp_passphrases.json", "passphrases", "provider");
  root("lcp_device.json", "device_id");
  for (auto key : {"username", "serverUrl"}) root("koreader.json", key);
  row("koreader.json", "headers", "name");
  for (auto key : {"opdsDownloadFolder", "sdFontFamilyName", "dictionaryName", "blePeerAddr", "blePeerName"})
    root("settings.json", key);
  row("settings.json", "bleRemotes", "addr");
  for (auto file : {"state.json", "settings.json", "recent.json", "wifi.json", "opds.json", "opds_tokens.json",
                    "lcp_passphrases.json", "lcp_device.json", "koreader.json"}) {
    for (char byte : {'\x01', '\x7f', static_cast<char>(0xff)}) {
      const auto fixture = std::string("{\"unrelated\":\"") + byte + "\"}";
      const bool valid = wire_test::read(file, fixture, [](const auto&) { return true; });
      if (valid != (byte == '\x7f')) throw std::runtime_error(file);
    }
  }
}
}  // namespace
