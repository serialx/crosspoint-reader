"""Regenerate Rust speed attributes from the measured profiles in rust_speed.tsv."""

import argparse
import csv
from collections import Counter, defaultdict
from pathlib import Path
import re
import sys

PROFILE = Path(__file__).with_suffix(".tsv")
CRATES = PROFILE.parents[1] / "rust/crates"
MARK = "#[optimize(speed)]"


def selections():
    selected = defaultdict(Counter)
    with PROFILE.open(encoding="utf-8") as source:
        for row in csv.DictReader(source, delimiter="\t"):
            peak = max(float(row["control_pct"]), float(row["size_pct"]))
            if (
                peak >= 0.3
                or float(row["targeted_pct"]) >= 0.05
                or float(row["delta_pct"]) >= 0.05
                or row["decoder"] == "yes"
            ):
                selected[CRATES / row["path"]][row["declaration"]] += 1
    return selected


def generate(path, source, expected):
    lines = []
    found = Counter()
    for line in source.splitlines(keepends=True):
        if line.strip() == MARK:
            continue
        if re.search(r"#\s*\[\s*optimize\s*\(\s*speed\s*\)", line):
            sys.exit(f"{path}: put each {MARK} on its own line")
        declaration = line.strip()
        if declaration in expected:
            found[declaration] += 1
            indent = line[:len(line) - len(line.lstrip())]
            lines.append(f"{indent}{MARK}\n")
        lines.append(line)
    if found != expected:
        sys.exit(f"{path}: update {PROFILE.name} for changed declarations: {expected - found or found - expected}")
    return "".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="fail on drift without writing files")
    args = parser.parse_args()
    selected = selections()
    changes = {}
    for path in sorted(set(CRATES.glob("xp-*/src/**/*.rs")) | set(selected)):
        source = path.read_text(encoding="utf-8")
        result = generate(path, source, selected.get(path, Counter()))
        if result != source:
            changes[path] = result
    for path, result in changes.items():
        print(path.relative_to(CRATES))
        if not args.check:
            path.write_text(result, encoding="utf-8")
    if args.check and changes:
        sys.exit("Rust speed attributes differ. Run python3 scripts/rust_speed.py")


if __name__ == "__main__":
    main()
