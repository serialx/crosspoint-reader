"""Assert the real FreeType manager's rendering parity and shared-face allocation traces."""
import difflib
import json
import hashlib
from pathlib import Path
import subprocess
import sys

parent, candidate, font = sys.argv[1:]
results = []
subprocess.run([candidate, font, "0", "--retry"], capture_output=True, check=True)
expected = json.loads(Path(__file__).with_name("shared-faces.json").read_text())
for executable in (parent, candidate):
    for arg, code in (("--close-default", -6), ("--close-moved", -6), ("--close-closed", 0)):
        result = subprocess.run([executable, arg], capture_output=True, text=True)
        assert result.returncode == code, (executable, arg, result.returncode, result.stderr)
        if code:
            assert "impl != nullptr" in result.stderr, result.stderr
for mode, label in enumerate(("resident-psram", "stream-prefix", "stream-internal-no-ui", "stream-pressure",
                               "resident-six-mib", "prefix-headroom-equal", "prefix-headroom-plus-one",
                               "internal-headroom-equal", "internal-headroom-minus-one", "stream-resident-stream",
                               "empty", "open-failure", "negative-read", "short-read")):
    traces = []
    for executable in (parent, candidate):
        result = subprocess.run([executable, font, str(mode)], capture_output=True, text=True)
        assert result.returncode == 0, (executable, mode, result.returncode, result.stdout, result.stderr)
        assert not result.stderr, result.stderr
        traces.append(result.stdout.splitlines())
    # e70e3f1a shares faces and 472021cb changes font IDs. Compare all
    # pixels, metrics, saves and HAL lifetimes with the independent manager.
    shared = [[line for line in trace if not line.startswith(("STATE ", "ENTRY ", "TOTAL "))]
              for trace in traces]
    assert shared[0] == shared[1], "\n".join(difflib.unified_diff(*shared, fromfile="native", tofile="rust"))
    for before, after in zip(*[[line.split(" ") for line in trace if line.startswith("STATE ")]
                                for trace in traces], strict=True):
        assert before[:4] == after[:4] and before[5] == after[5] and before[-1] == after[-1], (before, after)
    # Pin every changed field too, including the sequence of registrations,
    # every allocation checkpoint, peak, and source read and seek totals.
    digest = hashlib.sha256("\n".join(traces[1]).encode()).hexdigest()
    assert digest == expected[mode], (label, digest, traces[1][-1])
    previous = list(map(int, traces[0][-1].split()[1:]))
    total = list(map(int, traces[1][-1].split()[1:]))
    if mode < 10:
        assert total[0] < previous[0] and total[1] < previous[1], (previous, total)
    else:
        assert traces[0] == traces[1]
    if mode < 10:
        assert any(line.startswith("STATE SCAN ") for line in traces[0])
        assert sum(line.startswith("STATE VARIANT ") for line in traces[0]) == 6
    else:
        assert any(line.startswith("STATE FAILED_RETRY ") for line in traces[0])
    if mode == 3:
        assert any(line.startswith("STATE PRESSURE ") for line in traces[0])
    assert total[2] == total[3], "sources must close after the final face"
    results.append(dict(case=label, requests=total[0], peak=total[1], opens=total[2], closes=total[3],
                        reads=total[4], seeks=total[5], rendering_equal=True, previous_peak=previous[1]))
print(json.dumps(results, indent=2))
