# SSD native comparisons

These traces use the unmodified FreeInk display drivers from SDK `ebbd3f59a`.
Use an export of that SDK as DISPLAY_TRACE_CPP_SDK when configuring
test/display_trace. Run oracle.py record into a temporary directory with
--case for each single and dual case here. For the failure cases, run
retained_trace_sticky and retained_trace_picco with the failure index
(-1 through 2) and compress stdout with Python lzma.compress.

The SSD1677 configuration traces in ../ssd-config-goldens use the same
reference for variants 18–20 (custom lookup tables) and debug=1 (RAM and
lookup table diagnostics). Run ssd1677_config_{absent,0,1} for each variant
number and compress stdout. The Xteink clock adjustment remains in the
shared oracle. Other historical comparisons remain in place.

The SDK host runner run_ssd_oracle.py also compares reader intent, text,
overlays, and allocation failure directly against the native drivers.
