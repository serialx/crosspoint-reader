#!/bin/bash
# Run from the repository root. The SDK emits static arrays for single-file use.
set -eu

icons=src/components/icons
sdk=freeink-sdk/libs/assets/Icons
output=$(mktemp)
trap 'rm -f "$output"' EXIT

generate() {
  python3 "$sdk/tools/gen_icons.py" --manifest "$icons/$1.manifest" \
    --svgdir "$sdk/lucide/icons" --sizes "$2" --out "$output"
  sed 's/^static const /inline const /' "$output" > "$icons/$1.h"
}

generate headerIcons 32
generate listIcons 24,32
generate readerToolbarIcons 24
generate search32 32
