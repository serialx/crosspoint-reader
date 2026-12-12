#pragma once

#include <builtinFonts/all.h>

#include <cstdlib>

namespace current {
#include <current/BuiltinFontsShared.generated.h>
}  // namespace current

// Only the frozen owner matrix needs the original full-buffer artwork.
struct OwnerFonts {
  const EpdFontData *small, *smallBold, *body, *bodyBold;
};

inline OwnerFonts ownerFonts() {
  if (std::getenv("FBF_TEST_REFERENCES"))
    return {&ubuntu_10_regular, &ubuntu_10_bold, &ubuntu_12_regular, &ubuntu_12_bold};
  return {&current::ubuntu_10_regular, &current::ubuntu_10_bold, &current::ubuntu_12_regular, &current::ubuntu_12_bold};
}
