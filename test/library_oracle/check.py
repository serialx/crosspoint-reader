#!/usr/bin/env python3
"""Compare the fold-5 byte stream and the open-entry recovery fault matrix."""
import gzip
import pathlib
import subprocess
import sys

expected = gzip.decompress(pathlib.Path(__file__).with_name(sys.argv[2] if len(sys.argv) > 2 else 'golden.bin.gz').read_bytes())
if len(sys.argv) == 2:
    expected = expected.replace(b'CLX1\x02\x04', b'CLX1\x02\x05')
    # One random input contains U+05C8. Fold 5 skips it between A and r.
    def field(value):
        return len(value).to_bytes(8, 'little') + value

    for before, after in [(b'4sm9 rs a r d f w s\xc6\xbd z', b'4sm9 rs ar d f w s\xc6\xbd z'),
                          (b'4sm9 rs', b'4sm9 ar rs'),
                          (b'z 4sm9 rs a r d f w s\xc6\xbd', b'z 4sm9 rs ar d f w s\xc6\xbd')]:
        assert expected.count(field(before)) == 1
        expected = expected.replace(field(before), field(after))
actual = subprocess.check_output([sys.argv[1], *sys.argv[3:]])
if actual != expected:
    at = next((i for i, (a, b) in enumerate(zip(actual, expected)) if a != b), min(len(actual), len(expected)))
    raise SystemExit(f'Library oracle differs at byte {at}: got {len(actual)} bytes, expected {len(expected)}')
print(f'Library oracle: {len(actual)} bytes identical')
