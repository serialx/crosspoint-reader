"""Project old section fixtures without regenerating their C++ page bodies."""
import struct


def upgrade(data, original=None):
    if not data:
        return data
    source = original or data
    pages, lut = struct.unpack_from('<HI', source, 22)
    out = bytearray(data)
    out[0] = {73: 80, 209: 202}.get(data[0], data[0])
    # Use the unmutated LUT location even when testing a corrupt header.
    for pos in (*range(24, 44, 4), *range(lut, lut + pages * 4, 4)):
        if pos + 4 > len(out):
            break
        offset, = struct.unpack_from('<I', out, pos)
        if 44 <= offset <= len(source) + 9:
            struct.pack_into('<I', out, pos, offset + 1)
    if len(out) >= 22:
        out[22:22] = b'\0'  # Publisher fonts disabled.
    return bytes(out)
