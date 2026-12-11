// ArduinoJson is used only to construct and inspect generated differential fixtures.
#pragma once
#include <ArduinoJson.h>
#include <xp_settings.h>

#include <cstdlib>
#include <string>
#include <string_view>

namespace wire_test {
template <class F>
bool read(const char* path, std::string_view input, F visit) {
  XpStoreInputStorage storage;
  XpStoreJsonOps api{};
  if (xp_store_input(&storage, path, {reinterpret_cast<const uint8_t*>(input.data()), input.size()}, &api))
    return false;
  const bool result = visit(api);
  xp_store_input_close(&storage);
  return result;
}
template <class F>
std::string write(F visit) {
  std::string bytes;
  XpStoreOutputStorage storage;
  XpStoreJsonOps api{};
  xp_store_output(
      &storage, &bytes,
      [](void* p, const uint8_t* data, size_t len) {
        static_cast<std::string*>(p)->append(reinterpret_cast<const char*>(data), len);
        return true;
      },
      &api);
  visit(api);
  if (!xp_store_output_finish(&api)) std::abort();
  return bytes;
}
template <class T>
bool load(T& store, JsonVariantConst doc) {
  std::string fixture;
  serializeJson(doc, fixture);
  return read(store.getFilePath(), fixture, [&](auto& api) { return store.fromJson(api); });
}
template <class T>
void save(const T& store, JsonDocument& doc) {
  auto text = write([&](auto& api) { store.toJson(api); });
  deserializeJson(doc, text);
}
}  // namespace wire_test
