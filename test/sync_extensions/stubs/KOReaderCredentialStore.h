#pragma once
#include <string>
#include <vector>

enum class DocumentMatchMethod { FILENAME, BINARY };
enum class KOReaderServerType { KOSYNC, CROSSPOINT };
struct SyncCredentials {
  KOReaderServerType serverType = KOReaderServerType::CROSSPOINT;
  KOReaderServerType getServerType() const { return serverType; }
  DocumentMatchMethod getMatchMethod() const { return DocumentMatchMethod::FILENAME; }
  std::string account = "reader";
  struct Header {
    std::string name, value;
  };
  bool enabled = true;
  std::vector<Header> customHeaders;
  bool getSyncClippings() const { return enabled; }
  bool hasCredentials() const { return true; }
  const std::vector<Header>& getCustomHeaders() const { return customHeaders; }
  std::string getUsername() const { return account; }
  std::string getMd5Password() const { return "key"; }
  std::string getBasicAuthorization() const { return "Basic cmVhZGVyOnBhc3M="; }
  std::string getBaseUrl() const { return "https://sync.test"; }
};
inline SyncCredentials syncCredentials;
#define KOREADER_STORE syncCredentials
