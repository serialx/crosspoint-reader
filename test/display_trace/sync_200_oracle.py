"""Apply reviewed upstream changes to the historical display trace fixtures."""

import hashlib
import json
import lzma
from pathlib import Path
import re

def xteink_clock(trace):
    # BoardConfig.h at ebbd3f59a raises only the standard Xteink SPI rate.
    return trace.replace(b"spi.txn.begin hz=10000000 ", b"spi.txn.begin hz=16000000 ")


class Sync200Oracle:
    def __init__(self):
        self.x4 = Path(__file__).resolve().parent / "x4-native"
        self.x4_cases = json.loads((self.x4 / "manifest.json").read_text())["cases"]
        self.directory = Path(__file__).resolve().parent / "sync-200-goldens"
        self.cases = json.loads((self.directory / "manifest.json").read_text())["cases"]

        self.a4 = self.directory.parent / "a4-native"
        self.a4_cases = json.loads((self.a4 / "manifest.json").read_text())["cases"]

    def expected(self, name, historical):
        if name in self.a4_cases:
            return lzma.decompress((self.a4 / self.a4_cases[name]).read_bytes())
        if name in self.x4_cases:
            trace = lzma.decompress((self.x4 / self.x4_cases[name]).read_bytes())
            # Probe variants with identical wire bytes share a trace after the controller label.
            controller = re.split(r"-(?:single|dual)", name.split("-", 1)[1])[0]
            return b"display-trace-v1 controller=" + controller.encode() + b"\n" + trace.split(b"\n", 1)[1]
        if name.startswith(("c3-uc8253-", "x3-single-", "x3-dual-")):
            path = self.directory.parent / "x3-goldens" / (name + ".trace.xz")
            return lzma.decompress(path.read_bytes())
        if name.startswith(("sticky-ssd2677-", "metalio-ssd1677-", "picco-yrd-", "picco-depg-",
                            "picco-opm-", "picco-ssd2677-", "sticky-fail-", "picco-fail-")):
            path = self.directory.parent / "ssd-goldens" / (name + ".trace.xz")
            return lzma.decompress(path.read_bytes())
        trace = self._apply(name, historical)
        if name.startswith(("c3-uc", "x4pro-", "x4c-")):
            return xteink_clock(trace)
        return trace

    def _apply(self, name, historical):
        if name not in self.cases:
            return historical
        blocks = [block for block in re.split(rb"(?m)(?=^step )", historical) if block]
        for edit in self.cases[name]:
            index = edit["index"]
            block = blocks[index]
            lines = block.splitlines(keepends=True)
            if (lines[0].rstrip().decode() != edit["step"] or
                    hashlib.sha256(block).hexdigest() != edit["baseline_sha256"]):
                raise ValueError(f"{name}: historical trace changed at block {index}")
            start = edit["prefix_lines"]
            stop = len(lines) - edit["suffix_lines"]
            fragment = lzma.decompress((self.directory / edit["fragment"]).read_bytes())
            blocks[index] = b"".join([*lines[:start], fragment, *lines[stop:]])
        return b"".join(blocks)
