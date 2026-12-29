"""No real slot, child process or user saves in these tests."""
import hashlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import uuid

import capture


class CaptureTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=capture.ROOT)
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.original = self.root / "original"
        self.original.mkdir()
        manifest = ""
        for i in range(75):
            name = f"slot{i:02}"
            (self.original / name).write_bytes(bytes([i]))
            manifest += f"{name}:{capture.digest(self.original / name)}\n"
        (self.root / r"PS3_GAME\USRDIR\packed\levels\level40").mkdir(parents=True)
        inputs = {}
        for i, name in enumerate(capture.INPUTS):
            source = self.root / str(i)
            source.write_bytes(bytes([i]))
            inputs[name] = source, capture.digest(source).upper()
        self.approved = [h for _, h in inputs.values()][:4]
        changes = patch.multiple(capture, ROOT=self.root, VFS=self.root, INPUTS=inputs,
                                 SLOT="Local\\R1Test" + uuid.uuid4().hex, ORIGINAL=self.original,
                                 SAVE_HASH=hashlib.sha256(manifest.encode()).hexdigest())
        changes.start()
        self.addCleanup(changes.stop)
        mock = patch.object(capture.desktop, "run_isolated", side_effect=AssertionError("Unexpected launch"))
        self.child = mock.start()
        self.addCleanup(mock.stop)

    def test_reject_unapproved_and_changed_inputs(self):
        for i in range(4):
            wrong = self.approved.copy()
            wrong[i] = "0" * 64
            with self.assertRaisesRegex(RuntimeError, "reviewed"):
                capture.capture(wrong)
            (self.root / str(i)).write_bytes(b"changed")
            with self.assertRaisesRegex(RuntimeError, "SHA256"):
                capture.capture(self.approved)
            (self.root / str(i)).write_bytes(bytes([i]))
        self.child.assert_not_called()

    def test_failure_recovers_only_stage_and_releases_slot(self):
        def fail(argv, **kwargs):
            self.assertIn("RSX_ASYNC_OPAQUE_WAIT='1'", argv[-1])
            self.assertIn("PS3_MUTE='1'", argv[-1])
            self.assertIn("PS3RECOMP_SPIRV_CACHE=", argv[-1])
            self.assertIn("PS3RECOMP_VULKAN_HEADLESS='1'", argv[-1])
            self.assertNotIn("D3D12", argv[-1])
            stage = kwargs["cwd"]
            (stage / r"saves\slot00").write_bytes(b"mutated")
            raise subprocess.CalledProcessError(2, argv)

        self.child.side_effect = fail
        def acquire():
            with capture.exclusive_slot():
                return True

        with ThreadPoolExecutor(max_workers=1) as other:
            with capture.exclusive_slot():
                with self.assertRaisesRegex(RuntimeError, "slot unavailable"):
                    other.submit(capture.capture, self.approved).result()
            self.child.assert_not_called()
            with self.assertRaises(subprocess.CalledProcessError):
                capture.capture(self.approved)
            self.assertTrue(other.submit(acquire).result())
        stage, = self.root.glob("ce-capture-*")
        capture.verify_saves(stage / "saves")
        capture.verify_saves(self.original)
        self.assertEqual((stage / r"saves-after-run\slot00").read_bytes(), b"mutated")

    def test_post_check_never_overwrites_changed_original(self):
        path = self.original / "slot00"

        def fail(*args, **kwargs):
            path.write_bytes(b"external change")
            raise subprocess.CalledProcessError(1, [])

        self.child.side_effect = fail
        with self.assertRaisesRegex(RuntimeError, "Save manifest mismatch"):
            capture.capture(self.approved)
        self.assertEqual(path.read_bytes(), b"external change")


if __name__ == "__main__":
    unittest.main()
