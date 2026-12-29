"""Fake reviewed inputs, private fake saves and a mocked desktop boundary only."""
from pathlib import Path
import subprocess
import unittest
from unittest.mock import patch

import adjacent_capture as paired
import test_capture


class PairedAdapter(unittest.TestCase):
    def setUp(self):
        test_capture.CaptureTests.setUp(self)
        self.review = {name: paired.gate.INPUTS[name] for name in (paired.images.HOST, "game.map")}

    def runner(self):
        with patch.object(paired, "REVIEWED_BUILD", self.review):
            return paired.adapter()

    def test_unreviewed_or_changed_inputs_never_start(self):
        with self.assertRaisesRegex(RuntimeError, "No reviewed"):
            paired.adapter()
        with patch.dict(paired.HELPERS, {"adjacent_pass.py": "0" * 64}):
            with self.assertRaisesRegex(RuntimeError, "dependency"):
                self.runner()
        runner = self.runner()
        for i in range(4):
            wrong = self.approved.copy()
            wrong[i] = "0" * 64
            with self.assertRaisesRegex(RuntimeError, "reviewed"):
                runner.capture_images(wrong)
        self.review[paired.images.HOST][0].write_bytes(b"changed")
        with self.assertRaisesRegex(RuntimeError, "Unverified"):
            runner.capture_images(self.approved)
        self.child.assert_not_called()

    def test_stale_or_redirected_output(self):
        logs = self.root / "logs"
        logs.mkdir()
        (logs / "first").mkdir()
        with self.assertRaisesRegex(RuntimeError, "Stale"):
            paired.layout(self.root, completed=False)
        (logs / "first").rmdir()
        (logs / "owners.bin").touch()
        with self.assertRaisesRegex(RuntimeError, "root pass"):
            paired.layout(self.root, completed=False)
        (logs / "owners.bin").unlink()
        with patch.object(Path, "resolve", return_value=self.original):
            with self.assertRaisesRegex(RuntimeError, "redirected"):
                paired.layout(self.root, completed=False)
        self.child.assert_not_called()

    def test_window_and_exact_files(self):
        logs = self.root / "logs"
        logs.mkdir()
        paired.layout(self.root, completed=False)
        for name in paired.BUNDLES:
            for file in paired.FILES:
                (logs / name / file).touch()
        (logs / "control-1.ppm").write_bytes(b"P6\n1280 720\n255\n")
        log = logs / "run.log"
        log.touch()
        (logs / "second" / "extra").touch()
        with self.assertRaisesRegex(RuntimeError, "Invalid paired bundle"):
            paired.verify_stage(self.root)
        (logs / "second" / "extra").unlink()
        events = [b"[control] request 1 ", b"[r1-life]", b"[r1-pass]",
                  b"[r1-life]", b"[r1-pass]", b"[control] saved 3 "]
        with patch.object(paired.images, "verify_images") as images, \
                patch.object(paired.gate, "verify_capture") as cache, \
                patch.object(paired.adjacent_pass, "verify_adjacent") as verify:
            for order in ("01235", "021345", "120345", "012354", "0123445"):
                log.write_bytes(b"\n".join(events[int(i)] for i in order))
                with self.assertRaisesRegex(RuntimeError, "control window"):
                    paired.verify_stage(self.root)
            verify.assert_not_called()
            log.write_bytes(b"\n".join(events))
            paired.verify_stage(self.root)
            images.assert_called_with(self.root)
            cache.assert_called_with(self.root)
            verify.assert_called_once_with(logs, lifecycle=True)

    def test_failure_restores_staged_saves(self):
        runner = self.runner()

        def dirty(argv, cwd, env):
            for name in paired.BUNDLES:
                self.assertEqual(list((cwd / "logs" / name).iterdir()), [])
            (cwd / "saves" / "slot00").write_bytes(b"dirty")
            if self.child.call_count == 1:
                raise subprocess.TimeoutExpired(argv, 130)
            if self.child.call_count == 3:
                (cwd / "game.map").write_bytes(b"changed")

        self.child.side_effect = dirty
        with self.assertRaises(subprocess.TimeoutExpired):
            runner.capture_images(self.approved)
        for error in ("Invalid paired bundle", "Unverified paired input"):
            with self.assertRaisesRegex(RuntimeError, error):
                runner.capture_images(self.approved)
        for stage in self.root.glob("ce-control-*"):
            paired.gate.verify_saves(stage / "saves")
            self.assertEqual((stage / "saves-after-run" / "slot00").read_bytes(), b"dirty")
        paired.gate.verify_saves(self.original)
