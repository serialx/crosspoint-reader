#pragma once

namespace BoardConfig {
enum class DisplayController { UC8253, Other };
struct ActiveBoard {
  DisplayController displayController = DisplayController::Other;
};
inline ActiveBoard ACTIVE;
inline bool usesDetectedBandPath() { return false; }
}  // namespace BoardConfig
