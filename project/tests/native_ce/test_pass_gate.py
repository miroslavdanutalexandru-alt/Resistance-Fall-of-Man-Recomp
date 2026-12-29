import hashlib
from pathlib import Path
import tempfile
import unittest

import pass_gate


class PassGateTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.logs = Path(folder.name)
        self.trace = self.logs / "r1-pass.txt"
        self.image = self.logs / "r1-pass.rgba"
        self.image.write_bytes(bytes(64))
        self.text = ("frame=42 buffer=2 target=3 loc=0 offset=003a0000 handle=6 draws=0 lost=0 skipped=0\n"
                     "clear 6 0 0\nselection 1 0 3801088\npresent 6 0 0\npixels 0 4x4 vk=37" + " 00000000" * 9 +
                     "\nend events=3 samples=1 blits=0\n")
        self.trace.write_bytes(self.text.encode())

    def marker(self):
        hashes = [hashlib.sha256(p.read_bytes()).hexdigest() for p in (self.trace, self.image)]
        return f"[r1-pass] next frame=42 handle=6 trace={hashes[0]} rgba={hashes[1]}\n".encode()

    def check(self, log):
        return pass_gate.verify_pair(self.logs, log, (4, 4))

    def test_clear_without_draws(self):
        self.assertIn("draws=0", self.check(self.marker()))

    def test_rejected_guest_draw_is_not_a_gpu_writer(self):
        text = self.text.replace("clear 6 0 0", "guest 0 3801088 1\nprogram 123 7602176 1\npipeline 42 7 0")
        text = text.replace("events=3", "events=5")
        self.trace.write_bytes(text.encode())
        self.assertIn("attempts=1 rejected=1 unknown=0", self.check(self.marker()))
        for old, new in (("pipeline 42 7 0", "pipeline 42 7 1"), ("program", "clear"),
                         ("pipeline", "cursor"), ("7602176 1", "7602176 2")):
            self.trace.write_bytes(text.replace(old, new).encode())
            with self.assertRaises(RuntimeError):
                self.check(self.marker())

    def test_new_host_requires_classified_guest_activity(self):
        text = self.text.replace("draws=0", "draws=1").replace("present 6 0 0", "present 6 0 1")
        for op in ("pending", "unclassified", "issued"):
            row = f"guest 0 3801088 1\nprogram 123 0 0\n{op} 42 7 0\ndraw 1 12 0"
            self.trace.write_bytes(text.replace("clear 6 0 0", row).replace("events=3", "events=6").encode())
            if op == "issued":
                pass_gate.verify_pair(self.logs, self.marker(), (4, 4), require_guest=True)
            else:
                with self.assertRaisesRegex(RuntimeError, "guest draw coverage"):
                    pass_gate.verify_pair(self.logs, self.marker(), (4, 4), require_guest=True)

    def test_immediate_record_belongs_to_next_attempt(self):
        row = f"immediate {0x1884} 3 3\nguest 0 3801088 1\nprogram 123 0 0\nissued 42 7 0\ndraw 1 12 0"
        text = self.text.replace("draws=0", "draws=1").replace("present 6 0 0", "present 6 0 1")
        text = text.replace("clear 6 0 0", row).replace("events=3", "events=7")
        self.trace.write_bytes(text.encode())
        self.assertIn("snapshots=3 issued_immediate=1", self.check(self.marker()))
        for old, new in (("3 3\n", "3 0\n"), ("guest", "clear"), ("issued", "no-packets"),
                         (str(0x1884), str(0x1880))):
            self.trace.write_bytes(text.replace(old, new).encode())
            with self.assertRaises(RuntimeError):
                self.check(self.marker())

    def test_missing_or_extra(self):
        log = self.marker()
        for path in (self.trace, self.image):
            data = path.read_bytes()
            path.unlink()
            with self.assertRaises(RuntimeError):
                self.check(log)
            path.write_bytes(data)
        (self.logs / "r1-pass.tmp").touch()
        with self.assertRaises(RuntimeError):
            self.check(log)

    def test_loss_and_malformed_provenance_even_with_matching_digest(self):
        for old, new in (("lost=0", "lost=1"), ("skipped=0", "skipped=1"),
                         ("frame=42", "frame=41"), ("003a0000", "00000000"),
                         ("present 6", "present 4"), ("events=3", "events=1"),
                         ("blits=0", "blits=1"), ("clear 6", "nv3089 6"),
                         ("vk=37", "vk=100"), ("pixels 0", "pixels 1"),
                         ("draws=0", "draws=1"), ("clear 6", "present 6")):
            with self.subTest(old=old), self.assertRaises(RuntimeError):
                self.trace.write_bytes(self.text.replace(old, new).encode())
                self.check(self.marker())

    def test_marker_and_pair_binding(self):
        log = self.marker()
        for invalid in (b"", log + log, log.replace(b"handle=6", b"handle=7")):
            with self.assertRaises(RuntimeError):
                self.check(invalid)
        self.image.write_bytes(b"\xff" + bytes(63))
        with self.assertRaisesRegex(RuntimeError, "digest"):
            self.check(log)
        self.image.write_bytes(b"\xff" * 64)
        with self.assertRaisesRegex(RuntimeError, "pixels disagree"):
            self.check(self.marker())
