#include "ClippingSync.h"

#include <BuildScratch.h>
#include <HalMemory.h>
#include <KOReaderCredentialStore.h>
#include <Logging.h>
#include <Memory.h>
#include <SecureHttpClient.h>
#include <strings.h>
#include <xp_clippings.h>

#include <cstring>

#include "ClippingStore.h"

namespace {
// One item per response: 4 KiB text may occupy 24 KiB when JSON-escaped.
// Requests and responses share one buffer.
constexpr size_t BUFFER_SIZE = 32 * 1024;

XpAppText span(const char* bytes, size_t size) { return {reinterpret_cast<const uint8_t*>(bytes), size}; }

bool request(freeink::SecureHttpClient& http, const std::string& url, char* buffer, size_t& received,
             size_t payloadSize = 0) {
  const bool upload = payloadSize != 0;
  if (!http.begin(url)) {
    LOG_ERR("CLIP", "Invalid sync URL");
    return false;
  }
  // addHeader() appends, so a configured Authorization header replaces Basic auth instead of duplicating it.
  bool customAuthorization = false;
  for (const auto& header : KOREADER_STORE.getCustomHeaders()) {
    if (header.name.empty()) continue;
    http.addHeader(header.name, header.value);
    if (strcasecmp(header.name.c_str(), "Authorization") == 0) customAuthorization = true;
  }
  http.addHeader("x-auth-user", KOREADER_STORE.getUsername());
  http.addHeader("x-auth-key", KOREADER_STORE.getMd5Password());
  if (!customAuthorization) http.addHeader("Authorization", KOREADER_STORE.getBasicAuthorization());
  http.addHeader("Content-Type", "application/json");
  received = 0;
  const int status = http.sendRequest(upload ? "PUT" : "GET", reinterpret_cast<const uint8_t*>(buffer), payloadSize,
                                      [&](const uint8_t* data, const size_t length) {
                                        if (length >= BUFFER_SIZE - received) return false;
                                        memcpy(buffer + received, data, length);
                                        received += length;
                                        return true;
                                      });
  if (status != 200 || !http.responseComplete()) {
    LOG_ERR("CLIP", "Clipping sync HTTP %d (complete=%d)", status, http.responseComplete());
    return false;
  }
  buffer[received] = '\0';
  return !upload || xp_clipping_json_ack(span(buffer, received), true);
}
}  // namespace

bool clippingSync::run(const std::string& bookPath, const std::string& documentHash) {
  // Gate before loading files, allocating buffers, or contacting the server.
  if (!KOREADER_STORE.getSyncClippings()) return true;
  if (!KOREADER_STORE.hasCredentials()) return false;
  if (!ClippingStoreFacade::loadForBook(bookPath, "", "", "epub")) return false;
  struct Unload {
    ~Unload() { ClippingStoreFacade::unload(); }
  } unload;

#if defined(CONFIG_IDF_TARGET_ESP32C3) && CONFIG_IDF_TARGET_ESP32C3
  const bool ownScratch = buildscratch::preferOwned();
  auto owned = ownScratch ? makeUniqueNoThrow<char[]>(BUFFER_SIZE) : nullptr;
  const auto releaseScratch = [](char* bytes) { buildscratch::release(reinterpret_cast<uint8_t*>(bytes)); };
  std::unique_ptr<char[], decltype(releaseScratch)> loan(
      ownScratch ? nullptr : reinterpret_cast<char*>(buildscratch::claim(BUFFER_SIZE)), releaseScratch);
  char* buffer = owned ? owned.get() : loan.get();
#else
  auto owned = makeUniqueNoThrow<char[]>(BUFFER_SIZE);
  char* buffer = owned.get();
#endif
  auto http = makeUniqueNoThrow<freeink::SecureHttpClient>();
  auto heap = HalMemory::getDefaultHeap();
  if (!buffer || !http || heap.freeBytes < 40000 || heap.largestBlockBytes < 20000) {
    LOG_ERR("CLIP", "Insufficient heap for clipping sync");
    return false;
  }
  http->setInsecure();
  const std::string url = KOREADER_STORE.getBaseUrl() + "/api/v1/clippings/" + documentHash;
  size_t received = 0;
  // Probe the extension before any upload, even when the user explicitly enabled it.
  if (!request(*http, url + "?cursor=0&limit=1&format=reader", buffer, received) ||
      !xp_clipping_json_ack(span(buffer, received), false)) {
    LOG_ERR("CLIP", "Clipping sync requires a compatible crosspoint-sync server");
    return false;
  }
  if (!ClippingStoreFacade::prepareSync()) return false;

  uint32_t deletionOffset = 0;
  char deletedId[65];
  while (true) {
    if (!ClippingStoreFacade::nextDeletion(deletionOffset, deletedId)) return false;
    if (!deletedId[0]) break;
    XpClippingRecord row{};
    memcpy(row.id, deletedId, strlen(deletedId) + 1);
    const size_t size = xp_clipping_json_upload(reinterpret_cast<uint8_t*>(buffer), BUFFER_SIZE - 1, &row, {}, true);
    if (!size || !request(*http, url, buffer, received, size)) return false;
  }
  if (!ClippingStoreFacade::finishDeletions()) return false;

  std::string text;
  for (size_t i = 0; i < ClippingStoreFacade::clippingCount(); ++i) {
    XpClippingRecord row;
    if (!xp_clippings_p18_copy_row(i, &row)) return false;
    if (!row.pending) continue;
    if (!ClippingStoreFacade::readClippingText(i, text)) return false;
    const size_t size = xp_clipping_json_upload(reinterpret_cast<uint8_t*>(buffer), BUFFER_SIZE - 1, &row,
                                                span(text.data(), text.size()), false);
    if (!size || !request(*http, url, buffer, received, size)) return false;
  }
  if (!ClippingStoreFacade::finishUploads()) return false;

  // ponytail: rescan one book per manual sync; persist an account-scoped cursor if histories grow large.
  uint64_t cursor = 0;
  bool more = false;
  do {
    if (!request(*http, url + "?limit=1&format=reader&cursor=" + std::to_string(cursor), buffer, received) ||
        !xp_clipping_json_page(span(buffer, received), &cursor, &more))
      return false;
  } while (more);
  return true;
}
