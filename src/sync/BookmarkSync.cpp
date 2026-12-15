#include "BookmarkSync.h"

#include <HalStorage.h>
#include <KOReaderCredentialStore.h>
#include <mbedtls/sha256.h>

#include <cstring>

#include "SyncRequest.h"
#include "util/BookmarkUtil.h"

// The server uses the first eight SHA-256 bytes as lowercase hexadecimal.
extern "C" bool xp_bookmark_digest(XpAppText xpath, uint8_t* out) {
  uint8_t digest[32];
  if (mbedtls_sha256(xpath.data, xpath.len, digest, 0) != 0) return false;
  constexpr char hex[] = "0123456789abcdef";
  for (size_t i = 0; i < 8; ++i) {
    out[2 * i] = hex[digest[i] >> 4];
    out[2 * i + 1] = hex[digest[i] & 15];
  }
  return true;
}

extern "C" bool xp_bookmark_sync(const BookmarkPorts*, XpAppText previous, XpAppText account, char* buffer,
                                 size_t size);

bool bookmarkSync::run(SyncRequest& sync, const std::string& bookPath, const std::string& documentHash) {
  if (!sync.ready()) return false;
  const auto path = BookmarkUtil::getBookmarkPath(bookPath);
  // A loss of power between the two SDK renames leaves the old file in .bak.
  // The next writeFileAtomic restores it before staging another replacement.
  const auto backup = path + ".bak";
  const bool interrupted = Storage.exists(backup.c_str());
  if (interrupted && Storage.exists(path.c_str())) return false;
  const auto& source = interrupted ? backup : path;
  std::string previous;
  if (Storage.exists(source.c_str())) {
    if (!Storage.readFileToString("BKM", source, 50000, previous)) return false;
  } else {
    previous = R"({"bookmarks":[]})";
  }
  struct Context {
    SyncRequest& request;
    const std::string& path;
    std::string url;
  } ctx{sync, path, KOREADER_STORE.getBaseUrl() + "/api/v1/bookmarks/" + documentHash};
  const BookmarkPorts ports{&ctx, xp_bookmark_digest,
                            [](void* opaque, uint64_t cursor, size_t size) {
                              auto& c = *static_cast<Context*>(opaque);
                              if (size) return c.request.transfer(c.url, size).len;
                              return c.request.transfer(c.url + "?limit=10&cursor=" + std::to_string(cursor)).len;
                            },
                            [](void* opaque, XpAppText bytes) {
                              Storage.mkdir(BookmarkUtil::getBookmarksDir().c_str());
                              return Storage.writeFileAtomic(static_cast<Context*>(opaque)->path.c_str(), bytes.data,
                                                             bytes.len);
                            }};
  const auto account = SyncRequest::account() + "#" + documentHash;
  return xp_bookmark_sync(&ports, syncText(previous), syncText(account), sync.body(), SyncRequest::BUFFER_SIZE);
}
