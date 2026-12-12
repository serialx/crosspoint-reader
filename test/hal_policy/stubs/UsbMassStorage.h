#pragma once
#include <Arduino.h>
inline bool usbBegin = true, usbEnd = true;
namespace freeink {
enum class UsbMassStorageState { WaitingForHost, Connected, Accessed, Ejected, Disconnected, IoError, Idle };
class UsbMassStorage {
 public:
  bool begin(int*) {
    puts("usb begin");
    return usbBegin;
  }
  bool disconnectHost() {
    puts("usb disconnect");
    return true;
  }
  bool hostSuspended() const { return false; }
  bool end() {
    puts("usb end");
    return usbEnd;
  }
  UsbMassStorageState state() const { return UsbMassStorageState::Idle; }
};
}  // namespace freeink
