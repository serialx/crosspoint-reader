"""Small synthetic linked images exercise the production edge and budget checks."""

import tempfile
import unittest
from pathlib import Path

import linked
from overlay_rebind import inline_binding
from budgets import check, KEYBOARD, OVERRUN


class Routes(unittest.TestCase):
    def measure(self, frame=32, target="10000020 <leaf>", instruction="j", body="OUTLINED_FUNCTION_9", tail=None):
        with tempfile.TemporaryDirectory() as path:
            root = Path(path)
            (root / "symbols.txt").write_text("10000020 00000010 T folded\n")
            first = tail or f"10000000: jal t0,10000010 <{body}>"
            (root / "all-disassembly.txt").write_text(
                f"10000000 <caller>:\n{first}\n\n"
                f"10000010 <{body}>:\n10000010: {instruction} {target}\n")
            linked.save_json(root / "routes.json", dict(routes={"test": dict(segments=["caller", "folded"])}))
            names = ["caller", body, "leaf"]
            frames = [dict(name=name, address=f"{0x10000000+16*i:x}", fixed_frame=size)
                      for i, (name, size) in enumerate(zip(names, [64, frame, 16]))]
            calls = [dict(name="caller", calls=[dict(name=names[1], target="0x10000010")])]
            if tail:
                calls.clear()
            if instruction == "jalr":
                calls.append(dict(name=names[1], calls=[dict(name="indirect", target=None)]))
            class Config:
                def raw(self, key, default=None):
                    return str(root / "routes.json") if key == "linked.routes_source" else default
            rows, _ = linked.routes(Config(), root, dict(frames=frames, elf_sha256="test"), None, calls)
            return rows["test"]["total"]

    def test_nested_outline_wins_over_shorter_direct_edge(self):
        a, b = "OUTLINED_FUNCTION_1", "OUTLINED_FUNCTION_2"
        graph = {"root": {"leaf", a}, a: {"leaf", b}, b: {"leaf"}}
        frames = {a: {"fixed_frame": 16}, b: {"fixed_frame": 48}}
        self.assertEqual(linked.outlined_path("root", "leaf", graph, frames), [a, b])

    def test_long_outline_tail_overflow(self):
        for opcode in ("jr", "jalr"):
            tail = ("10000000: 00000317 auipc t1,0x0\n"
                    f"10000004: 01030067 {opcode} 16(t1) # 10000010 <OUTLINED_FUNCTION_9>")
            self.assertEqual(self.measure(tail=tail), 112)
            with self.assertRaises(ValueError):
                check("test", 112, self.measure(8192, tail=tail), 8192)

    def test_omitted_helper_frame(self):
        # The input specifies caller -> leaf. The linked helper must still count.
        self.assertEqual(self.measure(body="helper"), 112)
        with self.assertRaises(ValueError):
            check("test", 80, self.measure(8192, body="helper"), 8192)

    def test_missing_setter_effect(self):
        bind = """0ffffffc: 200005b7 lui a1,0x20000
10000000: 01058593 addi a1,a1,16 # 20000010 <stream>
10000004: a011 j 10000008 <binder+0x8>
10000006: 4581 li a1,0
10000008: 30000637 lui a2,0x30000
1000000c: 00060613 addi a2,a2,0 # 30000000 <slots>
10000010: ca48 sw a0,20(a2)
10000012: ce0c sw a1,24(a2)"""
        self.assertEqual(inline_binding(bind, "stream")[:2], ("30000000", "24"))
        with self.assertRaises(AssertionError):
            inline_binding(bind.replace("sw a1", "sw a0"), "stream")

    def test_folded_tail(self):
        self.assertEqual(self.measure(), 112)

    def test_overflow(self):
        with self.assertRaises(ValueError):
            check("test", 112, self.measure(8192), 8192)

    def test_missing_edge(self):
        with self.assertRaises(linked.ConfigError):
            self.measure(target="10000030 <different>")

    def test_unknown_indirect(self):
        with self.assertRaises(linked.ConfigError):
            self.measure(target="a5", instruction="jalr")

    def test_inherited_sleep_cannot_grow(self):
        for name in OVERRUN:
            check(name, 8384, 8384, 8192)
            with self.assertRaises(ValueError):
                check(name, 8384, 8385, 8192)
        with self.assertRaises(ValueError):
            check("other loop", 8384, 8384, 8192)

    def test_reserve(self):
        check("test", 112, 5856, 6656)
        with self.assertRaises(ValueError):
            check("test", 112, 5857, 6656)
        for name, before in KEYBOARD.items():
            check(name, before, 6656, 6656)
            with self.assertRaises(ValueError):
                check(name, before, 6657, 6656)


if __name__ == "__main__":
    unittest.main()
