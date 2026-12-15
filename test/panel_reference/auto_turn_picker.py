"""Compare a real serial capture of the UC8253 Auto Turn picker against buffered stock."""
import argparse
import json
import os
import re
import subprocess
import sys
import zipfile
from pathlib import Path

from reference import compare
from run import RTC, records, ui, validate_steps

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ui), str(ROOT / "scripts")]
from fixtures import epub
from screenshot_chunks import ScreenshotChunks


def make_font(folder):
    fonts = ROOT / "lib/EpdFont/builtinFonts/source/NotoSans"
    subprocess.run([sys.executable, ROOT / "lib/EpdFont/scripts/fontconvert_sdcard.py",
                    "--regular", fonts / "NotoSans-Regular.ttf", "--bold", fonts / "NotoSans-Bold.ttf",
                    "--intervals", "latin-ext,greek,cyrillic", "--sizes", "8,10,12,16",
                    "--name", "NotoPicker", "--output-dir", folder], check=True)


def make_book(folder, cover=None):
    template = folder / "template.epub"
    epub(template)
    book = folder / "Picker.epub"
    alphabet = "".join(chr(0x100 + i) for i in range(205))
    words = " ".join(alphabet[i:i + 5] for i in range(0, len(alphabet), 5))
    line = "In the public test chapter the clock moves and the pages turn.  " + words
    paragraph = "<p>" + line * 2 + "</p>"
    with zipfile.ZipFile(template) as source, zipfile.ZipFile(book, "w") as dest:
        for entry in source.infolist():
            text = source.read(entry)
            if entry.filename == "one.xhtml":
                text = ('<html xmlns="http://www.w3.org/1999/xhtml"><body>' + paragraph * 180
                        + "</body></html>").encode()
            if cover and entry.filename == "book.opf":
                text = text.replace(b"</metadata>", b'<meta name="cover" content="cover"/></metadata>').replace(
                    b"</manifest>", b'<item id="cover" href="cover.png" media-type="image/png" properties="cover-image"/></manifest>')
            dest.writestr(entry, text)
        if cover:
            dest.write(cover, "cover.png")
    return book


def received(raw, stock):
    if b"SCREENSHOT_ERROR:" in raw:
        raise ValueError("picker source or transfer failed")
    if stock:
        header, = re.finditer(rb"SCREENSHOT_START:52272\n", raw)
        end = header.end() + 52272
        if not raw[end:].startswith(b"SCREENSHOT_END\n"):
            raise ValueError("incomplete buffered capture")
        return raw[header.end():end]
    decoder = ScreenshotChunks()
    frames = [frame for line in raw.split(b"\n") if (frame := decoder.feed(line.rstrip(b"\r")))]
    if len(frames) != 1 or tuple(frames[0][:2]) != (792, 528) or len(frames[0][2]) != 52272:
        raise ValueError("expected one complete UC8253 frame")
    return bytes(frames[0][2])


def run_picker(firmware, folder, tools, font, book, steps, *, settings=None, assets=(), qemu_args=(), serial=False):
    folder.mkdir()
    cfg = json.loads((ui / "screens.json").read_text())["settings"]
    cfg.update(fontSize=16, readerMenuStyle=1, sdFontFamilyName="NotoPicker", shortPwrBtn=1, uiTheme=1,
               sleepScreen=6)
    cfg.update(settings or {})
    assets = [(font, "/.fonts"), (book, "/"), *assets]
    for name, value in (("settings", cfg), ("state", {"showBootScreen": True})):
        path = folder / (name + ".json")
        path.write_text(json.dumps(value))
        assets.append((path, "/.crosspoint"))
    trace = folder / "wire.txt"
    cmd = [tools / "bin/eink-qemu", "run", firmware, "--machine", "x3", "--sleep", "off", "--rtc", RTC,
           "--script", steps, "--out", folder / "emu",
           "--qemu-arg=-plugin", f"--qemu-arg={tools}/plugins/wire.so,out={trace}", *qemu_args]
    if serial:
        cmd.extend(["--qemu", Path(__file__).with_name("serial_capture")])
    for src, dst in assets:
        cmd.extend(["--put", f"{src}={dst}"])
    subprocess.run(cmd, env={**os.environ, "PICKER_QEMU": str(tools / "qemu/bin/qemu-system-riscv32"),
                             "PICKER_CAPTURE": str(folder)}, check=True)
    validate_steps(records(folder / "emu/run.jsonl"), steps, folder / "emu")
    return trace


def capture(firmware, folder, tools, font, book, stock):
    steps = Path(__file__).with_name("regressions") / "auto-turn-picker.txt"
    trace = run_picker(firmware, folder, tools, font, book, steps, serial=True)
    raw = (folder / "cdc.bin").read_bytes()
    if b"Loaded SD card font family: NotoPicker" not in raw or not re.search(
            rb"Advance table style 0: \+\d+ from SD, total=2[0-9]{2}/", raw):
        raise ValueError("large public SD-font working set was not loaded")
    frame = received(raw, stock)
    (folder / "frame.bin").write_bytes(frame)
    return trace, frame


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("stock", "candidate", "tools", "out"):
        parser.add_argument("--" + arg, type=Path, required=True)
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=False)
    font = out / "NotoPicker"
    make_font(font)
    book = make_book(out)
    stock, candidate = [capture(fw.resolve(), out / name, args.tools.resolve(), font, book, name == "stock")
                        for name, fw in (("stock", args.stock), ("candidate", args.candidate))]
    if stock[1] != candidate[1] or compare(stock[0], candidate[0]) != (413, 21):
        raise ValueError("Auto Turn picker differs from buffered stock")


if __name__ == "__main__":
    main()
