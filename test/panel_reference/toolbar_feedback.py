"""Compare a physical SD screenshot while the X3 EPUB toolbar refresh is pending."""
import argparse
import hashlib
import json
import re
import subprocess
from pathlib import Path

from reference import compare, wire
from run import RTC, prepare, records, ui, validate_steps

STEPS = Path(__file__).with_name("regressions") / "toolbar-screenshot.txt"
BMP_SHA256 = "4df24ac50973d3eb771a9e1499cda392e9075b48aadb56371e357f3641df4471"


def capture(firmware, folder, tools):
    folder.mkdir(parents=True, exist_ok=False)
    settings = json.loads((ui / "screens.json").read_text())["settings"]
    settings.update(orientation=0, screenInverted=0, readerMenuStyle=1)
    assets = list(prepare(folder, "reader"))
    for name, data in (("settings", settings), ("state", {"showBootScreen": True})):
        path = folder / (name + ".json")
        path.write_text(json.dumps(data))
        assets.append((path, "/.crosspoint"))

    cli = tools / "bin/eink-qemu"
    emu = folder / "emu"
    trace = folder / "wire.txt"
    cmd = [cli, "run", firmware, "--machine", "x3", "--qemu", tools / "qemu/bin",
           "--sleep", "off", "--timeout", "130", "--rtc", RTC, "--script", STEPS,
           "--out", emu, "--qemu-arg=-plugin",
           f"--qemu-arg={tools}/plugins/wire.so,out={trace}"]
    for host, device in assets:
        cmd.extend(["--put", f"{host}={device}"])
    subprocess.run(cmd, check=True)
    validate_steps(records(emu / "run.jsonl"), STEPS, emu)
    log = (emu / "log.txt").read_text()
    saved, = re.findall(r"Screenshot saved to ([^\r\n]+?\.bmp)", log)
    bmp = folder / "physical.bmp"
    subprocess.run([cli, "sd", "get", emu / "card.img", saved, bmp], check=True)
    data = bmp.read_bytes()
    if len(data) != 53_918 or hashlib.sha256(data).hexdigest() != BMP_SHA256:
        raise ValueError(f"{firmware}: unexpected toolbar screenshot")
    if "Failed to save screenshot" in log:
        raise ValueError(f"{firmware}: screenshot feedback failed after the file was saved")
    return trace


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("stock", "candidate", "tools", "out"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    traces = [capture(fw.resolve(), args.out.resolve() / name, args.tools.resolve())
              for name, fw in (("stock", args.stock), ("candidate", args.candidate))]
    counts = compare(*traces)
    if counts != (317, 16):
        raise ValueError(f"unexpected toolbar feedback counts {counts}")
    stock, _, _ = wire(traces[0])
    if stock[259] != "- 52272 2bbe578fda5679d0fabbd777b39e63c763df7730624b7b10431b584e1a4bf215":
        raise ValueError("stock did not send the bordered previous plane")


if __name__ == "__main__":
    main()
