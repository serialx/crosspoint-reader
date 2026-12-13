#pragma once

#include <SecureHttpClient.h>
#include <xp_app.h>

#include <memory>
#include <string>

class SyncRequest {
 public:
  static constexpr size_t BUFFER_SIZE = 32 * 1024;
  SyncRequest();
  bool ready() const;
  static std::string account();
  char* body() { return buffer.get(); }
  XpAppText transfer(const std::string& url, size_t payloadSize = 0);

 private:
  std::unique_ptr<char[]> buffer;
  std::unique_ptr<freeink::SecureHttpClient> http;
};

inline XpAppText syncText(const char* data, size_t length) { return {reinterpret_cast<const uint8_t*>(data), length}; }
inline XpAppText syncText(const std::string& s) { return syncText(s.data(), s.size()); }

extern "C" {
bool xp_sync_offered(XpAppText response);
bool xp_session_ack(XpAppText response, XpAppText id);
struct SessionLine {
  int64_t start;
  uint32_t seconds;
  int32_t zone;
  char document[33];
  bool chip;
};
bool xp_session_read(XpAppText bytes, SessionLine* out);
size_t xp_session_encode(char* out, size_t size, const SessionLine* line, XpAppText path, XpAppText title,
                         uint16_t from, uint16_t to);
bool xp_session_offset(XpAppText bytes, XpAppText account, size_t* offset);
size_t xp_session_cursor(char* out, size_t capacity, XpAppText account, size_t offset);
}
