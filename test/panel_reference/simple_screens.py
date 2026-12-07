"""Check one full-screen workload against its stock wire capture and admission requirements."""
import argparse
import re
from collections import Counter
from pathlib import Path

from reference import compare


def admissions(log):
    return Counter(re.findall(r"^\[\d+\] \[INF\] \[FBF\] (.+?) bands=[1-9]\d*\s*$", log, re.MULTILINE))


def required_count(value):
    screen, separator, count = value.partition("=")
    if not screen or separator and (not count.isdecimal() or int(count) < 1):
        raise argparse.ArgumentTypeError("expected SCREEN or SCREEN=MINIMUM")
    return screen, int(count) if separator else 1


def check(stock, candidate, required, refused):
    counts = admissions((candidate / "emu/log.txt").read_text())
    if refused and "FBF11 denied install" not in (candidate / "fault.log").read_text():
        raise ValueError("Missing pre-upload source-install refusal")
    for screen, minimum in required:
        if counts[screen] < minimum:
            raise ValueError(f"{screen} admitted {counts[screen]} frames, expected at least {minimum}")
    for screen in refused:
        if counts[screen]:
            raise ValueError(f"{screen} admitted {counts[screen]} frames during forced refusal")
    shots = {shot.name: shot for shot in (stock / "emu/shots").glob("*.png")}
    actual = {shot.name: shot for shot in (candidate / "emu/shots").glob("*.png")}
    if not shots or shots.keys() != actual.keys():
        raise ValueError("Stock and candidate must contain the same named shots")
    for name, reference in shots.items():
        if reference.read_bytes() != actual[name].read_bytes():
            raise ValueError(f"Stock and candidate PNG differ for {name}")
    compare(stock / "wire.txt", candidate / "wire.txt")
    return counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stock", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--require", action="append", default=[], type=required_count,
                        metavar="SCREEN[=MINIMUM]", help="minimum number of complete band admissions")
    parser.add_argument("--refused", action="append", default=[], metavar="SCREEN")
    args = parser.parse_args()
    if not (args.require or args.refused):
        parser.error("name a required or refused screen")
    print(dict(check(args.stock, args.candidate, args.require, args.refused)))


if __name__ == "__main__":
    main()
