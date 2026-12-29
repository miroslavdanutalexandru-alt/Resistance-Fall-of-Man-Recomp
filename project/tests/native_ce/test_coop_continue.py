"""Negative controls only; no simulated gameplay success or process creation."""
import unittest

import coop_continue as coop


class CoopTests(unittest.TestCase):
    def test_virtual_pad_transitions(self):
        menu = "".join(f"[coop-pad] 0 {v}\n" for v in (0, 8, 0, 64, 0, 16384, 0, 64, 0, 16384))
        neutral = "[coop-pad] 1 0\n"
        coop.controller_reports(neutral + menu, menu=True)
        coop.controller_reports(neutral + menu + "[coop-pad] 0 0\n", menu=True)
        for bad in (menu, neutral + menu + "[coop-pad] 1 8\n",
                    neutral + menu.replace("[coop-pad] 0 0\n", ""),
                    neutral + menu + "[coop-pad] 2 0\n"):
            with self.assertRaises(RuntimeError):
                coop.controller_reports(bad, menu=True)
        with self.assertRaisesRegex(RuntimeError, "child P1"):
            coop.controller_reports(neutral + menu)

    def test_no_boot_override(self):
        argv, env = coop.invocation(coop.gate.ROOT)
        self.assertNotIn("game.elf", argv[-1])
        self.assertFalse({"PS3_ARGV", "PS3_EXITSPAWN_DATA", "PS3_BOOT_PATH"} & env.keys())
        self.assertNotIn("CHILD_", "".join(env))

    def test_flag_is_not_continue_proof(self):
        header = b"ELFtastic!" + bytes(6) + b"\x01\0\0\0\0\x02"
        for action in ("00295338 1 1", "003345D8 1 0", "00295238 20 1", "002952CC 0 0"):
            with self.assertRaisesRegex(RuntimeError, "callback"):
                coop.route(f"[coop-route] {action}\n[exitspawn] path=", "", header, "52")
        with self.assertRaisesRegex(RuntimeError, "mode"):
            coop.route("", "", header[:-1] + b"\x01", "52")
        with self.assertRaisesRegex(RuntimeError, "destination"):
            coop.route("", "", header, "20")

    def test_missing_or_wrong_checkpoint(self):
        header = b"ELFtastic!" + bytes(6) + b"\x01\0\0\0\0\x02"
        for tail in ("", "[coop-route] reset", "[coop-route] consume 52 0 1",
                     "[coop-route] consume 52 1 0"):
            with self.assertRaisesRegex(RuntimeError, "checkpoint"):
                coop.route("[coop-route] 002952CC 1 0\n[exitspawn] path=",
                           "[coop-route] 002696D8 1 0\n" + tail, header, "52")
