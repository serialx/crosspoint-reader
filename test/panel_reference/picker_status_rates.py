"""Replay the outgoing EPUB status while changing and disabling Auto Turn in the 16 pt SD-font picker."""
import argparse
import re
from pathlib import Path

from auto_turn_picker import make_book, make_font, run_picker
from reference import compare
from run import records


def steps_for(folder, choice):
    steps = (Path(__file__).with_name("regressions") / "auto-turn-picker.txt").read_text()
    steps = steps.partition("shot:picker\n")[0] + "shot:picker\nwait:2\n"
    steps += "press:down\nwait:2\n" * choice + "press:confirm\nwait:2\n"
    steps += "press:back\nwait:2\npress:back\n"
    if choice:
        steps += "wait-log:Progress saved: spine=0 offset=487 page=1\nwait-quiet:1\n"
        # Confirm on the reading page cancels the timer. Give it a whole former period.
        steps += "press:confirm\nwait:" + str((60, 20, 10, 5)[choice - 1] + 3) + "\n"
        steps += "press:down\nwait-log:Progress saved: spine=0 offset=941 page=2\n"
    else:
        steps += "wait:8\npress:down\nwait-log:Progress saved: spine=0 offset=487 page=1\n"
    steps += "wait-quiet:1\nshot:final\n"
    path = folder / "steps.txt"
    path.write_text(steps)
    return path


def check_pair(folder):
    for name in ("candidate", "stock"):
        log = (folder / name / "emu/log.txt").read_text()
        pages = [int(p) for p in re.findall(r"Progress saved: spine=0 offset=\d+ page=(\d+)", log)]
        expected = [0, 1] if folder.name == "off" else [0, 1, 2]
        # The final Down must cause the last turn after the entire disabled interval.
        events = records(folder / name / "emu/run.jsonl")
        down = [r for r in events if r.get("text") == "press:down"][-1]
        turned = [r for r in events if r.get("step") == "wait-log" and
                  r["text"].endswith(f"page={expected[-1]}")][-1]
        if list(dict.fromkeys(pages)) != expected or turned["line_t"] < down["t"] - down["ms"] / 1000:
            raise ValueError(f"{name}: unexpected reader positions {pages}")
    return compare(folder / "stock/wire.txt", folder / "candidate/wire.txt")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("stock", "candidate", "tools", "out"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    root = args.out.resolve()
    root.mkdir(parents=True)
    font = root / "NotoPicker"
    make_font(font)
    book = make_book(root)
    for choice, rate in enumerate(("off", "1", "3", "6", "12")):
        folder = root / rate
        folder.mkdir()
        steps = steps_for(folder, choice)
        for name in ("stock", "candidate"):
            run_picker(getattr(args, name).resolve(), folder / name, args.tools.resolve(), font, book, steps)
        print(rate, check_pair(folder))


if __name__ == "__main__":
    main()
