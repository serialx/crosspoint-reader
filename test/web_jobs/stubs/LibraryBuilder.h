#pragma once
#include "Oracle.h"
namespace library {
inline bool isLibraryBookFile(const std::string& path) { return path.ends_with(".epub"); }
inline void markLibraryIndexDirty() { oracle::record("library-dirty"); }
}  // namespace library
