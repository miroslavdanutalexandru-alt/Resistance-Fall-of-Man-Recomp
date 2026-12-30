"""Private, trace-free York CE-vs-CE comparison (one variable per 011001 series). No launch without --run.

  kick: SPU_POLL_KICK_WAKE=0 (0) vs default on (1), both on the R1_CE_SPU_FAST=ON executable.
  fast: R1_CE_SPU_FAST=OFF executable (0) vs ON (1), kick-wake on in both.
Executables are pinned snapshots under BASE/york-ce-ab-exe/<arm>. Same York stage, settings and checks as
york_ab.py (native 1080p, RFOM_BENCH 12 s settle + 30 s, saves verified before and after).
Not measured here: 6b47a35 (play.py's RSX_UPSCALE fit). It only acts with FSR=1, these runs pin FSR=0 and
RSX_SCALE=1.5 (the fit would give 1.5 -> 1.0, not settings.bat's 3 -> 1.5), and its effect is a fixed pixel count
(4x fewer scene pixels at 3 / 0.5) that play.py's own output shows offline. A CE FSR=1 timing pair waits for the V1
scene-alpha merge fix."""
import argparse
import csv
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

import capture
import desktop
import play
from profile_level40 import BASE, LOCK, verify_desktop
from york_ab import CE_STAGE, acquire, metrics, verify_render

STAGES = {"bundle": BASE / "user-play-11-phase-a-spu-york-admit",   # host-admit R1_PLAY_STAGE; others: york-pgo
          "census": BASE / "user-play-11-phase-a-spu-york-admit",
          "gcc": BASE / "user-play-11-phase-a-spu-york-admit",
          "njstats": BASE / "user-play-11-phase-a-spu-york-admit",
          "gcccap": BASE / "user-play-11-phase-a-spu-york-admit",
          "pinspin": BASE / "user-play-11-phase-a-spu-york-admit"}
SECONDS = {"gcc": 20}   # bench seconds per arm (default 30)

