"""Compare fitted and cropped EPUB covers with each supported transparent sleep overlay."""
import argparse
import itertools
import struct
import zlib
from pathlib import Path

from auto_turn_picker import make_book, make_font, run_picker
from fixtures import bitmap
from reference import compare

SHAPES = {"short": (96, 128), "narrow": (57, 127)}


def write_png(path, width, height, alpha=False):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    rows = bytearray()
    for y in range(height):
        rows.append(0)
        for x in range(width):
            rows.append(((x // 24 + y // 32) % 4) * 85)
            if alpha:
                rows.append(128 if x < width // 2 else 255)
    header = struct.pack(">IIBBBBB", width, height, 8, 4 if alpha else 0, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) +
                     chunk(b"IEND", b""))


def fixtures(folder, shape, overlay):
    folder.mkdir(parents=True)
    cover = folder / "cover.png"
    write_png(cover, *SHAPES[shape])
    art = folder / ("sleep-overlay.png" if overlay == "png" else "sleep-overlay.bmp")
    if overlay == "png":
        write_png(art, 96, 128, alpha=True)
    else:
        bitmap(art, overlay == "alpha")
    return make_book(folder, cover), art


def run_cover(firmware, folder, tools, font, book, art, mode, qemu_args=()):
    steps = Path(__file__).with_name("regressions") / "picker-cover-transparent.txt"
    return run_picker(firmware, folder, tools, font, book, steps, settings={
        "sleepScreen": 8, "sleepScreenCoverMode": int(mode == "crop")
    }, assets=[(art, "/")], qemu_args=qemu_args)


def check_pair(stock, candidate, folder, shape, mode, overlay):
    expected = {"alpha": "Cover and alpha BMP admitted", "regular": "Cover and regular BMP admitted",
                "png": "Cover and PNG admitted"}
    if expected[overlay] not in (folder / "candidate/emu/log.txt").read_text():
        raise ValueError("overlay was not admitted")
    count = compare(stock, candidate)
    if shape == "short" and mode == "fit" and overlay == "alpha" and count != (458, 23):
        raise ValueError(f"unexpected transfer count {count}")
    shots = [folder / side / "emu/shots/sleep.png" for side in ("stock", "candidate")]
    if shots[0].read_bytes() != shots[1].read_bytes():
        raise ValueError("final sleep screen differs")
    return count


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("stock", "candidate", "tools", "out"):
        parser.add_argument("--" + key, type=Path, required=True)
    args = parser.parse_args()
    root = args.out.resolve()
    root.mkdir(parents=True)
    font = root / "NotoPicker"
    make_font(font)
    for shape, mode, overlay in itertools.product(SHAPES, ("fit", "crop"), ("alpha", "regular", "png")):
        folder = root / f"{shape}-{mode}-{overlay}"
        book, art = fixtures(folder, shape, overlay)
        wires = [run_cover(fw.resolve(), folder / name, args.tools.resolve(), font, book, art, mode)
                 for name, fw in (("stock", args.stock), ("candidate", args.candidate))]
        check_pair(*wires, folder, shape, mode, overlay)


if __name__ == "__main__":
    main()
