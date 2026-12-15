#ifdef NDEBUG
#undef NDEBUG
#endif
#include <ArduinoJson.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderSyncClient.h>
#include <SecureHttpClient.h>
#include <xp_json.h>

#include <cassert>
#include <cmath>
#include <string>

int wireOracle() {
  KOREADER_STORE.setCredentials("generated", "fixture");
  KOREADER_STORE.setServerType(static_cast<KOReaderServerType>(2));
  for (const std::string value : {"null", "true", "false", "{}", "[]", "-1", "1.75", "65535", "65536", "4294967295",
                                  "9223372036854775808", "-9223372036854775808", "1e200", "\"3.5\"", "\"bad\"",
                                  "\"a\\u0000b\"", "\"\\ud83d\\ude42\"", "{\"foo\":1,\"foo\":2}"}) {
    fake::response = "{\"device_id\":" + value + ",\"progress\":" + value + ",\"device\":" + value +
                     ",\"percentage\":" + value + ",\"timestamp\":" + value + ",\"position\":{\"spine\":" + value +
                     ",\"pctQ\":" + value + ",\"pages\":" + value + ",\"xpath\":" + value + "}}";
    JsonDocument old;
    assert(!deserializeJson(old, fake::response));
    KOReaderProgress state{};
    assert(KOReaderSyncClient::getProgress("doc", state) == KOReaderSyncClient::OK);
    assert(state.document == "doc" && state.progress == old["progress"].as<std::string>());
    assert(state.deviceId == old["device_id"].as<std::string>() && state.device == old["device"].as<std::string>());
    assert(state.timestamp == old["timestamp"].as<int64_t>() && state.percentage == old["percentage"].as<float>());
    const auto pos = old["position"];
    assert(state.position && state.position->pctQ == pos["pctQ"].as<uint32_t>());
    assert(state.position->spineIndex == pos["spine"].as<uint16_t>());
    assert(state.position->totalPages == std::max<uint16_t>(1, pos["pages"].as<uint16_t>()));
    assert(state.position->xpath == (pos["xpath"] | ""));
  }
  const std::string valid = R"({"unknown":{"escaped":"\u1234"},"progress":"new","position":{"pages":12}})";
  for (size_t n = 0; n < valid.size(); ++n) {
    fake::response = valid.substr(0, n);
    KOReaderProgress state{};
    state.progress = "before";
    assert(KOReaderSyncClient::getProgress("doc", state) == KOReaderSyncClient::JSON_ERROR);
    assert(state.document.empty() && state.progress == "before" && !state.position);
  }
  KOReaderProgress upload{};
  upload.metadata.emplace();
  upload.metadata->extraJson = R"({"book_id":00123})";
  fake::httpTrace.clear();
  assert(KOReaderSyncClient::updateProgress(upload) == KOReaderSyncClient::OK);
  bool found = false;
  for (const auto& entry : fake::httpTrace) {
    if (entry.rfind("PUT:", 0) != 0) continue;
    JsonDocument downgrade;
    assert(!deserializeJson(downgrade, entry.substr(4)));
    assert(downgrade["metadata"]["book_id"].as<int>() == 123);
    found = true;
  }
  assert(found);
  for (const size_t length : {65535, 65536}) {
    upload.document.assign(length, 'x');
    JsonDocument released;
    released["document"] = JsonString(upload.document.data(), upload.document.size());
    fake::httpTrace.clear();
    assert(KOReaderSyncClient::updateProgress(upload) == KOReaderSyncClient::OK);
    bool sent = false;
    for (const auto& entry : fake::httpTrace) {
      if (entry.rfind("PUT:", 0) != 0) continue;
      JsonDocument check;
      assert(!deserializeJson(check, entry.substr(4)));
      assert(check["document"] == released["document"]);
      sent = true;
    }
    assert(sent);
  }
  for (unsigned i = 0; i <= 255; ++i) {
    const std::string id{'a', static_cast<char>(i), 'z'};
    std::string wire;
    xp_json_write_string(reinterpret_cast<const uint8_t*>(id.data()), id.size(), &wire,
                         [](void* out, const uint8_t* data, size_t n) {
                           static_cast<std::string*>(out)->append(reinterpret_cast<const char*>(data), n);
                         });
    JsonDocument downgrade;
    assert(!deserializeJson(downgrade, wire));
    const auto str = downgrade.as<JsonString>();
    assert(std::string(str.c_str(), str.size()) == id);
  }
  for (const size_t depth : {10, 11, 31, 32, 33}) {
    const std::string license = std::string(depth, '[') + "{}" + std::string(depth, ']');
    assert(xp_json_license_document(reinterpret_cast<const uint8_t*>(license.data()), license.size(), 32) ==
           (depth + 1 <= 32));
    assert(!xp_json_license_document(reinterpret_cast<const uint8_t*>(license.data()), license.size() - 1, 32));
  }
  return 0;
}