EXES = BASE / "york-ce-ab-exe"
PINS = {   # arm -> (r1_ce_play.exe, play.map) SHA256; both built from 98c9690 (fast1_pre/ = the older ON snapshot)
    "fast1": ("A377AE7315A8087BC505955450EEFE083A050FF07B58186F8BAD5E3A97A2E5FB",
              "7423DE64A9C9CFC93371FDA19482A7564D4C1969559B1E0DBBF02455C33EB7D4"),
    "fast0": ("DEC079355D7DC9017A66F8F3CD617503AE4A25ABB306D51C218466BFCEBEB2DE",
              "25A1374835FBDA55598C687CA494392766E38EC6EACEC0CB750A6197952614C1"),
    "bundle": ("47D85927D4821309B9508C16DC1D659C7BE1933E4599DCEB7B7DAB6FB98DA984",   # + RFOM_WAITSTAT + RFOM_LS_FILL host-admit
               "3B988B376133EF6FD8FB362924A0A9418879CE0757076457FD345815D6ED26A6"),
    "waits": (None, None),   # + RFOM_WAITSTAT kinds 2/3, GCM_FLIP_TRAILER, RFOM_REPORT_NOWAIT; pinned after the build
    "census": ("07E9F8A5E0F6029291C7CD4C6506F764EA018AAA148F7C6190823F3B6E045728",
               "4693A3B247ABE3F0AA3DCF241BDAA0054FF28507EDEFC3DB1F12FB684732CA2E"),  # + RFOM_PROFILE, RFOM_DRAWCENSUS, RFOM_NATIVE_SHADOW (993f2ab); pinned after the build
    "gcc": ("B933A982EABD5F874A8016FD1EA71EDE6A175F9C13DACB8E0EC8D55BFCC67A25",
            "75811ACF6127F287B8699F8D7671552476F171E49CC4A908180040FBF6DF46C2"),  # + igGeomCullClip 42C8/4410 bulk passes
    "njstats": ("D19F50B0ABC4DA3EC225C17B2253647E4827F99A308DEA916A8B1AB1CC524771",
                "9C078D3F5314E12FABAC050A16C4E92548955F2C5F0B645EE2E090691FC7306F"),  # + R1_NJ_STATS kernel / job time table in the bench summary
    "gcccap": ("636F5E40578C002D5BDF5EF8CF0DC09137C7B93450CF873642A52269A5461436", "BC89B5D2BAEF3F78CFB216D895FC000A2767B1866A0AD512BD10F32D3EBB6803"),   # + R1_GCC_CAP igGeomCullClip slot capture (split fixture input); pinned after the build
    "pinspin": ("16123A3B87A0A66E3E211EEEAA3EE43D1A8F9CB467C05EF927D84DC979AF67BF",
                "DA4AE375185C2A010D9568F7C2C203E25CBD0308B31692C6C71C3219FF9BF7C6"),  # + PS3_PINNED_SPIN (main.cpp g_lv2_usleep_hook)
}
_PRE = {"GCM_FLIP_TRAILER": "0", "RFOM_REPORT_NOWAIT": "0"}   # the waits as before both fixes
SERIES = {   # series -> {mode: (exe arm, extra env)}
    "kick": {"0": ("fast1", {"SPU_POLL_KICK_WAKE": "0"}), "1": ("fast1", {})},
    "fast": {"0": ("fast0", {}), "1": ("fast1", {})},
    "bucket": {"0": ("bundle", {"RFOM_NATIVE_BUCKETER": "0"}), "1": ("bundle", {"RFOM_NATIVE_BUCKETER": "1"})},
    # wait budget, both fixes off: RFOM_WAITSTAT kinds 0-3 in every run; 1 = also PPU_WAITPROF (usleep/HLE ms by site)
    "waits": {"0": ("waits", dict(_PRE)), "1": ("waits", dict(_PRE, PPU_WAITPROF="1"))},
    # flip-label trailer A/B (RFOM_REPORT_NOWAIT off in both)
    "trailer": {"0": ("waits", {"GCM_FLIP_TRAILER": "0", "RFOM_REPORT_NOWAIT": "0"}),
                "1": ("waits", {"RFOM_REPORT_NOWAIT": "0"})},
    # report no-wait A/B on top of the trailer
    "nowait": {"0": ("waits", {"RFOM_REPORT_NOWAIT": "0"}), "1": ("waits", {})},
    # SPU kick-wake (9613b19, the R2 WWS-wake pattern for R1) A/B on the waits build, all other fixes on
    "kickw": {"0": ("waits", {"SPU_POLL_KICK_WAKE": "0"}), "1": ("waits", {})},
    # diagnostic frame breakdown, not a speed test: run with --pattern 1
    "census": {"1": ("census", {"RFOM_PROFILE": "1", "RFOM_DRAWCENSUS": "1", "RFOM_NATIVE_SHADOW": "1",
                                "RFOM_GPU_TIMING": "1", "RFOM_WAITSTAT": "1"})},
    # igGeomCullClip loops (R1_NATIVE_JOBS bits 9/10) lifted vs native + bulk, everything else on
    "gcc": {"0": ("gcc", {"R1_NATIVE_JOBS": "107"}), "1": ("gcc", {})},
    # same, with R1_NJ_STATS (on under RFOM_BENCH): native vs lifted entries and igGeomCullClip job ms per arm
    "njstats": {"0": ("njstats", {"R1_NATIVE_JOBS": "107"}), "1": ("njstats", {"R1_NATIVE_JOBS": "707"})},
    # diagnostic frame profile, --pattern 01 (no speed claim): ms/frame buckets per arm -- PPU waits (waitstat),
    # thread CPU + samples (RFOM_PROFILE), GPU busy (gputime), RSX thread drain/draw/present/idle (fifo busy)
    "frameprof": {m: ("njstats", {"R1_NATIVE_JOBS": j, "RFOM_PROFILE": "1", "RFOM_GPU_TIMING": "1",
                                  "RFOM_WAITSTAT": "1", "PS3RECOMP_RSX_FIFO_BUSY": "1"})
                  for m, j in (("0", "107"), ("1", "707"))},
    # trace-free speed A/B of the same exe, --pattern 011001: waitstat and R1_NJ_STATS off
    "njclean": {m: ("njstats", {"R1_NATIVE_JOBS": j, "RFOM_WAITSTAT": "0", "R1_NJ_STATS": "0"})
                for m, j in (("0", "107"), ("1", "707"))},
    # trace-free speed A/B, --pattern 011001: SPU float ops at MXCSR round-to-zero + FTZ/DAZ (off / on)
    "rzab": {m: ("njstats", {"R1_NATIVE_JOBS": "107", "RFOM_WAITSTAT": "0", "R1_NJ_STATS": "0", "SPU_FLOAT_RZ": rz})
             for m, rz in (("0", "0"), ("1", "1"))},
    # njclean / frameprof again with SPU_FLOAT_RZ=1 (the new default; the pinned njstats exe still defaults to 0)
    "njrz": {m: ("njstats", {"R1_NATIVE_JOBS": j, "RFOM_WAITSTAT": "0", "R1_NJ_STATS": "0", "SPU_FLOAT_RZ": "1"})
             for m, j in (("0", "107"), ("1", "707"))},
    "frameprofrz": {m: ("njstats", {"R1_NATIVE_JOBS": j, "RFOM_PROFILE": "1", "RFOM_GPU_TIMING": "1",
                                    "RFOM_WAITSTAT": "1", "SPU_FLOAT_RZ": "1"})
                    for m, j in (("0", "107"), ("1", "707"))},
    # diagnostic, --pattern 1: R1_GCC_CAP slots of igGeomCullClip into stage\logs\gcc_cap.bin (gcc_split fixture input)
    "gcccap": {"1": ("gcccap", {"R1_GCC_CAP": "400"})},
    # trace-free speed A/B, --pattern 011001: sub-ms usleep on the pinned main thread spins instead of
    # SwitchToThread (which hands main's reserved core away: WrYieldExecution ready time on 707)
    "pinspin": {m: ("pinspin", {"R1_NATIVE_JOBS": "707", "RFOM_WAITSTAT": "0", "R1_NJ_STATS": "0",
                                "SPU_FLOAT_RZ": "1", "PS3_PINNED_SPIN": p})
                for m, p in (("0", "0"), ("1", "1"))},
    # diagnostic, --pattern 01: thread states (main ready% / wait reason 33) with the spin off / on
    "pinprof": {m: ("pinspin", {"R1_NATIVE_JOBS": "707", "RFOM_PROFILE": "1", "RFOM_WAITSTAT": "1",
                                "SPU_FLOAT_RZ": "1", "PS3_PINNED_SPIN": p})
                for m, p in (("0", "0"), ("1", "1"))},
    # trace-free speed A/B, --pattern 011001: RSX frame-clock idle busy spin (1, ~11.6 ms/f on CPU4) vs the
    # existing park (4: spin 150 us, then kick event / 100 us high-res timer; SPU put stores kick it too)
    "rsxpark": {m: ("pinspin", dict({"R1_NATIVE_JOBS": "707", "RFOM_WAITSTAT": "0", "R1_NJ_STATS": "0",
                                     "SPU_FLOAT_RZ": "1", "PS3_PINNED_SPIN": "0", "RSX_SPINWAIT": s}, **k))
                for m, s, k in (("0", "1", {}), ("1", "4", {"PS3RECOMP_GCM_SPU_PUT_KICK": "1"}))},
}


