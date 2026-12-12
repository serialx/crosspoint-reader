#pragma once
#include <xp_settings.h>

#include "BlePageTurner.h"

namespace bleturner {
extern "C" bool xp_store_ble_read(Config*, const XpStoreJsonOps*);
extern "C" void xp_store_ble_write(const Config*, const XpStoreJsonOps*);
inline bool readJson(Config& config, const XpStoreJsonOps& doc) { return xp_store_ble_read(&config, &doc); }
inline void writeJson(const Config& config, const XpStoreJsonOps& doc) { xp_store_ble_write(&config, &doc); }
}  // namespace bleturner
