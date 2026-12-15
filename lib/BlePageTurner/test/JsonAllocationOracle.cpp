// Replay the exact persisted shapes from the former DOM allocation-failure oracle.
#include <fstream>
#include <iostream>
#include <string>

#include "BleStoreWire.h"

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  std::ifstream input(argv[1]);
  std::string line;
  size_t cases = 0;
  while (std::getline(input, line)) {
    if (!line.starts_with("case ")) continue;
    auto start = line.find("overflow ");
    if (start == line.npos) return 2;
    const auto file = line.substr(start + 11);
    if (!std::getline(input, line) || !line.starts_with("reload ")) return 2;
    bleturner::Config config;
    const bool loaded =
        wire_test::read("settings.json", file, [&](const auto& ops) { return bleturner::readJson(config, ops); });
    const std::string bytes = wire_test::write([&](const auto& ops) { bleturner::writeJson(config, ops); });
    if (line != std::string("reload ") + (loaded ? "1 " : "0 ") + bytes) {
      std::cerr << "BLE allocation fixture " << cases << " changed on reload\n";
      return 1;
    }
    ++cases;
  }
  if (cases != 104) return 2;
  std::cout << cases << " released DOM allocation cases reloaded\n";
}
