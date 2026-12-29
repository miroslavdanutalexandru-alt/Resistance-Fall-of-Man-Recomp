"""Windows UI isolation for one coordinator-approved child, not a security sandbox."""
from contextlib import ExitStack
import ctypes as ct
from ctypes import wintypes as w
import os
import subprocess
import time
import uuid


class _StartupInfo(ct.Structure):
    _fields_ = [
        ("cb", w.DWORD), ("lpReserved", w.LPWSTR), ("lpDesktop", w.LPWSTR),
        ("lpTitle", w.LPWSTR), ("dwX", w.DWORD), ("dwY", w.DWORD),
        ("dwXSize", w.DWORD), ("dwYSize", w.DWORD), ("dwXCountChars", w.DWORD),
        ("dwYCountChars", w.DWORD), ("dwFillAttribute", w.DWORD), ("dwFlags", w.DWORD),
        ("wShowWindow", w.WORD), ("cbReserved2", w.WORD), ("lpReserved2", w.LPVOID),
        ("hStdInput", w.HANDLE), ("hStdOutput", w.HANDLE), ("hStdError", w.HANDLE),
    ]


class _ProcessInfo(ct.Structure):
    _fields_ = [("hProcess", w.HANDLE), ("hThread", w.HANDLE),
                ("dwProcessId", w.DWORD), ("dwThreadId", w.DWORD)]


class _Limits(ct.Structure):
    _fields_ = [("cpu", ct.c_int64 * 2), ("flags", w.DWORD),
                ("working_set", ct.c_size_t * 2), ("process_limit", w.DWORD),
                ("affinity", ct.c_size_t), ("priority", w.DWORD), ("scheduling", w.DWORD),
                ("io_counters", ct.c_uint64 * 6), ("memory", ct.c_size_t * 4)]


class _Accounting(ct.Structure):
    _fields_ = [("times", ct.c_int64 * 4), ("faults", w.DWORD), ("total", w.DWORD),
                ("active", w.DWORD), ("terminated", w.DWORD)]


def _apis():
    if os.name != "nt":
        raise OSError("Desktop isolation requires Windows")
    user = ct.WinDLL("user32", use_last_error=True)
    kernel = ct.WinDLL("kernel32", use_last_error=True)
    user.CreateDesktopW.argtypes = [w.LPCWSTR, w.LPCWSTR, w.LPVOID, w.DWORD, w.DWORD, w.LPVOID]
    user.CreateDesktopW.restype = w.HANDLE
    user.CloseDesktop.argtypes = [w.HANDLE]
    kernel.CreateProcessW.argtypes = [
        w.LPCWSTR, w.LPWSTR, w.LPVOID, w.LPVOID, w.BOOL, w.DWORD, w.LPVOID,
        w.LPCWSTR, ct.POINTER(_StartupInfo), ct.POINTER(_ProcessInfo),
    ]
    kernel.WaitForSingleObject.argtypes = [w.HANDLE, w.DWORD]
    kernel.WaitForSingleObject.restype = w.DWORD
    kernel.GetExitCodeProcess.argtypes = [w.HANDLE, ct.POINTER(w.DWORD)]
    kernel.TerminateProcess.argtypes = [w.HANDLE, w.UINT]
    kernel.CreateJobObjectW.argtypes = [w.LPVOID, w.LPCWSTR]
    kernel.CreateJobObjectW.restype = w.HANDLE
    kernel.SetInformationJobObject.argtypes = [w.HANDLE, ct.c_int, w.LPVOID, w.DWORD]
    kernel.QueryInformationJobObject.argtypes = [w.HANDLE, ct.c_int, w.LPVOID, w.DWORD, w.LPVOID]
    kernel.AssignProcessToJobObject.argtypes = [w.HANDLE, w.HANDLE]
    kernel.TerminateJobObject.argtypes = [w.HANDLE, w.UINT]
    kernel.ResumeThread.argtypes = [w.HANDLE]
    kernel.ResumeThread.restype = w.DWORD
    kernel.CloseHandle.argtypes = [w.HANDLE]
    return user, kernel


