"""R1 game.elf evidence notes (Ghidra, cross-checked against PPC).

000D576C initializes all four mappings: 000D57D8 selects base+0x418,
000D5820 stores the index, and 000D582C bounds the loop at four. 000D4C80
indexes the raw port before the status checks at 000D4CB8..000D4CCC.
Distinct ports are an evidence policy, not a constraint imposed on the guest.
002B1BE4/002B11D0 initialize controller slots; 0026828C reads the player's
+0x3E90 controller and its +0x1AB8 slot. No physical ownership follows from
spawn order alone.

The CP1 clearance model covers a local exit only. The first CP2 event requires
0023E7F4 (002267F4, descriptor 0/51) returning nonzero, 0023E800 taking
0023E858 and 0023E85C selecting cmd+4. 0023E828 selects cmd+8 on failure.
Then 00237C44 must choose active < 2 and 00237A90 must pass 00291630
before the call at 00237AB8. Neither controller binding nor proximity proves it.
"""
import unittest

import remap_evidence as remap
from test_cp2_evidence import OFFSETS, warp_rows


def capture(mapping=(0, 1)):
    rows = [s.replace("9001 1", "15852 1") for s in warp_rows(1)]
    rows.append(remap.cp.MEASURE + "20 s")

    def event(name, *fields):
        rows.append(" ".join(map(str, ("[remap]", name, "AA", 7, *fields))))

    event("begin", 310)
    samples = [(128, 16, 0, 0xbf600000), (192, 128, 0x3f000000, 0)]
    for port, (x, y, _, _) in enumerate(samples):
        ea = remap.BASE + 0x420 + port*264
        event("poll", port, ea, 0, 8, x, y)
        event("copy", port, ea+16, ea+144, x, x)
        event("copy", port, ea+18, ea+146, y, y)
    for slot, port in enumerate(mapping):
        event("map", slot, remap.MAP+slot, port)
        x, y, fx, fy = samples[port]
        event("write", slot, port, remap.BASE+0x4b0+port*264, x, y,
              remap.LOGICAL+100*slot, fx, fy)
    for slot in (2, 3):
        event("map", slot, remap.MAP+slot, slot)
    event("end", 310)
    for slot in (1, 0):
        port = mapping[slot]
        event("owner", 310, 8192+32768*slot, 9000+6852*slot, slot, port,
              remap.LOGICAL+100*slot, *samples[port][2:])
    return "\n".join(rows + [remap.cp.FINISH])


class RemapTest(unittest.TestCase):
    def test_swapped_not_assumed_identity(self):
        for mapping in ((0, 1), (1, 0)):
            binding = remap.check(capture(mapping), 7, OFFSETS)
            self.assertEqual(binding[mapping[0]], (0, 8192, 9000, 123))
            self.assertEqual(binding[mapping[1]], (1, 40960, 15852, 112))

    def test_reject_disconnected_chain(self):
        text = capture()
        for old, new in (
            (" 0 8 128 16", " 0 0 128 16"),
            (" 128 128\n", " 128 129\n"),
            ("copy AA 7", "copy AA 6"),
            ("map AA 7 0", "map AA 6 0"),
            (f"0 {remap.MAP} 0", f"0 {remap.MAP} 1"),
            ("write AA 7 1 1", "write AA 7 1 0"),
            (str(remap.BASE+0x4b0), str(remap.BASE+0x4b2)),
            (f"{remap.LOGICAL} 0 ", f"{remap.LOGICAL+4} 0 "),
            (str(0xbf600000), "0"),
            ("owner AA 7", "owner AB 7"),
            ("owner AA 7 310 8192 9000 0 0", "owner AA 7 310 8192 9000 0 1"),
            ("owner AA 7 310", "owner AA 7 311"),
            ("end AA 7 310", "end AA 7 311"),
            (f"2 {remap.MAP+2} 2", f"2 {remap.MAP+2} 0"),
            (f"3 {remap.MAP+3} 3", f"3 {remap.MAP+3} 2"),
            (f"3 {remap.MAP+3} 3", f"3 {remap.MAP+3} 255"),
            ("40960 15852", "40960 9000"),
            ("[remap] end AA 7", "[remap] begin AA 8"),
        ):
            with self.subTest(change=old):
                self.assertIn(old, text)
                with self.assertRaises(RuntimeError):
                    remap.check(text.replace(old, new, 1), 7, OFFSETS)
        with self.assertRaises(RuntimeError):
            remap.check(capture((1, 1)), 7, OFFSETS)
        with self.assertRaises(RuntimeError):
            remap.check(text, 8, OFFSETS)
