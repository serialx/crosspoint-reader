#pragma once
#include <cstdint>
inline uint32_t pluginClock = 0;
inline uint32_t millis() { return pluginClock; }