def inputs(arm):
    exe_pin, map_pin = PINS[arm]
    files = {k: v for k, v in capture.INPUTS.items() if k in (play.ELF, play.HAND) or k.endswith(".dll")}
    files[play.HOST] = EXES / arm / "r1_ce_play.exe", exe_pin
    files["play.map"] = EXES / arm / "play.map", map_pin
    files[play.EBOOT] = capture.PORT / play.EBOOT, play.MENU_REVIEW[2]
    for source, pin in files.values():
        if not pin or capture.digest(source).upper() != pin:
            raise RuntimeError(f"Unexpected York input: {source}")
    return files


def sample(arm, extra, out):
    files = inputs(arm)
    if shutil.disk_usage(BASE).free < 768 * 1024**2:
        raise RuntimeError("Insufficient space for an isolated York stage")
    capture.verify_saves(capture.ORIGINAL)
    prepared = out / "prepared"
    play.stage_files(files, prepared)
    capture.verify_saves(prepared / "saves")
    stage_dir = STAGES.get(arm, CE_STAGE)
    if stage_dir.exists():
        raise RuntimeError(f"Stage in use: {stage_dir}")
    env = play.environment(stage=stage_dir, menu=True)
    env = {k: v for k, v in env.items() if not k.upper().startswith("CE_") and k != "SPU_POLL_KICK_WAKE"}
    secs = SECONDS.get(arm, 30)
    env.update(RSX_BACKEND="vulkan", RSX_START_BACKGROUND="1", RSX_CLAIM_FOREGROUND="0", RSX_FOCUS_PAUSE="0",
               PS3_VERBOSE="0", R2_BACKGROUND="mute", PS3_MUTE="1", PORT_VOLUME="0", RFOM_BENCH="1",
               RSX_RES_SCALE="1.5", RSX_SCALE="1.5", RSX_VSYNC="1", FSR="0",
               RFOM_BENCH_SETTLE="12", RFOM_BENCH_SECONDS=str(secs), RFOM_SKIP_INTRO="0", R1_CE_AB_ARM=arm, **extra)
    with acquire() as lock:
        owned = False
        try:
            lock.write(f"R1 York CE A/B {os.getpid()}")
            lock.flush()
            with capture.exclusive_slot():
                capture.verify_saves(capture.ORIGINAL)
                prepared.rename(stage_dir)
                owned = True
                desktop.run_isolated([sys.executable, "-B", Path(__file__).resolve(), "--worker", str(out)],
                                     cwd=stage_dir, env=env, timeout=210)
        finally:
            lock.close()
            LOCK.unlink()
            capture.verify_saves(capture.ORIGINAL)
            if owned:
                stage_dir.rename(out / "stage")
    stage = out / "stage"
    verify_render(out / "run.log", True)
    bench = stage / "logs" / "bench"
    with (bench / "bench_history.csv").open() as stream:
        row, = csv.DictReader(stream)
    if "level20" not in row["level"] or abs(float(row["seconds"]) - secs) > 1:
        raise RuntimeError(f"Unexpected scene or duration: {row}")
    frames, = bench.glob("RFOM_bench_*.csv")
    shutil.copyfile(frames, out / "frames.csv")
    with frames.open() as stream:
        times = [float(r["frame_ms"]) for r in csv.DictReader(stream)]
    if len(times) != int(row["frames"]) or abs(sum(times) - 1000 * secs) > 1000:
        raise RuntimeError("Incomplete York sample")
    for name, (_, expected) in files.items():
        path = stage / name
        play.check_path(path)
        if capture.digest(path).upper() == expected:
            path.unlink()
    return row["level"], metrics(times)


