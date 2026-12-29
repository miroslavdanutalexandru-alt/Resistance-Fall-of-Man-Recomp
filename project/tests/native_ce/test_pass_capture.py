"""Negative tests use fake inputs and an isolated fake save tree only."""
import subprocess
import unittest
from unittest.mock import patch

import pass_capture as adapter
import test_capture


class PassAdapterTests(unittest.TestCase):
    def setUp(self):
        test_capture.CaptureTests.setUp(self)
        pins = patch.object(adapter.evidence, "INPUTS", adapter.evidence.gate.INPUTS.copy())
        pins.start()
        self.addCleanup(pins.stop)

    def test_wrong_review_and_changed_source(self):
        for i in range(4):
            wrong = self.approved.copy()
            wrong[i] = "0" * 64
            with self.assertRaisesRegex(RuntimeError, "reviewed"):
                adapter.main(["--capture-pass", *wrong])
        with patch.dict(adapter.PINS, {"pass_gate.py": "0" * 64}):
            with self.assertRaisesRegex(RuntimeError, "dependency"):
                adapter.main([])
        self.child.assert_not_called()

    def test_stale_pair_and_changed_host(self):
        runner = adapter.adapter()
        self.assertIsNot(runner.INPUTS, adapter.evidence.images.INPUTS)
        self.assertIs(runner.verify_images, adapter.evidence.verify_stage)
        (self.root / "logs").mkdir()
        (self.root / "logs" / "r1-pass.rgba").touch()
        for name, (path, _) in runner.INPUTS.items():
            dest = self.root / name
            dest.parent.mkdir(exist_ok=True)
            dest.write_bytes(path.read_bytes())
        with self.assertRaisesRegex(RuntimeError, "Stale"):
            runner.preflight(self.root)
        runner.INPUTS[runner.HOST][0].write_bytes(b"changed")
        with self.assertRaisesRegex(RuntimeError, "SHA256"):
            runner.capture_images(self.approved)
        self.child.assert_not_called()

    def test_timeout_and_pair_failure_restore_only_staged_saves(self):
        def timeout(argv, cwd, env):
            (cwd / "saves" / "slot00").write_bytes(b"dirty")
            raise subprocess.TimeoutExpired(argv, 130)

        self.child.side_effect = timeout
        with self.assertRaises(subprocess.TimeoutExpired):
            adapter.main(["--capture-pass", *self.approved])
        self.child.side_effect = None
        with patch.object(adapter.evidence, "verify_stage", side_effect=RuntimeError("missing pair")):
            with self.assertRaisesRegex(RuntimeError, "missing pair"):
                adapter.main(["--capture-pass", *self.approved])
        stages = list(self.root.glob("ce-control-*"))
        self.assertEqual(len(stages), 2)
        for stage in stages:
            adapter.evidence.gate.verify_saves(stage / "saves")
        adapter.evidence.gate.verify_saves(self.original)
