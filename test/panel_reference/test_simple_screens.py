import tempfile
import unittest
from pathlib import Path

from simple_screens import check


class AdmissionTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.stock = Path(temp.name) / "stock"
        self.band = Path(temp.name) / "band"
        for folder in (self.stock, self.band):
            (folder / "emu/shots").mkdir(parents=True)
            (folder / "emu/shots/keyboard.png").write_bytes(b"same pixels")
            (folder / "wire.txt").write_text("RESET 1\n12 1 " + "a" * 64 + "\nEND\n")
        self.log = self.band / "emu/log.txt"
        self.keyboard = "[1000] [INF] [FBF] Keyboard bands=14\n"

    def test_every_key_needs_an_admission_even_when_wire_matches(self):
        self.log.write_text(self.keyboard * 8)
        self.assertEqual(check(self.stock, self.band, [("Keyboard", 8)], [])["Keyboard"], 8)
        self.log.write_text(self.keyboard * 7 + "[1020] [INF] [FBF] Keyboard bands=0\n")
        with self.assertRaisesRegex(ValueError, "admitted 7 frames"):
            check(self.stock, self.band, [("Keyboard", 8)], [])

    def test_first_try_detects_fallback_with_identical_panel_data(self):
        for reason in ("expired visible header", "SD font pixels unavailable"):
            self.log.write_text(self.keyboard + "[1200] [INF] [FBF] List band refused: " + reason)
            with self.assertRaisesRegex(ValueError, reason):
                check(self.stock, self.band, [], [], [("Keyboard", 2)])
        self.log.write_text(self.keyboard)
        with self.assertRaisesRegex(ValueError, "admitted 1 of 2"):
            check(self.stock, self.band, [], [], [("Keyboard", 2)])
        self.log.write_text(self.keyboard * 2)
        check(self.stock, self.band, [], [], [("Keyboard", 2)])

    def test_refusal_needs_an_injected_failure_and_stock_pixels(self):
        self.log.write_text("")
        fault = self.band / "fault.log"
        fault.write_text("")
        with self.assertRaisesRegex(ValueError, "refusal"):
            check(self.stock, self.band, [], ["Keyboard"])
        fault.write_text("FBF11 denied install\n")
        check(self.stock, self.band, [], ["Keyboard"])
        (self.band / "emu/shots/keyboard.png").write_bytes(b"different")
        with self.assertRaisesRegex(ValueError, "PNG differ"):
            check(self.stock, self.band, [], ["Keyboard"])


if __name__ == "__main__":
    unittest.main()
