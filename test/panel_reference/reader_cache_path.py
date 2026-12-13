"""Resume from a legacy EPUB folder and verify the complete Recents thumbnail path."""
import argparse
import json
import re
import struct
import subprocess
import tempfile
import zipfile
from pathlib import Path

from run import RTC, ui
from fixtures import epub


def check(firmware, tools, folder):
    book = folder / "Reader.epub"
    epub(book)
    # Five size digits with this ten-digit C3 path hash and a ten-digit FAT time
    # put the thumbnail pattern exactly at the old 64-byte buffer limit.
    with zipfile.ZipFile(book, "a") as archive:
        archive.writestr("padding.txt", bytes(10000), compress_type=zipfile.ZIP_STORED)
    settings = folder / "settings.json"
    settings.write_text(json.dumps(json.loads((ui / "screens.json").read_text())["settings"]))
    state = folder / "state.json"
    state.write_text(json.dumps({"openEpubPath": "/Reader.epub", "lastSleepFromReader": True}))
    progress = folder / "progress.bin"
    progress.write_bytes(struct.pack("<HHHI", 0, 0, 2, 627))
    steps = folder / "steps"
    steps.write_text("wait-log:Progress saved\npress:right\nwait-log:Progress saved\nwait-quiet:1\n")
    cli = tools / "bin/eink-qemu"
    emu = folder / "emu"
    subprocess.run([cli, "run", firmware, "--machine", "x3", "--qemu", tools / "qemu/bin",
                    "--sleep", "off", "--rtc", RTC, "--timeout", "60", "--script", steps,
                    "--out", emu, "--no-frames", "--qemu-arg=-global", "--qemu-arg=uc8279.uc8253=off",
                    "--put", f"{settings}=/.crosspoint", "--put", f"{book}=/", "--put", f"{state}=/.crosspoint",
                    "--put", f"{progress}=/.crosspoint/epub_4231706103"], check=True)
    recent = folder / "recent.json"
    subprocess.run([cli, "sd", "get", emu / "card.img", "/.crosspoint/recent.json", recent], check=True)
    cover = json.loads(recent.read_text())["books"][0]["coverBmpPath"]
    pattern = rf"/\.crosspoint/epub_4231706103_{book.stat().st_size}_\d{{10}}/thumb_\[HEIGHT\]\.bmp"
    if not re.fullmatch(pattern, cover):
        raise ValueError(f"unexpected thumbnail path {cover!r}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--tools", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        check(args.firmware.resolve(), args.tools.resolve(), Path(tmp))
