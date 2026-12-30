"""Summarize an RFOM_PROFILE=1 benchmark run (rfom_profile.cpp) into a per-frame breakdown.

usage: r1_profile_sum.py <run folder with profile_*.csv/bin> [--map play.map] [--top 25] [--spike 2.0]

Prints:
  1. frame stats over the profile window (median / p99 / 1% low)
  2. per thread: CPU ms/frame (kernel+user from the kernel's thread records), state share
     (running / ready / waiting split by wait reason), samples
  3. per busy thread: top self-time symbols (game exe -> play.map symbol; other modules -> module name),
     scaled to ms/frame by the thread's CPU time
  4. spikes (frame > --spike x median): which threads ran more than usual in that frame and their top symbols
  5. sampler overhead (its own CPU time) and loss counters
A sample = "this thread ran during the last 1 ms tick; here is where it was". Threads that did not run are never
sampled, so self time is per-thread CPU, not wall time.
"""
import argparse
import bisect
import collections
import csv
import os
import re
import struct
import sys

STATES = {0: "init", 1: "ready", 2: "running", 3: "standby", 4: "terminated", 5: "waiting", 6: "transition",
          7: "ready"}
REASONS = ["Executive", "FreePage", "PageIn", "PoolAlloc", "Delay(Sleep)", "Suspended", "UserRequest",
           "WrExecutive", "WrFreePage", "WrPageIn", "WrPoolAlloc", "WrDelay(Sleep)", "WrSuspended",
           "WrUserRequest", "WrEventPair", "WrQueue", "WrLpcReceive", "WrLpcReply", "WrVirtualMemory",
           "WrPageOut", "WrRendezvous", "WrKeyedEvent", "WrTerminated", "WrProcessInSwap", "WrCpuRateControl",
           "WrCalloutStack", "WrKernel", "WrResource", "WrPushLock", "WrMutex", "WrQuantumEnd", "WrDispatchInt",
           "WrPreempted", "WrYieldExecution", "WrFastMutex", "WrGuardedMutex", "WrRundown",
           "WrAlertByThreadId(SRW/CV/WaitOnAddress)", "WrDeferredPreempt", "WrPhysicalFault"]


def reason_name(r):
    return REASONS[r] if r < len(REASONS) else f"reason{r}"


def load_meta(d):
    meta = {}
    with open(os.path.join(d, "profile_meta.txt")) as f:
        for line in f:
            k, _, v = line.strip().partition(" ")
            meta[k] = v
    return meta


def load_map(path):
    """MSVC/lld /MAP publics: ' 0001:00080160       ?func_0006FEB0@@YA... 0000000140081160     obj'"""
    base, syms = 0x140000000, []
    pat = re.compile(r"^\s*0001:[0-9a-fA-F]+\s+(\S+)\s+([0-9a-fA-F]{16})\s")
    with open(path, errors="replace") as f:
        for line in f:
            if "Preferred load address is" in line:
                base = int(line.split()[-1], 16)
                continue
            m = pat.match(line)
            if m:
                syms.append((int(m.group(2), 16) - base, m.group(1)))
    syms.sort()
    return [s[0] for s in syms], [pretty(s[1]) for s in syms]


def pretty(name):
    m = re.match(r"\?(func_[0-9A-Fa-f]{8})@", name)
    if m:
        return m.group(1)
    m = re.match(r"\?([A-Za-z_][\w]*)@", name)
    return m.group(1) if m else name


