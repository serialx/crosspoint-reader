#include "PluginHttp.h"

#include <HalStorage.h>
#include <Logging.h>
#include <SecureHttpClient.h>
#include <xp_plugin.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "network/ProtectedPaths.h"
#include "network/WifiPowerSaveGuard.h"

namespace {
XpPluginSpan span(const std::string& s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }
XpPluginSpan span(const char* s) { return {reinterpret_cast<const uint8_t*>(s), s ? strlen(s) : 0}; }
constexpr size_t MAX_TOKEN_FILE_SIZE = 2 * 1024;

// Resolves the caller's reused TLS session (or `tmp`) into a configured,
// connected client, or nullptr on failure.
freeink::SecureHttpClient* openClient(freeink::SecureHttpClient* session, freeink::SecureHttpClient& tmp,
                                      const std::string& url, const pluginhttp::Headers& headers,
                                      const std::function<bool()>& shouldAbort = nullptr) {
  freeink::SecureHttpClient& http = session ? *session : tmp;
  http.setUserAgent("CrossPoint");
  // Same trust posture as every other SecureNet consumer: no CA bundle ships
  // with the transport, so verification is skipped; traffic stays encrypted.
  http.setInsecure();
  http.setTimeout(30000);
  {
    const std::string escaped = pluginhttp::escapeUrl(url);
    if (!http.begin(escaped.empty() ? url : escaped)) return nullptr;
  }
  if (!http.connect(shouldAbort)) return nullptr;
  for (const auto& h : headers) http.addHeader(h.first, h.second);
  return &http;
}
}  // namespace

