import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import continue_stage as cs


def profile(level, checkpoint):
    data = bytearray(13192)
    data[:4] = b"IGSD"
    struct.pack_into(">II", data, 0x1198, level, checkpoint)
    return data


class ContinueTests(unittest.TestCase):
    def test_no_progress(self):
        before = profile(40, 2)
        unrelated = before.copy()
        unrelated[9] = 1
        for after in (before, unrelated, profile(40, 1), profile(41, 3), before[:-1]):
            with self.assertRaises(RuntimeError):
                cs.transition(before, after)

    def test_clone_and_reload(self):
        with tempfile.TemporaryDirectory(dir=cs.gate.ROOT) as tmp:
            root = Path(tmp)
            source = root / "ce-response-script-fake"
            saved = source / "saves-after-run"
            path = saved / cs.PROFILE
            path.parent.mkdir(parents=True)
            path.write_bytes(profile(40, 3))
            change = cs.transition(profile(40, 2), path.read_bytes())
            self.assertEqual(change, (0, (40, 2), (40, 3)))
            with patch.object(cs.gate, "ROOT", root), patch.object(cs.gate, "verify_saves"), \
                    patch.object(cs, "candidate", return_value=(saved, cs.manifest(saved), change)):
                dest, _ = cs.prepare(source)
                logs = dest / "logs"
                self.assertFalse(any(logs.iterdir()))
                self.assertFalse((dest / "saves" / cs.PROFILE).samefile(path))
                (logs / "run_out.log").write_text(
                    f"[saves] folder: {dest / 'saves' / cs.PROFILE.parent.parent}\n"
                    "[cellSaveData] LOAD dir='BCUS98107_PROFILE' (new=0)\n"
                    "[cellSaveData] file op=0 type=0 name='PROFILE.SAV' off=0 size=13192 buf=13192 -> 13192\n"
                    "[cellSaveData] LOAD complete for 'BCUS98107_PROFILE'\n")
                (logs / "run.log").write_text("[ppu] exitspawn data: 4096 bytes\n[rfx] level: level40\n")
                block = bytearray(4096)
                block[16] = 1
                hand = logs / "exitspawn_data.bin"
                hand.write_bytes(block)
                self.assertEqual(cs.verify(source, dest), change)
                block[20] = 40
                hand.write_bytes(block)
                with self.assertRaisesRegex(RuntimeError, "profile-only"):
                    cs.verify(source, dest)
                block[20] = 0
                hand.write_bytes(block)
                (logs / "run.log").write_text("[ppu] exitspawn data: 4096 bytes\n[rfx] level: level40\n-checkpoint")
                with self.assertRaisesRegex(RuntimeError, "forced start"):
                    cs.verify(source, dest)
                (dest / "saves" / cs.PROFILE).write_bytes(profile(40, 2))
                with self.assertRaisesRegex(RuntimeError, "tree mismatch"):
                    cs.verify(source, dest)
                self.assertEqual(path.read_bytes(), profile(40, 3))
