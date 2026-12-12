#pragma once

#include <HttpText.h>
#include <SecureHttpClient.h>

#include <cstddef>

namespace httptransfer {
// Optional outputs borrow storage from one synchronous download.
struct ClientStorage {
  alignas(freeink::SecureHttpClient) std::byte bytes[sizeof(freeink::SecureHttpClient)];
  std::string* challenge = nullptr;
  std::string* disposition = nullptr;
};
// Native SDK, file, radio, string-storage and diagnostic leaves for the Rust HTTP owner.
const XpHttpLeaves& leaves();
}  // namespace httptransfer
