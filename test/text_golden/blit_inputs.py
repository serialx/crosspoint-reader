"""Write text-golden benchmark records. Pass an optional public Hangul cpfont."""
import gzip
import re
import struct
import sys
from pathlib import Path

here = Path(__file__).resolve().parent


def glyph(data, name, cp):
    (_, intervals, count, _, _, _, left, right, lc, rc, lig, start) = struct.unpack_from(
        "<B3xIIBhhHHBBBI4x", data, 32)
    glyphs = start + intervals * 12
    pixels = glyphs + count * 16 + (left + right) * 3 + lc * rc + lig * 8
    for lo, hi, index in struct.iter_unpack("<III", data[start:glyphs]):
        if lo <= cp <= hi:
            w, h, _, _, _, size, offset = struct.unpack_from(
                "<BBHhhH2xI", data, glyphs + (index + cp - lo) * 16)
            assert size == (w * h + 3) // 4 and size
            print(name, w, h, 2, data[pixels + offset:pixels + offset + size].hex())
            return
    raise ValueError(f"{name}: no U+{cp:04X}")


font = gzip.decompress((here / "fonts/NotoSans_14.cpfont.gz").read_bytes())
glyph(font, "ASCII", ord("W"))
arabic = gzip.decompress((here / "fonts/NotoSansArabic_14.cpfont.gz").read_bytes())
glyph(arabic, "fallback-Arabic", 0x0628)
glyph(arabic, "combining-fatha", 0x064E)
if len(sys.argv) > 1:
    glyph(Path(sys.argv[1]).read_bytes(), "Hangul", ord("한"))
for icon in ("cover", "folder"):
    header = (here.parents[1] / "src/components/icons" / (icon + ".h")).read_text()
    print(icon, 32, 32, 1, "".join(re.findall(r"0x([0-9A-Fa-f]{2})", header)))
for w in (1, 7, 8, 9, 16, 31):
    for depth in (1, 2):
        size = (w * 19 * depth + 7) // 8
        data = bytes((i * 157 + w * 3) % 256 for i in range(size))
        print(f"w{w}-{depth}bpp", w, 19, depth, data.hex())
