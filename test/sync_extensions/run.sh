#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
cmake --build build/test --target SyncExtensionsTest
ctest --test-dir build/test -R '^SyncExtensionsTest$' --output-on-failure
