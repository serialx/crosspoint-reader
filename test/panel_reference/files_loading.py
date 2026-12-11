"""Compare the on-glass directory, Loading updates and destination for each Files fixture."""

import argparse
import json
import struct
import subprocess
from pathlib import Path


def frames(path):
    files = json.loads((path / "emu/frames.json").read_text())
    pixels = [frame["pixels_sha256"] for frame in files[-5:]]
    events = (json.loads(line) for line in (path / "emu/run.jsonl").read_text().splitlines())
    shots = {event["name"]: event["pixels_sha256"] for event in events if event.get("step") == "shot"}
    if len(pixels) != 5 or pixels[0] != shots["shelf"] or pixels[-1] != shots["image"]:
        raise ValueError(f"Incomplete capture of Files, three Loading updates and image in {path}")
    return pixels


def open_wire(path):
    lines = (path / "wire.txt").read_text().splitlines()
    # The last four DRFs are the three Loading updates and the completed BMP.
    refreshes = [i for i, line in enumerate(lines) if line.startswith("12 1 ")]
    if len(refreshes) < 5:
        raise ValueError(f"Missing refreshes in {path}")
    return len(refreshes), lines[refreshes[-5] + 1:]


def capture(firmware, tools, folder, case):
    folder.mkdir(parents=True)
    width = height = 64
    row = bytes([0xaa] * (width // 8))
    pixels = row * height
    palette = bytes.fromhex("00000000 ffffff00")
    offset = 14 + 40 + len(palette)
    header = struct.pack("<2sIHHI", b"BM", offset + len(pixels), 0, 0, offset)
    info = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 1, 0, len(pixels), 0, 0, 2, 0)
    bmp = folder / "Image.bmp"
    bmp.write_bytes(header + info + palette + pixels)
    settings = json.loads((Path(__file__).parents[1] / "ui_screens/screens.json").read_text())["settings"]
    settings.update(orientation=0, screenInverted=0)
    steps = Path(__file__).with_name("regressions") / f"files-{case}-loading.txt"
    emu = folder / "emu"
    # Pace the guest so the host can save a screenshot between consecutive refreshes.
    args = [tools / "bin/eink-qemu", "run", firmware, "--machine", "x3", "--qemu", tools / "qemu/bin",
            "--sleep", "on", "--timeout", "120", "--rtc", "2026-01-01T09:00:00", "--script", steps,
            "--out", emu, "--settle", "0", "--panel-idle", "0", "--qemu-arg=-snapshot",
            "--qemu-arg=-plugin", f"--qemu-arg={tools}/plugins/wire.so,out={folder}/wire.txt"]
    for name, content in (("settings", settings), ("state", {"showBootScreen": True})):
        path = folder / (name + ".json")
        path.write_text(json.dumps(content))
        args.extend(["--put", f"{path}=/.crosspoint"])
    target = "/Shelf/Nested" if case == "nested" else "/Shelf"
    try:
        subprocess.run([*args, "--put", f"{bmp}={target}"], check=True)
    finally:
        (emu / "card.img").unlink(missing_ok=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stock", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--tools", type=Path, help="capture fresh traces with the emulator tools")
    parser.add_argument("--out", type=Path, help="directory for fresh paired captures")
    args = parser.parse_args()
    if bool(args.tools) != bool(args.out):
        parser.error("--tools and --out must be supplied together")
    for fixture in ("subfolder", "nested"):
        stock, candidate = args.stock / fixture, args.candidate / fixture
        if args.tools:
            stock, candidate = (args.out.resolve() / side / fixture for side in ("stock", "candidate"))
            capture(args.stock.resolve(), args.tools.resolve(), stock, fixture)
            capture(args.candidate.resolve(), args.tools.resolve(), candidate, fixture)
        a, b = frames(stock), frames(candidate)
        if a != b:
            raise ValueError(f"{fixture} frames differ: stock {a[-5:]}, candidate {b[-5:]}")
        if open_wire(stock) != open_wire(candidate):
            raise ValueError(f"{fixture} Loading or destination wire differs")
        print(f"{fixture}: {len(a)} frames and four updates match")


if __name__ == "__main__":
    main()
