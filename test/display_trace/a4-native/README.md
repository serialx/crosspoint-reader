# EEGO A4 traces

The oracle is the FreeInk SDK native UC8279C A4 driver and LUT at
`ebbd3f59a2d3488bc64797193b599ef754ec8fe1` with the shared display facade
at `c90606f2`. The host VCOM adapter supplies empty history, so wake uses
the stock 0x32 value. The SDK host test covers measured voltage separately.

Use the native A4 target of `test/display_trace` with the C++ SDK option.
Keep the fork facade, replace the A4 driver source, header and LUT with
the native files, and omit the unused Rust adapter include in the native
facade build. Link a stub returning the fallback voltage and declining
measurement. Record both A4 cases with `oracle.py record` and the A4 commands
from `extended_oracle.py` with the same native executables. Use the default
compact format and the checked-in synthetic fixture.

The manifest maps each case to its compressed trace. Identical traces share
a file. The older fixtures remain available for historical comparisons.
