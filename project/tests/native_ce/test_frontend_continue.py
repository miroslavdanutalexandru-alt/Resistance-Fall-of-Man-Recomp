"""Offline rejection checks; no generated success logs and no game execution."""
import os
from contextlib import ExitStack, nullcontext
from pathlib import Path
import unittest
from unittest.mock import Mock, patch

import frontend_continue as front
import frontend_job as job


class FrontendTests(unittest.TestCase):
    def test_no_inherited_boot_or_input_overrides(self):
        stage = front.gate.ROOT / "ce-frontend-test"
        poison = dict(PS3_ARGV="-checkpoint;2", PS3_EXITSPAWN_DATA="old",
                      PS3_BOOT_PATH="game.self", PS3_GAMEDATA_ROOT="original",
                      CHILD_PS3_ARGV="-level;40", RFOM_BENCH_SCRIPT="0:CROSS", PAD_SCRIPT="old")
        with patch.dict(os.environ, poison):
            argv, env = front.invocation(stage)
        self.assertEqual(env["PS3_GAMEDATA_ROOT"], str(stage / "saves"))
        self.assertEqual(env["RFOM_SAVE_DIR"], str(stage / "saves"))
        self.assertFalse((set(poison) - {"PS3_GAMEDATA_ROOT"}) & env.keys())
        self.assertNotIn("ResistanceFoMGame", argv[-1])
        self.assertNotIn("bench_level", argv[-1])
        self.assertNotIn(r"logs\exitspawn_data.bin", front.INPUTS)

    def test_reject_wrong_build_before_staging(self):
        with patch.object(front, "prepare") as prepare, patch.object(job, "run") as child:
            with self.assertRaisesRegex(RuntimeError, "reviewed"):
                front.capture(["0" * 64] * 6)
            prepare.assert_not_called()
            child.assert_not_called()

    def test_late_level_crash_and_missing_child(self):
        kernel = Mock()
        paths = {Path("front.exe"): "frontend", Path("level.exe"): "level"}
        info = job.desktop._ProcessInfo(dwProcessId=1, hProcess=40)
        handles = {}
        total = 3

        def query(handle, kind, dest, size, length):
            if kind == 3:
                dest._obj.count = dest._obj.assigned = 3
                dest._obj.ids[:3] = [1, 2, 3]
            else:
                dest._obj.total = total
            return True

        def member(handle, group, dest):
            dest._obj.value = 1
            return True

        def image(handle, flags, name, size):
            name.value = "front.exe" if handle == 41 else "level.exe"
            return True

        def code(handle, dest):
            dest._obj.value = 0xc0000005 if handle == 42 else 0
            return True

        kernel.QueryInformationJobObject.side_effect = query
        kernel.OpenProcess.side_effect = [41, 42]
        kernel.IsProcessInJob.side_effect = member
        kernel.QueryFullProcessImageNameW.side_effect = image
        kernel.WaitForSingleObject.return_value = 0
        kernel.GetExitCodeProcess.side_effect = code
        with ExitStack() as cleanup:
            job._observe(kernel, 7, 1, paths, handles, cleanup)
            result = job._result(kernel, 7, info, paths, handles)
            with self.assertRaisesRegex(RuntimeError, "level PID 3 exited"):
                front.check_exits(result)
            total = 4  # A short-lived console helper can disappear between observations.
            with self.assertRaisesRegex(RuntimeError, "unexpected process lifetime"):
                job._result(kernel, 7, info, paths, handles)
            total = 3
            del handles[3]
            with self.assertRaisesRegex(RuntimeError, "Missing"):
                job._result(kernel, 7, info, paths, handles)
            del result["level"]
            with self.assertRaisesRegex(RuntimeError, "Missing"):
                front.check_exits(result)
        self.assertEqual(kernel.CloseHandle.call_count, 2)

    def test_failed_cleanup_is_bounded(self):
        kernel = Mock()
        with patch.object(job.desktop, "_active", side_effect=OSError("query failed")):
            self.assertFalse(job._stop(kernel, 7, 40))
        self.assertEqual(kernel.TerminateJobObject.call_count, 50)

    def test_no_save_recovery_if_job_drain_unknown(self):
        stage = front.gate.ROOT / "ce-frontend-mock"
        with patch.object(front.gate, "exclusive_slot", return_value=nullcontext()), \
                patch.object(front, "prepare", return_value=stage), \
                patch.object(job, "run", side_effect=OSError("mock failure")), \
                patch.object(front.gate, "verify_saves") as check, \
                patch.object(Path, "rename") as rename, patch.object(front.shutil, "copytree") as copy:
            with self.assertRaisesRegex(RuntimeError, "quarantined"):
                front.capture([front.INPUTS[key][1] for key in front.REVIEW])
            rename.assert_not_called()
            copy.assert_not_called()
            check.assert_any_call(front.gate.ORIGINAL)
