"""Mock API failures and exercise a harmless Python process tree on Windows."""
import ctypes as ct
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import Mock, call, patch

import desktop


class DesktopTests(unittest.TestCase):
    def setUp(self):
        self.user = Mock(spec=["CreateDesktopW", "CloseDesktop"])
        self.kernel = Mock(spec=["CreateProcessW", "WaitForSingleObject", "GetExitCodeProcess",
                                 "TerminateProcess", "CloseHandle", "CreateJobObjectW",
                                 "SetInformationJobObject", "QueryInformationJobObject",
                                 "AssignProcessToJobObject", "TerminateJobObject", "ResumeThread"])
        api = patch.object(desktop, "_apis", return_value=(self.user, self.kernel))
        api.start()
        self.addCleanup(api.stop)
        self.user.CreateDesktopW.return_value = 0x100000001
        self.kernel.WaitForSingleObject.return_value = 0
        self.kernel.CreateJobObjectW.return_value = 44
        self.kernel.ResumeThread.return_value = 1
        self.kernel.CreateProcessW.side_effect = self.create
        self.kernel.GetExitCodeProcess.side_effect = self.exit_code
        self.code = 0
        self.cwd = Path.cwd()
        self.argv = [self.cwd / "mock only.exe", "two words", "", 'a"b']

    def create(self, exe, command, pa, ta, inherit, flags, env, cwd, startup, info):
        self.assertEqual(exe, str(self.argv[0]))
        self.assertEqual(command.value, subprocess.list2cmdline(self.argv))
        self.assertEqual(cwd, str(self.cwd))
        self.assertFalse(inherit)
        self.assertEqual(flags, 0x08000404)
        si = startup._obj
        name = self.user.CreateDesktopW.call_args.args[0]
        self.assertEqual(env[:], f"a=ț\0R1_CE_DESKTOP={name}\0Z=2\0\0")
        self.assertRegex(name, r"^R1CE_[0-9a-f]{32}$")
        self.assertEqual(si.lpDesktop, name)
        self.assertEqual((si.dwFlags, si.wShowWindow), (1, 0))
        self.assertEqual(si.cb, ct.sizeof(si))
        info._obj.hProcess, info._obj.hThread = 42, 43
        return True

    def exit_code(self, process, output):
        self.assertEqual(process, 42)
        output._obj.value = self.code
        return True

    def launch(self):
        return desktop.run_isolated(self.argv, self.cwd, {"Z": "2", "a": "ț"})

    def assert_closed(self):
        self.assertEqual(self.kernel.CloseHandle.call_args_list, [call(43), call(42), call(44)])
        self.user.CloseDesktop.assert_called_once_with(0x100000001)

    def test_hidden_explicit_desktop_and_wait(self):
        self.assertEqual(self.launch(), 0)
        self.assertEqual(self.kernel.SetInformationJobObject.call_args.args[2]._obj.flags, 0x2000)
        calls = self.kernel.method_calls
        self.assertLess(calls.index(call.AssignProcessToJobObject(44, 42)), calls.index(call.ResumeThread(43)))
        self.kernel.QueryInformationJobObject.assert_called_once()
        self.kernel.TerminateProcess.assert_not_called()
        self.assert_closed()

    def test_nonzero_exit(self):
        self.code = 0xC0000005
        with self.assertRaises(subprocess.CalledProcessError) as error:
            self.launch()
        self.assertEqual(error.exception.returncode, self.code)
        self.assert_closed()

    def test_no_fallback_on_desktop_failure(self):
        self.user.CreateDesktopW.return_value = None
        with self.assertRaises(OSError):
            self.launch()
        self.kernel.CreateProcessW.assert_not_called()
        self.user.CloseDesktop.assert_not_called()

    def test_no_retry_on_process_failure(self):
        self.kernel.CreateProcessW.side_effect = None
        self.kernel.CreateProcessW.return_value = False
        with self.assertRaises(OSError):
            self.launch()
        self.kernel.CreateProcessW.assert_called_once()
        self.kernel.CloseHandle.assert_called_once_with(44)
        self.user.CloseDesktop.assert_called_once_with(0x100000001)

    def test_assignment_failure_never_resumes(self):
        self.kernel.AssignProcessToJobObject.return_value = False
        with self.assertRaises(OSError):
            self.launch()
        self.kernel.ResumeThread.assert_not_called()
        self.kernel.TerminateProcess.assert_called_once_with(42, 1)
        self.kernel.WaitForSingleObject.assert_called_once_with(42, 100)
        self.kernel.GetExitCodeProcess.assert_not_called()
        self.assert_closed()

    def test_job_setup_failure_never_creates_child(self):
        self.kernel.SetInformationJobObject.return_value = False
        with self.assertRaises(OSError):
            self.launch()
        self.kernel.CreateProcessW.assert_not_called()
        self.kernel.CloseHandle.assert_called_once_with(44)

    def test_resume_failure_drains_job(self):
        self.kernel.ResumeThread.return_value = 0xFFFFFFFF
        with patch.object(desktop, "_active", side_effect=[OSError(), 1, 0]) as active:
            with self.assertRaises(OSError):
                self.launch()
            self.assertEqual(active.call_count, 3)
        self.kernel.TerminateJobObject.assert_called_with(44, 1)
        self.assert_closed()

    def test_cleanup_failure_still_closes_other_handles(self):
        self.kernel.CloseHandle.side_effect = [False, True, True]
        with self.assertRaises(OSError):
            self.launch()
        self.assert_closed()

    def test_invalid_environment_never_launches(self):
        with self.assertRaises(ValueError):
            desktop.run_isolated(self.argv, self.cwd, {"A": "bad\0B=2"})
        self.user.CreateDesktopW.assert_not_called()
        self.kernel.CreateProcessW.assert_not_called()


@unittest.skipUnless(os.name == "nt", "Windows job objects")
class ProcessTreeTests(unittest.TestCase):
    def tree(self, delay):
        grandchild = (
            "import time,os,pathlib; p=pathlib.Path; "
            "p('started').write_text(str(os.getpid())); "
            f"time.sleep({delay}); p('finished').touch()"
        )
        child = f"import subprocess,sys; subprocess.Popen([sys.executable,'-c',{grandchild!r}])"
        return [sys.executable, "-c", child]

    def test_wait_for_grandchild(self):
        with tempfile.TemporaryDirectory() as tmp:
            desktop.run_isolated(self.tree(0.3), tmp, os.environ, timeout=10)
            self.assertTrue((Path(tmp) / "finished").exists())

    def test_timeout_stops_grandchild(self):
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(subprocess.TimeoutExpired):
                desktop.run_isolated(self.tree(30), tmp, os.environ, timeout=3)
            pid = int((Path(tmp) / "started").read_text())
            _, kernel = desktop._apis()
            kernel.OpenProcess.argtypes = [desktop.w.DWORD, desktop.w.BOOL, desktop.w.DWORD]
            kernel.OpenProcess.restype = desktop.w.HANDLE
            handle = kernel.OpenProcess(0x100000, False, pid)
            if handle:
                try:
                    self.assertEqual(kernel.WaitForSingleObject(handle, 0), 0)
                finally:
                    kernel.CloseHandle(handle)
            else:
                self.assertEqual(ct.get_last_error(), 87)
            self.assertFalse((Path(tmp) / "finished").exists())


if __name__ == "__main__":
    unittest.main()
