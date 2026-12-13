"""Keep the current failures visible until each owner admits its own labels.

The executable alone is strict. A crash, missing coverage, or any change to
the known gaps fails this characterization test, including an owner fix.
"""
import subprocess
import sys

exe, owner = sys.argv[1:]
for mode in ("cold", "warm"):
    run = subprocess.run([exe, owner, mode], stdout=subprocess.PIPE, text=True)
    print(mode, run.stdout, sep="\n", flush=True)
    if run.returncode != 1:
        raise SystemExit(f"{owner} {mode}: expected the recorded gaps, got exit {run.returncode}")

    # The body is always admitted, including the ligature added by the SD pool.
    # No overlay batch is admitted on the current firmware.
    short = " fiאב한" if mode == "cold" else " אב한ﬁ"
    gaps = {"1322569422/0": short}
    if owner == "Image":
        gaps["1322569422/0"] += "<>elnorvy…"
    if owner == "Definition":
        gaps["1831230762/1"] = " acdefgilnortuvxyאב…한" if mode == "cold" else " acefgilnortuvxyאב…한ﬁ"

    expected = set()
    for phase in ([owner] if owner == "Image" else [owner, "detach", "repeat"]):
        for face, chars in gaps.items():
            expected.update(f"{phase} {face} U+{ord(ch):04X} missing" for ch in chars)
        if owner != "Image":
            expected.update(f"{phase} -1769521860/0 U+{ord(ch):04X} ok" for ch in "ﬁre")
    actual = set()
    for line in run.stdout.splitlines():
        if " U+" in line:
            key, counts = line.rsplit(" ", 1)
            missed, requests = map(int, counts.split("/"))
            if not requests or missed != (requests if key.endswith(" missing") else 0):
                raise SystemExit(f"{owner} {mode}: inconsistent glyph counts {line}")
            actual.add(key)
    if actual != expected:
        raise SystemExit(f"{owner} {mode}: changed glyphs {sorted(actual ^ expected)}")
