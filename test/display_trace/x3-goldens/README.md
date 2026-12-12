# UC8253 comparison traces

Use the C++ driver at SDK `5e94fe7480f019c89fbf691aef87523eb1b46704` for the
split START and FINISH calls made by these runners. Apply [native.patch](native.patch)
in a disposable export. It takes two cold cleans and differential Half after
cleanup from `ebbd3f59a`, raises the Xteink clock to 16 MHz and uses a two-phase
wait when the assertion poll runs out. The fake panel asserts BUSY at wait entry.
The Rust test for a delayed assertion covers both the 17 ms and 85 ms cases.

Build the four targets below with the C++ backend. Record only the two UC8253
facade cases. For each direct driver, pipe the output for each variant from 0
through 3 to its own file named `x3-<buffers>-<variant>.trace`. SHA256SUMS covers
uncompressed bytes. Use Python lzma.compress with default settings for storage.

```sh
cmake -S test/display_trace -B build/native -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DDISPLAY_TRACE_CPP_SDK=/path/to/patched/export
cmake --build build/native --target display_trace_c3_single display_trace_c3_dual \
    x3_driver_trace_single x3_driver_trace_dual
python3 test/display_trace/oracle.py record --bin-dir build/native --goldens build/native/goldens \
    --case c3-uc8253-single --case c3-uc8253-dual
```

The SDK test `run_x3_oracle.py` separately compares both resident X3 drivers to
the unmodified upstream drivers at `ebbd3f59a` for identical input pictures.
