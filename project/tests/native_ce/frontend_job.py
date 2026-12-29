"""Track the real frontend and level handles in a private, non-breakaway Windows job."""
from contextlib import ExitStack
import ctypes as ct
from ctypes import wintypes as w
import os
from pathlib import Path
import subprocess
import time
import uuid

import desktop


class _Members(ct.Structure):
    _fields_ = [("assigned", w.DWORD), ("count", w.DWORD), ("ids", ct.c_size_t * 16)]


def _stop(kernel, job, process):
    for _ in range(50):
        try:
            if job is None:
                kernel.TerminateProcess(process, 1)
                if kernel.WaitForSingleObject(process, 100) == 0:
                    return True
            else:
                kernel.TerminateJobObject(job, 1)
                if not desktop._active(kernel, job):
                    return True
                time.sleep(.05)
        except (OSError, KeyboardInterrupt):
            continue
    return False


def _exit(kernel, handle):
    if kernel.WaitForSingleObject(handle, 0) != 0:
        raise RuntimeError("Process exit not signaled")
    code = w.DWORD()
    desktop._check(kernel.GetExitCodeProcess(handle, ct.byref(code)))
    return code.value


def _observe(kernel, job, root, expected, handles, cleanup):
    members = _Members()
    desktop._check(kernel.QueryInformationJobObject(job, 3, ct.byref(members), ct.sizeof(members), None))
    if members.count != members.assigned or members.count > len(members.ids):
        raise RuntimeError("Incomplete job membership")
    for pid in members.ids[:members.count]:
        if pid == root or pid in handles:
            continue
        # SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION. Keep the handle through job drain.
        handle = desktop._check(kernel.OpenProcess(0x101000, False, pid))
        cleanup.callback(desktop._close, kernel.CloseHandle, handle)
        member = w.BOOL()
        desktop._check(kernel.IsProcessInJob(handle, job, ct.byref(member)))
        name = ct.create_unicode_buffer(32768)
        size = w.DWORD(len(name))
        desktop._check(kernel.QueryFullProcessImageNameW(handle, 0, name, ct.byref(size)))
        path = Path(name.value)
        if not member.value or path not in expected or path in (p for p, _ in handles.values()):
            raise RuntimeError("Unexpected or duplicate job member")
        handles[pid] = path, handle


def _result(kernel, job, info, expected, handles):
    accounting = desktop._Accounting()
    desktop._check(kernel.QueryInformationJobObject(job, 1, ct.byref(accounting), ct.sizeof(accounting), None))
    if accounting.active:
        raise RuntimeError("Job still active")
    roles = {expected[path] for path, _ in handles.values()}
    if (accounting.total != 1 + len(handles) or len(roles) != len(handles) or
            roles not in ({"frontend", "level"}, {"frontend", "level", "console"})):
        raise RuntimeError("Missing or unexpected process lifetime")
    result = {"shell": [info.dwProcessId, _exit(kernel, info.hProcess)]}
    for pid, (path, handle) in handles.items():
        result[expected[path]] = [pid, _exit(kernel, handle)]
    return result


def run(argv, cwd, env, expected, drained, timeout=360):
    user, kernel = desktop._apis()
    system = ct.create_unicode_buffer(32768)
    kernel.GetSystemDirectoryW.argtypes = [w.LPWSTR, w.UINT]
    length = kernel.GetSystemDirectoryW(system, len(system))
    if not 0 < length < len(system) or len(expected) != 2 or set(expected.values()) != {"frontend", "level"}:
        raise RuntimeError("Cannot establish private job image paths")
    expected = {**expected, Path(system.value) / "conhost.exe": "console"}
    kernel.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
    kernel.OpenProcess.restype = w.HANDLE
    kernel.IsProcessInJob.argtypes = [w.HANDLE, w.HANDLE, ct.POINTER(w.BOOL)]
    kernel.QueryFullProcessImageNameW.argtypes = [w.HANDLE, w.DWORD, w.LPWSTR, ct.POINTER(w.DWORD)]
    name = "R1CE_" + uuid.uuid4().hex
    entries = sorted({**env, "R1_CE_DESKTOP": name}.items(), key=lambda pair: pair[0].upper())
    block = ct.create_unicode_buffer("".join(f"{k}={v}\0" for k, v in entries))
    startup = desktop._StartupInfo(cb=ct.sizeof(desktop._StartupInfo), lpDesktop=name, dwFlags=1, wShowWindow=0)
    info = desktop._ProcessInfo()
    command = ct.create_unicode_buffer(subprocess.list2cmdline(argv))
    with ExitStack() as cleanup:
        desk = desktop._check(user.CreateDesktopW(name, None, None, 0, 2, None))
        cleanup.callback(desktop._close, user.CloseDesktop, desk)
        job = desktop._check(kernel.CreateJobObjectW(None, None))
        cleanup.callback(desktop._close, kernel.CloseHandle, job)
        limits = desktop._Limits(flags=0x2000)
        desktop._check(kernel.SetInformationJobObject(job, 9, ct.byref(limits), ct.sizeof(limits)))
        assigned = False
        handles = {}
        desktop._check(kernel.CreateProcessW(os.fspath(argv[0]), command, None, None, False, 0x08000404,
                                             block, os.fspath(cwd), ct.byref(startup), ct.byref(info)))
        cleanup.callback(desktop._close, kernel.CloseHandle, info.hProcess)
        cleanup.callback(desktop._close, kernel.CloseHandle, info.hThread)
        try:
            desktop._check(kernel.AssignProcessToJobObject(job, info.hProcess))
            assigned = True
            deadline = time.monotonic() + timeout
            if kernel.ResumeThread(info.hThread) != 1:
                raise OSError("Suspended frontend harness did not resume")
            while desktop._active(kernel, job):
                if time.monotonic() >= deadline:
                    raise subprocess.TimeoutExpired(argv, timeout)
                _observe(kernel, job, info.dwProcessId, expected, handles, cleanup)
                time.sleep(.02)
        except BaseException:
            if _stop(kernel, job if assigned else None, info.hProcess):
                drained.set()
            raise
        drained.set()
        return _result(kernel, job, info, expected, handles)
