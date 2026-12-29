"""Synthetic save tree and mock job only; no game or production slot."""
from concurrent.futures import ThreadPoolExecutor
import subprocess
import unittest
from unittest.mock import patch

import control_capture as images
import test_capture


class ControlGateTests(unittest.TestCase):
    def setUp(self):
        test_capture.CaptureTests.setUp(self)
        pins = patch.object(images, "INPUTS", images.gate.INPUTS.copy())
        pins.start()
        self.addCleanup(pins.stop)

    def test_wrong_approval_and_changed_inputs(self):
        for i, name in enumerate(images.REVIEW):
            wrong = self.approved.copy()
            wrong[i] = "0" * 64
            with self.assertRaisesRegex(RuntimeError, "reviewed"):
                images.capture_images(wrong)
            source, _ = images.INPUTS[name]
            original = source.read_bytes()
            source.write_bytes(b"changed")
            with self.assertRaisesRegex(RuntimeError, "SHA256"):
                images.capture_images(self.approved)
            source.write_bytes(original)
        self.child.assert_not_called()

    def test_timeout_and_slot(self):
        def timeout(argv, cwd, env):
            for setting in ("PS3_MUTE='1'", "PORT_VOLUME='0'", "RSX_START_BACKGROUND='1'",
                            "PS3RECOMP_VULKAN_HEADLESS='1'", 'RFOM_SAVE_DIR="$pwd\\saves"'):
                self.assertIn(setting, argv[-1])
            self.assertFalse(any(k.startswith(("PS3", "RSX_", "RFOM_", "CHILD_")) for k in env))
            (cwd / "saves" / "slot00").write_bytes(b"changed")
            raise subprocess.TimeoutExpired(argv, 130)

        def acquire():
            with images.gate.exclusive_slot():
                return True

        self.child.side_effect = timeout
        with ThreadPoolExecutor(max_workers=1) as worker:
            with images.gate.exclusive_slot():
                with self.assertRaisesRegex(RuntimeError, "slot unavailable"):
                    worker.submit(images.capture_images, self.approved).result()
            self.child.assert_not_called()
            with self.assertRaises(subprocess.TimeoutExpired):
                images.capture_images(self.approved)
            self.assertTrue(worker.submit(acquire).result())
        stage, = self.root.glob("ce-control-*")
        images.gate.verify_saves(stage / "saves")
        images.gate.verify_saves(self.original)
        self.assertEqual((stage / "saves-after-run" / "slot00").read_bytes(), b"changed")
        with self.assertRaisesRegex(RuntimeError, "Stale"):
            (stage / "logs" / "control.req").touch()
            images.preflight(stage)

    def test_missing_images_still_recovers_stage(self):
        self.child.side_effect = None
        with self.assertRaisesRegex(RuntimeError, "unfinished"):
            images.capture_images(self.approved)
        stage, = self.root.glob("ce-control-*")
        images.gate.verify_saves(stage / "saves")
        images.gate.verify_saves(self.original)
