"""Offline control evidence tests using only synthetic logs and PPMs."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import tempfile
import unittest

import control_capture


STARTUP = (
    "[native-ce] isolated desktop verified, PS3_MUTE set",
    "[RSX vulkan] headless",
    "[rfx] level: level40",
)
HEADER = b"P6\n2 1\n255\n"


class ControlEvidenceTests(unittest.TestCase):
    def setUp(self):
        stage = tempfile.TemporaryDirectory(dir=Path(__file__).resolve().parent)
        self.addCleanup(stage.cleanup)
        self.stage = Path(stage.name)
        self.logs = self.stage / "logs"
        self.logs.mkdir()
        self.events = []
        for n, t in enumerate((1000, 1510, 2020), 1):
            self.events.extend((
                f"[control] request {n} player=00abcdef ticks=10 t={t}",
                f"[control] saved {n} player=00abcdef t={t + 10}",
            ))
            (self.logs / f"control-{n}.ppm").write_bytes(HEADER + bytes(5) + bytes([n]))

    def verify(self, startup=STARTUP):
        (self.logs / "run.log").write_bytes("\r\n".join((*startup, *self.events)).encode())
        control_capture.verify_images(self.stage)

    def test_valid_at_tick_and_interval_limits(self):
        output = StringIO()
        with redirect_stdout(output):
            self.verify()
        self.assertIn("00abcdef, (2, 1), 3 distinct images", output.getvalue())

    def test_saved_before_request(self):
        self.events[2], self.events[3] = self.events[3], self.events[2]
        with self.assertRaisesRegex(RuntimeError, "Invalid control sequence for image 2"):
            self.verify()

    def test_missing_or_late_startup_evidence(self):
        for marker in STARTUP:
            early = [line for line in STARTUP if line != marker]
            for late in (False, True):
                with self.subTest(marker=marker, late=late):
                    if late:
                        self.events.insert(1, marker)
                    with self.assertRaisesRegex(RuntimeError, "pre-control startup evidence"):
                        self.verify(early)
                    if late:
                        self.events.pop(1)

    def test_weak_ticks(self):
        self.events[2] = self.events[2].replace("ticks=10", "ticks=9")
        with self.assertRaisesRegex(RuntimeError, "Invalid control sequence for image 2"):
            self.verify()

    def test_owner_changes_between_images(self):
        for i in (2, 3):
            self.events[i] = self.events[i].replace("00abcdef", "00abcdee")
        with self.assertRaisesRegex(RuntimeError, "Invalid control sequence for image 2"):
            self.verify()

    def test_owner_changes_during_request(self):
        self.events[3] = self.events[3].replace("00abcdef", "00abcdee")
        with self.assertRaisesRegex(RuntimeError, "Invalid control sequence for image 2"):
            self.verify()

    def test_only_499_ms_since_previous_save(self):
        self.events[2] = self.events[2].replace("t=1510", "t=1509")
        with self.assertRaisesRegex(RuntimeError, "Invalid control sequence for image 2"):
            self.verify()

    def test_missing_final_save_event(self):
        self.events.pop()
        with self.assertRaisesRegex(RuntimeError, "Incomplete control log"):
            self.verify()

    def test_unfinished_request(self):
        (self.logs / "control-3.ppm.tmp").touch()
        with self.assertRaisesRegex(RuntimeError, "unfinished image request"):
            self.verify()

    def test_truncated_image(self):
        (self.logs / "control-3.ppm").write_bytes(HEADER + bytes(range(5)))
        with self.assertRaisesRegex(RuntimeError, "Invalid PPM dimensions or length"):
            self.verify()

    def test_flat_color_image(self):
        (self.logs / "control-3.ppm").write_bytes(HEADER + b"\x10\x20\x30" * 2)
        with self.assertRaisesRegex(RuntimeError, "Flat image"):
            self.verify()


if __name__ == "__main__":
    unittest.main()
