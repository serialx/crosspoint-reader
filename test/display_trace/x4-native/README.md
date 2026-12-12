# X4 UltraChip native traces

The manifest records the native FreeInk SDK and shared facade revisions.
Each file contains a compact trace of the checked-in synthetic page or a
raw driver scenario. Cases share a file only when the bytes after the
controller label are identical. The loader restores the case's own label.

Build the native runners with DISPLAY_TRACE_CPP_SDK. Use the native SDK's
drivers, PanelDriver and LUTs with the shared revision's BoardConfig,
FreeInkDisplay header and source, and bus. Replace the RustPanelDriver
include in FreeInkDisplay.cpp with Uc8253X3Driver.h for the native C3 build.
Compile UcVcom.cpp with the host NVS stub. Use oracle.py and the commands
in extended_oracle.py for the c3, x4pro and x4c UC8179 and UC8279 X4 cases.

UC8279 X4 has one intentional difference. When PSRAM fails, the firmware
skips the native 48000-byte malloc fallback. Use the native fail-0 trace
for both fail-0 and fail--2 and omit its one failed default allocation
event. Keep every subsequent event, including recovery. In the real C3
image, the panel gets rows from band replay. The SDK run_ultrachip.py
runner compares that path separately with native full-frame transfers.
