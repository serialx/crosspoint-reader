#include "SyncRequest.h"

#include <HalMemory.h>
#include <KOReaderCredentialStore.h>
#include <Logging.h>
#include <Memory.h>
#include <strings.h>

#include <cstring>

SyncRequest::SyncRequest() {
  buffer.reset(makeUniqueNoThrow<char[]>(BUFFER_SIZE).release());
  http = makeUniqueNoThrow<freeink::SecureHttpClient>();
  if (http) http->setInsecure();
}

bool SyncRequest::ready() const {
  const auto heap = HalMemory::getDefaultHeap();
  return buffer && http && heap.freeBytes >= 40000 && heap.largestBlockBytes >= 20000;
}

std::string SyncRequest::account() { return KOREADER_STORE.getUsername() + "@" + KOREADER_STORE.getBaseUrl(); }

XpAppText SyncRequest::transfer(const std::string& url, size_t payloadSize) {
  if (!ready() || payloadSize >= BUFFER_SIZE) return {};
  const char* method = payloadSize ? "PUT" : "GET";
  if (!http->begin(url)) {
    LOG_ERR("SYNC", "Invalid sync URL");
    return {};
  }
  // addHeader() appends, so a configured Authorization header replaces Basic auth instead of duplicating it.
  bool customAuthorization = false;
  for (const auto& header : KOREADER_STORE.getCustomHeaders()) {
    if (header.name.empty()) continue;
    http->addHeader(header.name, header.value);
    if (strcasecmp(header.name.c_str(), "Authorization") == 0) customAuthorization = true;
  }
  http->addHeader("x-auth-user", KOREADER_STORE.getUsername());
  http->addHeader("x-auth-key", KOREADER_STORE.getMd5Password());
  if (!customAuthorization) http->addHeader("Authorization", KOREADER_STORE.getBasicAuthorization());
  http->addHeader("Content-Type", "application/json");
  size_t received = 0;
  bool overflow = false;
  const int status = http->sendRequest(method, reinterpret_cast<const uint8_t*>(buffer.get()), payloadSize,
                                       [&](const uint8_t* data, const size_t length) {
                                         if (length >= BUFFER_SIZE - received) {
                                           overflow = true;
                                           return false;
                                         }
                                         memcpy(buffer.get() + received, data, length);
                                         received += length;
                                         return true;
                                       });
  if (overflow || status != 200 || !http->responseComplete()) {
    LOG_ERR("SYNC", "HTTP %d (complete=%d)", status, http->responseComplete());
    return {};
  }
  return syncText(buffer.get(), received);
}