def run(series, pattern="011001", warmup=False):
    batch = BASE / f"york-{time.time_ns()}"
    batch.mkdir()
    print(batch, flush=True)
    with (batch / "summary.csv").open("x", newline="") as summary:
        writer = csv.writer(summary)
        writer.writerow(["series", "run", "mode", "arm", "level", "avg_fps", "low1_fps", "p99_ms", "pct_over_16_67"])
        for name in series:
            level = None
            # --warmup: one discarded run first (York speeds up within and across the first runs)
            for i, mode in enumerate(pattern[0] * warmup + pattern, -warmup):
                arm, extra = SERIES[name][mode]
                out = batch / f"{name}-{i}-{mode}-CE"
                out.mkdir()
                scene, values = sample(arm, extra, out)
                if i < 0:
                    print(out.name, "warm-up, discarded", tuple(round(v, 3) for v in values), flush=True)
                    continue
                if level is not None and scene != level:
                    raise RuntimeError(f"Different York settings: {level} vs {scene}")
                level = scene
                writer.writerow([name, i, mode, arm, scene, *(f"{v:.3f}" for v in values)])
                summary.flush()
                print(out.name, arm, extra or "", tuple(round(v, 3) for v in values), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(allow_abbrev=False)
    parser.add_argument("--series", nargs="+", choices=sorted(SERIES), default=["kick", "fast"])
    parser.add_argument("--pattern", default="011001")
    parser.add_argument("--warmup", action="store_true", help="one discarded run of the first mode first")
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--run", action="store_true")
    group.add_argument("--worker", type=Path)
    args = parser.parse_args()
    if args.worker:
        out = args.worker
        stage_dir = STAGES.get(os.environ["R1_CE_AB_ARM"], CE_STAGE)
        verify_desktop(stage_dir)
        if out.parent.parent != BASE or not out.parent.name.startswith("york-") or not out.name.endswith("-CE"):
            raise RuntimeError("Expected private York output")
        exe = stage_dir / play.HOST
        if capture.digest(exe).upper() != PINS[os.environ["R1_CE_AB_ARM"]][0]:
            raise RuntimeError("Unexpected York executable")
        del os.environ["R1_CE_DESKTOP"]
        with (out / "run.log").open("xb") as log:
            host = subprocess.Popen([exe, "--york"], creationflags=subprocess.CREATE_NO_WINDOW,
                                    stdout=log, stderr=subprocess.STDOUT)
            if host.wait(timeout=200):
                raise SystemExit(host.returncode)
    else:
        for name in args.series:
            if set(args.pattern) - set(SERIES[name]):
                raise SystemExit(f"Pattern {args.pattern} has modes not in series {name}")
            for arm, _ in SERIES[name].values():
                inputs(arm)
        capture.verify_saves(capture.ORIGINAL)
        print("Inputs verified. No launch." if not args.run else "Launching York CE A/B.", flush=True)
        if args.run:
            run(args.series, args.pattern, args.warmup)
