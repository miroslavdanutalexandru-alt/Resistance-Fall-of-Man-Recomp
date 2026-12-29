"""Bounded x64 variant of ChimeraCoordinator/sampler.py; never launches a game.

Pass --map play.map and either --pid PID --out NEW_FOLDER or --replay level40.csv.
RIP observations include parked threads; use CPU deltas, not hits, for CPU time.
"""
import argparse
import bisect
from collections import Counter, defaultdict
import csv
import ctypes as C
from ctypes import wintypes as W
import math
from pathlib import Path
import re
import statistics
import struct
import subprocess
import time

import psutil

PM = r"D:\Tools\dlss\presentmon\PresentMon.exe"
k = C.WinDLL("kernel32", use_last_error=True)
k.OpenThread.restype = k.OpenProcess.restype = W.HANDLE
k.GetProcessIdOfThread.restype = W.DWORD


def lane(name, obj):
    if "ppu_recomp" in obj or name.startswith("?func_"):
        return "PPU"
    if "spu_recomp" in obj or "_spu_func_" in name or name.startswith("spu_"):
        return "SPU"
    if "present" in name.lower() and "rsx" in obj:
        return "present"
    if "cellGcmSys" in obj and re.search("fifo|walker", name, re.I):
        return "FIFO"
    return "RSX" if "rsx_" in obj or "cellGcmSys" in obj else "other"


def symbols(mp, exe):
    with exe.open("rb") as f:
        f.seek(60)
        f.seek(struct.unpack("<I", f.read(4))[0])
        pe = f.read(88)
    if pe[:6] != b"PE\0\0\x64\x86" or C.sizeof(C.c_void_p) != 8:
        raise ValueError("requires x64 executable and Python")
    stamp = struct.unpack_from("<I", pe, 8)[0]
    base = struct.unpack_from("<Q", pe, 48)[0]
    text_end = sum(struct.unpack_from("<I", pe, i)[0] for i in (28, 44))
    pattern = re.compile(r"^\s*0001:[\da-f]+\s+(\S+)\s+([\da-f]{16})\s+(.*)", re.I)
    rows = []
    with mp.open(encoding="latin1") as f:
        header = "".join(next(f) for _ in range(6))
        if int(re.search(r"Timestamp is (\w+)", header)[1], 16) != stamp or \
                int(re.search(r"Preferred load address is (\w+)", header)[1], 16) != base:
            raise ValueError("EXE and MAP mismatch")
        for line in f:
            m = pattern.match(line)
            if m:
                rows.append((int(m[2], 16) - base, lane(m[1], m[3]), m[1]))
    rows.sort()
    counts = Counter(r[1] for r in rows)
    print("map symbols", dict(counts), flush=True)
    if not {"PPU", "SPU", "FIFO", "present"} <= counts.keys():
        raise ValueError("missing required map symbols")
    addresses = [r[0] for r in rows]

    def resolve(rva):
        i = bisect.bisect_right(addresses, rva) - 1
        return rows[i][1:] if i >= 0 and rva < text_end else ("external", "-")

    return resolve


def summarize(path, pid):
    groups = defaultdict(list)
    with path.open(encoding="utf-8-sig", newline="") as f:
        for row in csv.DictReader(f):
            if pid is None or int(row["ProcessID"]) == pid:
                groups[row["ProcessID"], row["SwapChainAddress"]].append(row)
    if not groups:
        raise ValueError("no matching presents")
    for key, rows in groups.items():
        for modern, legacy in (("FrameTime", "MsBetweenPresents"), ("DisplayedTime", "MsBetweenDisplayChange")):
            field = modern if modern in rows[0] else legacy
            if field not in rows[0]:
                continue
            ms = sorted(float(r[field]) for r in rows if r[field] not in ("NA", "") and float(r[field]) > 0)
            if not ms:
                continue
            n = len(ms)
            print(key, field, n, "avg_fps %.2f low1 %.2f p99_ms %.3f over16.67 %.2f%%" %
                  (1000/statistics.mean(ms), 1000/statistics.mean(ms[-math.ceil(n/100):]),
                   ms[math.ceil(.99*n)-1], 100*sum(x > 16.67 for x in ms)/n))
        for field in ("CPUBusy", "GPUBusy", "MsCPUBusy", "MsGPUBusy", "MsInPresentAPI"):
            if field not in rows[0]:
                continue
            values = [float(r[field]) for r in rows if r[field] not in ("NA", "")]
            if values and field in ("GPUBusy", "MsGPUBusy") and not any(values):
                print(field, "unavailable (all zero)")
            elif values:
                print(field, "mean_ms %.3f" % statistics.mean(values), len(values))


