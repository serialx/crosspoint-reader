#pragma once
#include <cstdio>
namespace BoardConfig {
enum class Board { XteinkX3, XteinkX3Uc8279, XteinkX4, XteinkX4Pro, XteinkX4Classic, Other };
enum class DisplayController { UC8253, UC8279, UC8179 };
enum class InputStyle { XteinkAdcLadder };
struct Config {
  InputStyle inputStyle = InputStyle::XteinkAdcLadder;
  int batteryAdc = 0;
  struct {
    int gaugeAddr = 0;
  } batteryGauge;
  Board board = Board::XteinkX4;
  DisplayController displayController = DisplayController::UC8253;
  int usbDetect = 20;
  bool usbDetectActiveHigh = true;
  struct {
    int8_t back = -1, confirm = -1, left = -1, right = -1, up = -1, down = -1;
    int power = 6;
  } input;
};
inline Config ACTIVE;
inline void selectDevice(Board b) {
  printf("board %u\n", unsigned(b));
  ACTIVE.board = b;
}
inline bool hasHomeKey() { return false; }
inline bool isPaperMono() { return false; }
inline bool isM5PaperV11() { return false; }
inline bool isX4Pro() { return ACTIVE.board == Board::XteinkX4Pro; }
inline bool isX4Classic() { return ACTIVE.board == Board::XteinkX4Classic; }
inline bool isEegoA4() { return false; }
inline bool isSticky() { return false; }
inline bool isMetalioEInk4() { return false; }
inline bool usesDetectedBandPath() { return false; }
}  // namespace BoardConfig
enum gpio_num_t { GPIO_NUM_13 = 13 };
