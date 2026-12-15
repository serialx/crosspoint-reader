"""Read atomic serial screenshot records alongside ordinary diagnostic lines."""

import re


class ScreenshotChunks:
    def __init__(self):
        self.data = None

    def feed(self, line):
        """Return a (width, height, pixels) tuple only for a complete frame."""
        if line.startswith(b"SCREENSHOT_BEGIN:"):
            self.data = None
            match = re.fullmatch(rb"SCREENSHOT_BEGIN:(\d{1,8}):(\d{1,5}):(\d{1,5})", line)
            if not match:
                raise ValueError("Invalid screenshot header")
            self.size, self.width, self.height = map(int, match.groups())
            if not 0 < self.size == ((self.width + 7) // 8) * self.height <= 4 * 1024 * 1024:
                raise ValueError("Invalid screenshot geometry")
            self.data = bytearray()
        elif line.startswith(b"SCREENSHOT_ERROR:"):
            self.data = None
            raise ValueError(line.partition(b":")[2].decode(errors="replace"))
        elif self.data is not None and line.startswith(b"S:"):
            match = re.fullmatch(rb"S:([0-9a-f]{8}):((?:[0-9a-f]{2}){1,112})", line)
            if not match or int(match[1], 16) != len(self.data):
                self.data = None
                raise ValueError("Incomplete screenshot chunk sequence")
            self.data.extend(bytes.fromhex(match[2].decode("ascii")))
            if len(self.data) > self.size:
                self.data = None
                raise ValueError("Screenshot exceeds declared size")
        elif self.data is not None and line == b"SCREENSHOT_END":
            data, self.data = self.data, None
            if len(data) != self.size:
                raise ValueError("Incomplete screenshot")
            return self.width, self.height, data
        return None
