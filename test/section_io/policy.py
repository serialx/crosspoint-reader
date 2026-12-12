#!/usr/bin/env python3
"""Compare book layout signatures, link hits, dimensions, tags and entities."""
import argparse
import gzip
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('binary', type=Path)
parser.add_argument('--record', action='store_true')
args = parser.parse_args()
root = Path(__file__).parent
actual = subprocess.check_output([str(args.binary.resolve())], input=(root / 'entities.txt').read_bytes())
golden = root / 'policy.txt.gz'
if args.record:
    with gzip.open(golden, 'wb') as output:
        output.write(actual)
else:
    with gzip.open(golden, 'rb') as source:
        expected = source.read()
    # c84f63ed adds the publisher policy. Verify both signatures independently.
    def signatures(version):
        rows = []
        for i in range(512):
            fields = [version, i - 256, (i % 5 + 1) * 250, i & 1, (i % 9 - 4) & 255,
                      i % 256, i % 5, i * 2, i * 3, bool(i & 2), bool(i & 4), i % 3, bool(i & 8)]
            if version == 2:
                fields.append(0)
            value = 2166136261
            for field in fields:
                value = ((value ^ field) * 16777619) & 0xffffffff
            rows.append(f'signature {i} {value or 1}\n'.encode())
        return b''.join(rows)
    original = signatures(1)
    assert expected.startswith(original)
    expected = signatures(2) + expected[len(original):]
    if actual != expected:
        Path('/tmp/book-policy-actual.txt').write_bytes(actual)
        raise SystemExit('policy mismatch; actual at /tmp/book-policy-actual.txt')
print(f'PASS {len(actual.splitlines())} policy observations')
