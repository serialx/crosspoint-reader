"""Reject broken GCC inline, callback and library evidence."""

import unittest
from unittest.mock import patch

import linked
import lto
import settings_rows


class NativeProof(unittest.TestCase):
    def test_vector_target_and_helper(self):
        first = dict(caller="a", callee=dict(name="vector::_M_check_len(int)"))
        last = dict(caller=first["callee"]["name"], callee=dict(name="throw"))
        chain = ["a", "throw"]
        for edge in (dict(last, caller="other"), dict(last, callee=dict(name="other"))):
            with self.assertRaises(linked.ConfigError):
                linked.insert_vector_check(chain, [first, edge])
        linked.insert_vector_check(chain, [first, last])
        self.assertEqual(chain, ["a", last["caller"], "throw"])

    def test_unique_post_entry(self):
        read = {1: b"/move\0", 2: b"/move2\0"}.__getitem__
        entry = [1, 3, 32, 0]
        self.assertEqual(linked.post_action(entry, "/move", read, {32: "thunk"}), (entry, "thunk"))
        for bad in (entry[:-1], entry * 2, [1, 1, 32, 0], [2, 3, 32, 0], [1, 3, 64, 0]):
            with self.assertRaises(linked.ConfigError):
                linked.post_action(bad, "/move", read, {32: "thunk"})

    def test_callback_slot_requires_signature_and_table_extent(self):
        name = "CLIPPING_PHYSICAL::{lambda(void*)#3}::_FUN(CLIPPING_PHYSICAL)"
        symbols = "10000000 00000028 r CLIPPING_PHYSICAL"
        with patch.object(lto, "_elf_words", return_value=[16]) as read:
            self.assertEqual(lto.callback_slot(b"", symbols, {16: name}, name), name)
            read.assert_called_once_with(b"", 0x10000008, 1)
            with self.assertRaises(linked.ConfigError):
                lto.callback_slot(b"", symbols, {16: name.replace("void*", "int")}, name)
            with self.assertRaises(linked.ConfigError):
                lto.callback_slot(b"", symbols.replace("28", "08"), {16: name}, name)

    def test_inline_witness_is_ordered(self):
        self.assertTrue(lto.inline_trace(["outer", "inner"], ["inner", "outer", "host"]))
        for trace in (["inner"], ["outer", "inner"], ["unrelated", "outer"]):
            self.assertFalse(lto.inline_trace(["outer", "inner"], trace))

    def test_touch_probe_must_only_return_zero(self):
        body = "a <probe>:\na: 4501 li a0,0\nc: 8082 ret"
        self.assertTrue(lto.constant_false(body))
        for bad in (body.replace("a0,0", "a0,1"), body.replace("ret", "jr a5"), body + "\ne: 8082 ret"):
            self.assertFalse(lto.constant_false(bad))

    def test_allocation_helper_fails_closed(self):
        class Image:
            blocks = {"rows": "", "std::helper": ""}
            children = {"rows": ["std::helper"], "std::helper": [settings_rows.NEW]}
            outgoing = children.__getitem__

            def edge(self, a, b):
                assert b in self.children[a]

        image = Image()
        self.assertEqual(list(settings_rows.allocation_paths(image, "rows")),
                         [("rows", "std::helper", settings_rows.NEW)])
        for target in ("std::helper", "unknown"):
            image.children["std::helper"] = [target]
            with self.assertRaises(AssertionError):
                list(settings_rows.allocation_paths(image, "rows"))
        image.blocks["std::helper"] = "jalr a5"
        image.children["std::helper"] = [settings_rows.NEW]
        with self.assertRaises(AssertionError):
            list(settings_rows.allocation_paths(image, "rows"))