namespace pluginhttp {

Value resolvePath(const Value& node, const std::string& dotted) { return {xp_plugin_resolve(node.view, span(dotted))}; }

std::string variantToString(const Value& value) {
  if (value.kind() == XP_JSON_STRING) return value.text();
  int64_t n;
  return xp_json_slice_integer(value.view, &n) ? std::to_string(n) : std::string{};
}

void substituteAll(std::string& s, const char* key, const std::string& value) {
  const XpPluginString text{&s, [](void* ctx) { return span(*static_cast<std::string*>(ctx)); },
                            [](void* ctx, size_t pos, size_t len, XpPluginSpan value) {
                              static_cast<std::string*>(ctx)->replace(
                                  pos, len, reinterpret_cast<const char*>(value.data), value.len);
                            }};
  xp_plugin_substitute(&text, span(key), span(value), &s == &value);
}

XpPluginRequest requestOutput(RequestSpec& out) {
  static const XpPluginRequest targetCallbacks{nullptr,
                                               [](void* p, uint32_t field, XpPluginSpan s) {
                                                 auto& r = *static_cast<RequestSpec*>(p);
                                                 std::string* fields[] = {&r.url, &r.method, &r.body};
                                                 fields[field]->assign(reinterpret_cast<const char*>(s.data), s.len);
                                               },
                                               [](void* p, XpPluginSpan key, XpPluginSpan value) {
                                                 static_cast<RequestSpec*>(p)->headers.emplace_back(
                                                     std::string(reinterpret_cast<const char*>(key.data), key.len),
                                                     std::string(reinterpret_cast<const char*>(value.data), value.len));
                                               },
                                               [](void* p, size_t count) {
                                                 auto& h = static_cast<RequestSpec*>(p)->headers;
                                                 h.clear();
                                                 h.reserve(count);
                                               }};
  auto target = targetCallbacks;
  target.ctx = &out;
  return target;
}

void readRequest(const Value& node, const char* defaultMethod, RequestSpec& out) {
  auto target = requestOutput(out);
  xp_plugin_read_request(node.view, span(defaultMethod), &target);
}

void readHeaders(const Value& node, Headers& out) {
  static const XpPluginRequest targetCallbacks{nullptr, nullptr,
                                               [](void* p, XpPluginSpan key, XpPluginSpan value) {
                                                 static_cast<Headers*>(p)->emplace_back(
                                                     std::string(reinterpret_cast<const char*>(key.data), key.len),
                                                     std::string(reinterpret_cast<const char*>(value.data), value.len));
                                               },
                                               [](void* p, size_t count) {
                                                 auto& h = *static_cast<Headers*>(p);
                                                 h.clear();
                                                 h.reserve(count);
                                               }};
  auto target = targetCallbacks;
  target.ctx = &out;
  xp_plugin_read_headers(node.view, &target);
}

std::string urlEncodeQuery(const std::string& s) {
  std::string out;
  out.reserve(s.size() * 3);
  xp_plugin_encode(span(s), &out, [](void* ctx, XpPluginSpan part) {
    static_cast<std::string*>(ctx)->append(reinterpret_cast<const char*>(part.data), part.len);
  });
  return out;
}

std::string escapeUrl(const std::string& url) {
  const auto kept = [](unsigned char c) { return c > 0x20 && c < 0x7F; };
  const auto escaped = std::count_if(url.begin(), url.end(), [&](unsigned char c) { return !kept(c); });
  if (escaped == 0) return {};
  constexpr char HEX_DIGITS[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(url.size() + 2 * escaped);
  for (const unsigned char c : url) {
    if (kept(c)) {
      out += static_cast<char>(c);
    } else {
      out += '%';
      out += HEX_DIGITS[c >> 4];
      out += HEX_DIGITS[c & 0x0F];
    }
  }
  return out;
}

std::string inPluginDir(const std::string& pluginDir, const char* path) {
  if (!xp_plugin_relative(span(path))) return path ? path : "";
  return pluginDir + "/" + path;
}

// A manifest may not point the firmware at a credential store.
static bool allowedFile(const std::string& file) {
  if (protectedpaths::isPluginPath(file)) return true;
  LOG_ERR("PHTP", "Manifest file not allowed: %s", file.c_str());
  return false;
}

bool loadTokenFromFile(const std::string& file, const std::string& path, std::string& out) {
  out.clear();
  struct Context {
    const std::string& file;
    const std::string& path;
    std::string& out;
    std::string raw;
    Value doc;
  } context{file, path, out, {}, {}};
  const XpPluginOps ops{&context, [](void* p, uint32_t operation, uint64_t) -> uint64_t {
                          auto& c = *static_cast<Context*>(p);
                          switch (static_cast<XpPluginTokenOp>(operation)) {
                            case XP_PLUGIN_TOKEN_ALLOWED:
                              return allowedFile(c.file);
                            case XP_PLUGIN_TOKEN_READ:
                              return Storage.readFileToString("PHTP", c.file, MAX_TOKEN_FILE_SIZE, c.raw) &&
                                     xp_plugin_saved_document(reinterpret_cast<const uint8_t*>(c.raw.data()),
                                                              c.raw.size(), true, &c.doc.view);
                            case XP_PLUGIN_TOKEN_EXTRACT:
                              c.out = variantToString(resolvePath(c.doc, c.path));
                              return !c.out.empty();
                            default:
                              return 0;
                          }
                        }};
  return xp_plugin_load_token(file.empty(), &ops);
}

bool saveTextFile(const char* path, const char* text) {
  String bytes;
  return bytes.concat(text, strlen(text)) && Storage.writeFile(path, bytes);
}

bool saveTokenToFile(const std::string& file, const std::string& path, const std::string& value) {
  struct Context {
    const std::string& file;
    size_t size = 0;
    HalFile handle;
  } context{file, {}, {}};
  const XpPluginOps ops{&context, [](void* p, uint32_t operation, uint64_t argument) -> uint64_t {
                          auto& c = *static_cast<Context*>(p);
                          switch (static_cast<XpPluginTokenOp>(operation)) {
                            case XP_PLUGIN_TOKEN_ALLOWED:
                              return allowedFile(c.file);
                            case XP_PLUGIN_TOKEN_OPEN:
                              return Storage.openFileForWrite("PHTP", c.file, c.handle);
                            case XP_PLUGIN_TOKEN_FLUSH:
                              c.handle.flush();
                              break;
                            case XP_PLUGIN_TOKEN_CLOSE:
                              if (c.handle.isOpen()) c.handle.close();
                              break;
                            case XP_PLUGIN_TOKEN_REMOVE:
                              Storage.remove(c.file.c_str());
                              break;
                            case XP_PLUGIN_TOKEN_SHORT:
                              LOG_ERR("PHTP", "short token write (%u of %u)", static_cast<unsigned>(argument),
                                      static_cast<unsigned>(c.size));
                              break;
                            default:
                              break;
                          }
                          return 0;
                        }};
  return xp_plugin_save_token(file.empty(), span(path), span(value), &ops, [](void* p, XpPluginSpan bytes) {
    auto& c = *static_cast<Context*>(p);
    c.size = bytes.len;
    return c.handle.write(bytes.data, bytes.len);
  });
}

static void loadFields(const std::string& file, Headers& out, bool bookMetadata) {
  out.clear();
  if (file.empty()) return;
  if (!allowedFile(file)) return;
  std::string raw;
  if (!Storage.readFileToString("PHTP", file, MAX_TOKEN_FILE_SIZE, raw)) return;
  if (bookMetadata && !xp_plugin_sidecar_document(reinterpret_cast<uint8_t*>(raw.data()), raw.size())) return;
  Value doc;
  if (!doc.parse(raw)) return;
  out.reserve(doc.size());
  Value key, value;
  size_t cursor = 0;
  while (doc.pair(cursor, key, value)) out.emplace_back(key.text(), variantToString(value));
}

void loadConfigFile(const std::string& file, Headers& out) { loadFields(file, out, false); }

void loadBookMetadata(const std::string& file, Headers& out) { loadFields(file, out, true); }

int request(freeink::SecureHttpClient* session, const std::string& url, const std::string& method,
            const std::string& body, const Headers& headers, String& out, const size_t maxResponse,
            Headers* responseHeaders, const std::function<bool()>& shouldAbort) {
  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient tmp;
  freeink::SecureHttpClient* httpPtr = openClient(session, tmp, url, headers, shouldAbort);
  if (!httpPtr) return -1;
  freeink::SecureHttpClient& http = *httpPtr;

  out.remove(0);
  size_t reserved = 0;
  bool overflow = false;
  const int status = http.sendRequest(
      method.c_str(), reinterpret_cast<const uint8_t*>(body.data()), body.size(),
      [&](const uint8_t* data, size_t len) {
        if (!xp_plugin_receive(out.length(), len, maxResponse, &reserved)) {
          overflow = true;
          return false;
        }
        if (!out.reserve(reserved) || !out.concat(reinterpret_cast<const char*>(data), len)) {
          overflow = true;
          return false;
        }
        return true;
      },
      shouldAbort);
  if (responseHeaders) *responseHeaders = http.getHeaders();
  // Error statuses still return their body: OAuth device-code polling carries
  // its state ("authorization_pending") in 4xx response bodies.
  if (!xp_plugin_http_ok(status, overflow, http.responseComplete())) {
    LOG_ERR("PHTP", "API request failed: status=%d overflow=%d complete=%d %s", status, overflow,
            http.responseComplete(), url.c_str());
    return -1;
  }
  return status;
}

int requestToFile(freeink::SecureHttpClient* session, const std::string& url, const std::string& method,
                  const std::string& body, const Headers& headers, const char* destPath, const size_t maxResponse) {
  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient tmp;
  freeink::SecureHttpClient* httpPtr = openClient(session, tmp, url, headers);
  if (!httpPtr) return -1;
  freeink::SecureHttpClient& http = *httpPtr;

  int status = -1;
  bool writeOk = true;
  {
    size_t written = 0;
    HalFile file;
    if (!Storage.openFileForWrite("PHTP", destPath, file)) return -1;
    status = http.sendRequest(method.c_str(), reinterpret_cast<const uint8_t*>(body.data()), body.size(),
                              [&](const uint8_t* data, size_t len) {
                                size_t reserved = 0;
                                if (!xp_plugin_receive(written, len, maxResponse, &reserved)) {
                                  writeOk = false;
                                  return false;
                                }
                                if (file.write(data, len) != len) {
                                  writeOk = false;
                                  return false;
                                }
                                written += len;
                                return true;
                              });
    file.flush();
    // file closed at scope exit, before any Storage.remove of destPath
  }
  if (!xp_plugin_http_ok(status, !writeOk, http.responseComplete())) {
    LOG_ERR("PHTP", "API request (to file) failed: status=%d writeOk=%d complete=%d %s", status, writeOk,
            http.responseComplete(), url.c_str());
    Storage.remove(destPath);
    return -1;
  }
  return status;
}

bool mintPasswordToken(freeink::SecureHttpClient* session, const std::string& url, const std::string& method,
                       const std::string& body, const Headers& headers, const std::string& tokenPath,
                       std::string& outToken) {
  String response;
  constexpr size_t MAX_AUTH_RESPONSE = 8 * 1024;
  const int status = request(session, url, method, body, headers, response, MAX_AUTH_RESPONSE);
  if (!xp_plugin_mint_status(status)) return false;
  Value doc;
  if (!doc.parse({response.c_str(), response.length()})) return false;
  outToken = variantToString(resolvePath(doc, tokenPath));
  return !outToken.empty();
}

}  // namespace pluginhttp