def sample(proc, base, resolve, seconds, folder):
    handles, cpu, hits = {}, {}, defaultdict(Counter)
    context = C.create_string_buffer(1248)
    ptr = (C.addressof(context) + 15) & ~15
    errors = Counter()
    start = refresh = time.perf_counter()
    try:
        with (folder / "rip.csv").open("x", newline="") as f, \
                (folder / "cpu.csv").open("x", newline="") as cpu_file:
            writer = csv.writer(f)
            writer.writerow(["qpc", "tid", "lane", "symbol"])
            times = csv.writer(cpu_file)
            times.writerow(["qpc", "tid", "cpu_seconds"])
            qpc = C.c_longlong()
            hot = []
            while time.perf_counter() - start < seconds:
                now = time.perf_counter()
                if now >= refresh:
                    if not proc.is_running():
                        break
                    current = {t.id: t.user_time + t.system_time for t in proc.threads()}
                    k.QueryPerformanceCounter(C.byref(qpc))
                    times.writerows((qpc.value, t, v) for t, v in current.items())
                    delta = {t: v - cpu.get(t, v) for t, v in current.items()}
                    cpu = current
                    hot = [t for t in sorted(delta, key=delta.get, reverse=True) if delta[t] > 0][:16]
                    refresh = now + .5
                for tid in hot:
                    if tid not in handles:
                        h = W.HANDLE(k.OpenThread(0x0002 | 0x0008 | 0x0800, False, tid))
                        if not h or k.GetProcessIdOfThread(h) != proc.pid:
                            if h:
                                k.CloseHandle(h)
                            errors["open"] += 1
                            continue
                        handles[tid] = h
                    h = handles[tid]
                    C.c_uint32.from_address(ptr + 0x30).value = 0x100001
                    k.QueryPerformanceCounter(C.byref(qpc))
                    if k.SuspendThread(h) == -1:
                        errors["suspend"] += 1
                        continue
                    try:
                        ok = k.GetThreadContext(h, C.c_void_p(ptr))
                    finally:
                        if k.ResumeThread(h) == -1:
                            raise C.WinError(C.get_last_error())
                    if ok:
                        tag = resolve(C.c_uint64.from_address(ptr + 0xf8).value - base)
                        writer.writerow([qpc.value, tid, *tag])
                        hits[tid][tag] += 1
                    else:
                        errors["context"] += 1
                time.sleep(max(0, .01 - (time.perf_counter() - now)))
    finally:
        for h in handles.values():
            k.CloseHandle(h)
    print("elapsed", time.perf_counter()-start, "errors", dict(errors))
    for tid, counter in hits.items():
        print(tid, sum(counter.values()), counter.most_common(6))
    if not hits:
        raise ValueError("no usable RIP observations")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--map", type=Path, required=True)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--pid", type=int)
    mode.add_argument("--replay", type=Path)
    parser.add_argument("--seconds", type=int, choices=range(2, 61), default=15)
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    if args.replay:
        symbols(args.map, args.map.with_name("r1_ce_play.exe"))
        summarize(args.replay, None)
        return
    proc = psutil.Process(args.pid)
    exe = Path(proc.exe())
    if not args.out or exe.name.lower() != "r1_ce_play.exe":
        parser.error("requires r1_ce_play.exe PID and --out NEW_FOLDER")
    resolve = symbols(args.map, exe)
    hp = W.HANDLE(k.OpenProcess(0x410, False, proc.pid))
    base, needed = C.c_void_p(), W.DWORD()
    try:
        if not hp or not k.K32EnumProcessModules(hp, C.byref(base), C.sizeof(base), C.byref(needed)) \
                or not base.value or not proc.is_running():
            raise RuntimeError("cannot identify live module")
    finally:
        if hp:
            k.CloseHandle(hp)
    args.out.mkdir()
    path = args.out / "present.csv"
    with (args.out / "present.log").open("x") as log:
        with subprocess.Popen([PM, "--process_id", str(proc.pid), "--session_name", f"r1-{proc.pid}",
                               "--qpc_time", "--timed", str(args.seconds), "--terminate_after_timed",
                               "--terminate_on_proc_exit", "--output_file", str(path)],
                              stdout=log, stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW) as pm:
            try:
                sample(proc, base.value, resolve, args.seconds, args.out)
                if pm.wait(timeout=6):
                    raise RuntimeError("PresentMon failed; see present.log")
            finally:
                if pm.poll() is None:
                    pm.kill()
    summarize(path, proc.pid)


if __name__ == "__main__":
    main()