class Resolver:
    def __init__(self, d, mapfile):
        self.mods = []
        with open(os.path.join(d, "profile_modules.csv")) as f:
            for r in csv.DictReader(f):
                self.mods.append((int(r["base"], 16), int(r["size"]), os.path.basename(r["path"])))
        self.mods.sort()
        self.starts = [m[0] for m in self.mods]
        self.exe = self.mods and max(self.mods, key=lambda m: m[2].lower().endswith(".exe"))
        self.addrs, self.names = load_map(mapfile) if mapfile else ([], [])

    def __call__(self, rip):
        i = bisect.bisect_right(self.starts, rip) - 1
        if i < 0 or rip >= self.mods[i][0] + self.mods[i][1]:
            return "?jit/unknown"
        base, _, name = self.mods[i]
        if name.lower().endswith(".exe") and self.addrs:
            rva = rip - base
            j = bisect.bisect_right(self.addrs, rva) - 1
            return self.names[j] if j >= 0 else f"{name}+0x{rva:X}"
        return name


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("dir")
    ap.add_argument("--map")
    ap.add_argument("--top", type=int, default=25)
    ap.add_argument("--spike", type=float, default=2.0)
    a = ap.parse_args()
    d = a.dir
    meta = load_meta(d)
    hz = int(meta["qpc_hz"])
    rate = int(meta["hz"])
    mapfile = a.map or next((p for p in (os.path.join(d, "play.map"), os.path.join(d, "..", "play.map"))
                             if os.path.exists(p)), None)
    res = Resolver(d, mapfile)

    threads = {}
    with open(os.path.join(d, "profile_threads.csv")) as f:
        for r in csv.DictReader(f):
            threads[int(r["idx"])] = (int(r["tid"]), r["name"] or f"tid{r['tid']}")

    frames = []
    with open(os.path.join(d, "profile_frames.csv")) as f:
        frames = [int(r["qpc"]) for r in csv.DictReader(f)]
    ft = [(frames[i + 1] - frames[i]) * 1000.0 / hz for i in range(len(frames) - 1)]
    nfr = max(1, len(ft))
    s = sorted(ft)
    med = s[len(s) // 2] if s else 0
    p99 = s[min(len(s) - 1, int(len(s) * 0.99))] if s else 0
    k = max(1, -(-len(s) // 100))
    low1 = 1000.0 / (sum(s[-k:]) / k) if s else 0
    win_ms = (frames[-1] - frames[0]) * 1000.0 / hz if len(frames) > 1 else 0
    print(f"== frames: {len(ft)}  window {win_ms / 1000:.1f} s  avg {1000 * len(ft) / win_ms if win_ms else 0:.2f} fps"
          f"  median {med:.2f} ms  p99 {p99:.2f} ms  1% low {low1:.1f} fps  max {s[-1] if s else 0:.1f} ms")

    # states: per thread, share of polls in each state/reason; CPU from first/last cpu_100ns in the frame window
    st_count = collections.defaultdict(collections.Counter)
    cpu_first, cpu_last = {}, {}
    f0, f1 = (frames[0], frames[-1]) if len(frames) > 1 else (0, 1 << 62)
    with open(os.path.join(d, "profile_states.csv")) as f:
        for r in csv.reader(f):
            if r[0] == "qpc":
                continue
            q, idx, state, reason, _, cpu = int(r[0]), int(r[1]), int(r[2]), int(r[3]), int(r[4]), int(r[5])
            if q < f0 or q > f1:
                continue
            key = STATES.get(state, f"state{state}")
            if key == "waiting":
                key = "wait:" + reason_name(reason)
            st_count[idx][key] += 1
            cpu_first.setdefault(idx, cpu)
            cpu_last[idx] = cpu

    samples = []
    with open(os.path.join(d, "profile_samples.bin"), "rb") as f:
        magic, ver, size, _ = struct.unpack("<4I", f.read(16))
        assert magic == 0x53504652 and ver == 1 and size == 24, "not an RFPS v1 file"
        data = f.read()
    for q, idx, _, rip in struct.iter_unpack("<QIIQ", data):
        if f0 <= q <= f1:
            samples.append((q, idx, rip))
    by_thread = collections.defaultdict(list)
    for q, idx, rip in samples:
        by_thread[idx].append((q, rip))

    cpu_ms = {i: (cpu_last[i] - cpu_first[i]) / 1e4 / nfr for i in cpu_last}
    order = sorted(threads, key=lambda i: -cpu_ms.get(i, 0))
    print("\n== threads (CPU ms/frame from kernel+user time; state share of the 1/" f"{int(meta['state_div'])}-tick polls)")
    print(f"  {'thread':34} {'tid':>6} {'cpu ms/f':>8} {'samples':>8}  states")
    for i in order:
        tid, name = threads[i]
        c = st_count.get(i)
        if not c or (cpu_ms.get(i, 0) < 0.05 and not by_thread.get(i)):
            continue
        tot = sum(c.values())
        parts = ", ".join(f"{k} {100 * v / tot:.0f}%" for k, v in c.most_common(4))
        print(f"  {name[:34]:34} {tid:>6} {cpu_ms.get(i, 0):8.2f} {len(by_thread.get(i, [])):8}  {parts}")
    total_cpu = sum(cpu_ms.values())
    print(f"  process CPU {total_cpu:.1f} ms/frame = {total_cpu / med if med else 0:.2f} cores at the median frame")

    print("\n== top self time per busy thread (share of samples x thread CPU ms/frame)")
    for i in order[:12]:
        smp = by_thread.get(i)
        if not smp or cpu_ms.get(i, 0) < 0.3:
            continue
        cnt = collections.Counter(res(r) for _, r in smp)
        n = len(smp)
        print(f"  -- {threads[i][1]} ({cpu_ms[i]:.2f} ms/frame, {n} samples)")
        for sym, v in cnt.most_common(a.top):
            print(f"     {100 * v / n:5.1f}%  {cpu_ms[i] * v / n:6.3f} ms/f  {sym}")

    print(f"\n== spikes: frames > {a.spike:.1f} x median ({a.spike * med:.1f} ms)")
    qs = [q for q, _, _ in samples]
    per_frame_avg = {i: len(v) / nfr for i, v in by_thread.items()}
    spikes = [(ft[j], j) for j in range(len(ft)) if ft[j] > a.spike * med]
    print(f"  {len(spikes)} spikes, {sum(x for x, _ in spikes) - med * len(spikes):.0f} ms over the median in total")
    for ms, j in sorted(spikes, reverse=True)[:15]:
        lo, hi = bisect.bisect_left(qs, frames[j]), bisect.bisect_right(qs, frames[j + 1])
        win = samples[lo:hi]
        cnt = collections.Counter(idx for _, idx, _ in win)
        extra = sorted(((cnt[i] - per_frame_avg.get(i, 0) * ms / med, i) for i in cnt), reverse=True)[:4]
        desc = "; ".join(f"{threads[i][1][:24]} +{e:.0f}" for e, i in extra if e > 1)
        print(f"  frame {j:5} {ms:7.1f} ms  extra samples: {desc or '-'}")
        for e, i in extra[:2]:
            if e <= 1:
                continue
            syms = collections.Counter(res(r) for _, idx, r in win if idx == i).most_common(4)
            print("      " + threads[i][1][:24] + ": " + ", ".join(f"{s} {v}" for s, v in syms))

    print("\n== sampler")
    print(f"  rate {rate} Hz, ticks {meta['ticks']} (late {meta['late']}), samples {meta['samples']} "
          f"(lost {meta['samples_lost']}, failed {meta['samples_failed']}), states lost {meta['states_lost']}")
    secs = (int(meta["qpc_end"]) - int(meta["qpc_begin"])) / hz
    print(f"  own CPU {float(meta['sampler_cpu_ms']):.0f} ms over {secs:.1f} s = "
          f"{float(meta['sampler_cpu_ms']) / secs / 10 if secs else 0:.1f}% of one core")


if __name__ == "__main__":
    sys.exit(main())
