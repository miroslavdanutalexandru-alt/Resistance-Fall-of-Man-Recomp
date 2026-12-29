"""York-only CPU and state snapshots, followed by a separate stack sample."""
import csv
import ctypes as ct
from pathlib import Path
import struct
import subprocess
import time

import psutil


STACK = Path(r"D:\Tools\bin\xstack.exe")


def snapshot(pid, buffer):
    # Windows x64 SYSTEM_PROCESS_INFORMATION followed by SYSTEM_THREAD_INFORMATION.
    if ct.sizeof(ct.c_void_p) != 8:
        raise RuntimeError("x64 Python required")
    status = ct.windll.ntdll.NtQuerySystemInformation(5, buffer, len(buffer), None)
    if status:
        raise RuntimeError(f"Thread query failed: {status:#x}")
    offset = 0
    while True:
        size, count = struct.unpack_from("<II", buffer, offset)
        if struct.unpack_from("<Q", buffer, offset + 80)[0] == pid:
            rows = {}
            for i in range(count):
                kernel, user, owner, tid, state, reason = struct.unpack_from(
                    "<QQ24xQQ12xII", buffer, offset + 256 + i * 80)
                if owner != pid:
                    raise RuntimeError("Unexpected thread layout")
                rows[tid] = (kernel + user, state, reason if state == 5 else -1)
            return rows
        if not size:
            raise ProcessLookupError(pid)
        offset += size


def record(host, exe, ce, out):
    owner = psutil.Process(host.pid)
    deadline = time.monotonic() + 155
    with (out / "run.log").open(errors="replace") as stream:
        while host.poll() is None and time.monotonic() < deadline:
            line = stream.readline()
            if "benchmark: measuring for 30 s" in line:
                break
            if not line:
                time.sleep(.05)
        else:
            raise RuntimeError("Missing York measurement marker")
    target = owner
    if ce:
        target, = [p for p in owner.children() if Path(p.exe()).samefile(exe)]
    if not Path(target.exe()).samefile(exe):
        raise RuntimeError("Unexpected York process")
    buffer = ct.create_string_buffer(16 << 20)
    start = time.monotonic()
    first = snapshot(target.pid, buffer)
    with (out / "threads.csv").open("x", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(("seconds", "tid", "cpu_100ns", "state", "wait_reason"))
        while time.monotonic() - start < 12:
            rows = snapshot(target.pid, buffer)
            elapsed = time.monotonic() - start
            writer.writerows((elapsed, tid, *row) for tid, row in rows.items())
            time.sleep(.02)
    hot = sorted(first.keys() & rows.keys(), key=lambda tid: rows[tid][0] - first[tid][0], reverse=True)
    with (out / "stack.log").open("xb") as log:
        samplers = []
        for tid in hot[:10]:
            if not target.is_running():
                break
            samplers.append(subprocess.Popen([STACK, str(target.pid), "6", str(tid), out / f"{tid}.stack"],
                                             stdout=log, stderr=log, creationflags=subprocess.CREATE_NO_WINDOW))
        for sampler in samplers:
            sampler.wait(timeout=10)