def _check(result):
    if not result:
        raise ct.WinError(ct.get_last_error())
    return result


def _close(func, handle):
    _check(func(handle))


def _active(kernel, job):
    info = _Accounting()
    _check(kernel.QueryInformationJobObject(job, 1, ct.byref(info), ct.sizeof(info), None))
    return info.active


def _stop(kernel, job, process):
    # Never unwind into save recovery on a failed query or a second interrupt.
    retry = False
    while True:
        try:
            if retry:
                time.sleep(0.05)
            retry = True
            if job is None:  # Assignment failed; the suspended child never ran.
                kernel.TerminateProcess(process, 1)
                if kernel.WaitForSingleObject(process, 100) == 0:
                    return
            else:
                kernel.TerminateJobObject(job, 1)
                if not _active(kernel, job):
                    return
        except (OSError, KeyboardInterrupt):
            continue


def run_isolated(argv, cwd, env, timeout=130):
    """Wait for the entire private job, including descendants of the harness."""
    user, kernel = _apis()
    if isinstance(argv, (str, bytes)) or not argv:
        raise ValueError("Expected an argument list")
    args = [os.fspath(arg) for arg in argv]
    cwd = os.fspath(cwd)
    if not os.path.isabs(args[0]) or any("\0" in s for s in [cwd, *args]):
        raise ValueError("Expected absolute executable path and NUL-free arguments")
    name = "R1CE_" + uuid.uuid4().hex
    env = {**env, "R1_CE_DESKTOP": name}
    entries = []
    for key, value in sorted(env.items(), key=lambda pair: pair[0].upper()):
        if not key or "=" in key or "\0" in key or "\0" in value:
            raise ValueError("Invalid environment entry")
        entries.append(key + "=" + value)
    # create_unicode_buffer appends the second terminating NUL.
    block = ct.create_unicode_buffer("\0".join(entries) + "\0")
    command = ct.create_unicode_buffer(subprocess.list2cmdline(args))
    startup = _StartupInfo(cb=ct.sizeof(_StartupInfo), lpDesktop=name,
                           dwFlags=0x1, wShowWindow=0)  # STARTF_USESHOWWINDOW, SW_HIDE
    info = _ProcessInfo()
    with ExitStack() as cleanup:
        # A desktop name without a station selects the parent's window station.
        desk = _check(user.CreateDesktopW(name, None, None, 0, 0x0002, None))  # DESKTOP_CREATEWINDOW
        cleanup.callback(_close, user.CloseDesktop, desk)
        job = _check(kernel.CreateJobObjectW(None, None))
        cleanup.callback(_close, kernel.CloseHandle, job)
        limits = _Limits(flags=0x2000)  # KILL_ON_JOB_CLOSE, no breakaway
        _check(kernel.SetInformationJobObject(job, 9, ct.byref(limits), ct.sizeof(limits)))
        flags = 0x08000404  # CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | CREATE_SUSPENDED
        _check(kernel.CreateProcessW(args[0], command, None, None, False, flags,
                                     block, cwd, ct.byref(startup), ct.byref(info)))
        cleanup.callback(_close, kernel.CloseHandle, info.hProcess)
        cleanup.callback(_close, kernel.CloseHandle, info.hThread)
        assigned = False
        try:
            _check(kernel.AssignProcessToJobObject(job, info.hProcess))
            assigned = True
            deadline = time.monotonic() + timeout
            if kernel.ResumeThread(info.hThread) != 1:
                raise OSError("Failed to resume suspended harness")
            while _active(kernel, job):
                if time.monotonic() >= deadline:
                    raise subprocess.TimeoutExpired(args, timeout)
                time.sleep(0.02)
        except BaseException:
            _stop(kernel, job if assigned else None, info.hProcess)
            raise
        code = w.DWORD()
        _check(kernel.GetExitCodeProcess(info.hProcess, ct.byref(code)))
        if code.value:
            raise subprocess.CalledProcessError(code.value, args)
        return code.value
