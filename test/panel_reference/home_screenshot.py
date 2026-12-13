"""Check Power+Down on Lyra with a selected book and a progress bar."""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "xtc_diff"))
from generate import book


def capture(firmware, tools, out, panel):
    out.mkdir(parents=True, exist_ok=False)
    (out / "Book.xtc").write_bytes(book(width=120, height=160))
    (out / "progress.bin").write_bytes((1).to_bytes(4, "little"))
    recent = {"title": "Book", "author": "Fixture", "path": "/Book.xtc", "coverBmpPath": ""}
    (out / "recent.json").write_text(json.dumps({"books": [recent]}))
    (out / "settings.json").write_text(json.dumps({"language": "EN", "uiTheme": 1}))
    (out / "state.json").write_text('{"showBootScreen":true}')
    # Both C3 machines expose the same ADC ladder and power GPIO.
    steps = ["ready", "wait-quiet:2", "shot:before", "hmp:qom-set /machine/x3-keys power true",
             "hmp:qom-set /machine/x3-keys down true", "wait:0.7",
             "hmp:qom-set /machine/x3-keys down false", "hmp:qom-set /machine/x3-keys power false",
             "wait:6", "wait-quiet:2", "shot:after"]
    (out / "steps").write_text("\n".join(steps) + "\n")
    cli = tools / "bin/eink-qemu"
    emu = out / "emu"
    cmd = [cli, "run", firmware, "--machine", "x4" if panel == "ssd1677" else "x3",
           "--qemu", tools / "qemu/bin", "--sleep", "off", "--script", out / "steps",
           "--out", emu, "--no-frames"]
    if panel == "uc8279d":
        cmd.extend(["--qemu-arg=-global", "--qemu-arg=uc8279.uc8253=off"])
    # The XTC cache key is the 32-bit libstdc++ hash of /Book.xtc.
    for name, dest in [("Book.xtc", "/"), ("progress.bin", "/.crosspoint/xtc_2656898903"),
                       ("recent.json", "/.crosspoint"), ("settings.json", "/.crosspoint"),
                       ("state.json", "/.crosspoint")]:
        cmd.extend(["--put", f"{out / name}={dest}"])
    try:
        subprocess.run(cmd, check=True)
        log = (emu / "log.txt").read_text()
        if "Failed to save screenshot" in log or "Screenshot feedback bands=" not in log:
            raise ValueError(f"{panel}: Home screenshot or feedback failed")
        saved, = re.findall(r"Screenshot saved to ([^\r\n]+?\.bmp)", log)
        bmp = out / "home.bmp"
        subprocess.run([cli, "sd", "get", emu / "card.img", saved, bmp], check=True)
        with Image.open(bmp) as image:
            for label in ("before", "after"):
                with Image.open(emu / "shots" / f"{label}.png") as shot:
                    expected = shot.convert("1", dither=Image.Dither.NONE)
                    if image.size != shot.size or image.convert("1").tobytes() != expected.tobytes():
                        raise ValueError(f"{panel}: BMP differs from {label}")
    finally:
        (emu / "card.img").unlink(missing_ok=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("firmware", "tools", "out"):
        parser.add_argument("--" + key, required=True, type=Path)
    args = parser.parse_args()
    for controller in ("uc8253", "uc8279d", "ssd1677"):
        capture(args.firmware.resolve(), args.tools.resolve(), args.out.resolve() / controller, controller)
