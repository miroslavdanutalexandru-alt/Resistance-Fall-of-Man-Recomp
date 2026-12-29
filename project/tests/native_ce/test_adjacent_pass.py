import hashlib
from pathlib import Path
import struct
import tempfile
import unittest

from adjacent_pass import verify_adjacent


class AdjacentPass(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.logs = Path(tmp.name)

    def fixture(self, second=364, selection=1, generation=None):
        markers = []
        for name, frame, buffer, handle, owner, mode in (
                ("first", 363, 1, 3, 7, 1), ("second", second, 2, 7, 3, selection)):
            bundle = self.logs / name
            bundle.mkdir(exist_ok=True)
            image = bytes([handle]) * 64
            offset = (buffer - 1) * 0x3a0000
            trace = (
                f"frame={frame} buffer={buffer} target={buffer-1} loc=0 offset={offset:08x} "
                f"handle={handle} draws=1 lost=0 skipped=0\n"
                "guest 0 0 1\nprogram 1 0 0\nissued 1 1 0\ndraw 1 1 0\n"
                f"rt 1 0 {owner}\ncopy 5 {owner} 1\n"
                f"selection {mode} 0 {offset if mode == 1 else 0}\npresent {handle} 0 1\n"
                "pixels 0 4x4 vk=37 " + " ".join([image[:4].hex()] * 9) +
                "\nend events=8 samples=1 blits=0\n").encode()
            (bundle / "r1-pass.txt").write_bytes(trace)
            (bundle / "r1-pass.rgba").write_bytes(image)
            if generation is not None:
                owners = (struct.pack("<4I", 5, owner, owner, 1) +
                          struct.pack("<4I", 6, owner, owner, 1) +
                          struct.pack("<4I", 8, handle, handle, generation if name == "second" else 1))
                (bundle / "owners.bin").write_bytes(owners)
                markers.append(f"[r1-life] frame={frame} trace={hashlib.sha256(trace).hexdigest()} "
                               f"owners={hashlib.sha256(owners).hexdigest()}")
            markers.append(f"[r1-pass] next frame={frame} handle={handle} "
                           f"trace={hashlib.sha256(trace).hexdigest()} rgba={hashlib.sha256(image).hexdigest()}")
        (self.logs / "run.log").write_text("\n".join(markers), "ascii")

    def test_write_is_not_current_display(self):
        self.fixture()
        a, b = verify_adjacent(self.logs, (4, 4))
        self.assertEqual((a["frame"], b["frame"]), (363, 364))
        self.assertEqual(a["writes"], [(5, "rt", 7), (6, "copy", 7)])
        self.assertEqual(b["writes"], [(5, "rt", 3), (6, "copy", 3)])
        self.assertEqual(a["display"]["handle"], 3)
        self.assertEqual(b["display"], dict(buffer=2, target=1, loc=0, offset=0x3a0000, handle=7))

    def test_no_stale_or_gapped_frames(self):
        for frame in (362, 363, 365):
            self.fixture(frame)
            with self.assertRaisesRegex(RuntimeError, "Nonconsecutive"):
                verify_adjacent(self.logs, (4, 4))

    def test_owner_reuse_is_not_continuity(self):
        self.fixture(generation=3)
        a, b = verify_adjacent(self.logs, (4, 4), lifecycle=True)
        self.assertEqual(a["owners"][5], (7, 1))
        self.assertEqual(b["owners"][8], (7, 3))
        self.fixture(generation=1)
        a, b = verify_adjacent(self.logs, (4, 4), lifecycle=True)
        self.assertEqual(a["owners"][5], b["owners"][8])
        (self.logs / "first" / "owners.bin").write_bytes(bytes(48))
        with self.assertRaisesRegex(RuntimeError, "Owner digest"):
            verify_adjacent(self.logs, (4, 4), lifecycle=True)

    def test_reject_missing_or_freed_owner(self):
        self.fixture()
        with self.assertRaisesRegex(RuntimeError, "lifecycle markers"):
            verify_adjacent(self.logs, (4, 4), lifecycle=True)
        self.fixture(generation=2)
        with self.assertRaisesRegex(RuntimeError, "Invalid owner"):
            verify_adjacent(self.logs, (4, 4), lifecycle=True)

    def test_no_fallback_or_swapped_images(self):
        self.fixture(selection=2)
        with self.assertRaisesRegex(RuntimeError, "Unmatched display"):
            verify_adjacent(self.logs, (4, 4))
        self.fixture()
        (self.logs / "second" / "r1-pass.rgba").write_bytes(
            (self.logs / "first" / "r1-pass.rgba").read_bytes())
        with self.assertRaisesRegex(RuntimeError, "digest"):
            verify_adjacent(self.logs, (4, 4))
