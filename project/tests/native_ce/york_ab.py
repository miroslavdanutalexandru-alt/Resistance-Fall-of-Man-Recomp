"""Private, trace-free York comparison. No launch without --run."""
import argparse
import csv
import math
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time

import psutil

import capture
import desktop
import play
from profile_level40 import BASE, LOCK, verify_desktop


OLD = r"build_game\ResistanceFoMGame.exe"
OLD_PIN = "1EE9B606D4E8833BA9FBA788208423CAFDBCC5D2BF99CBBB3FB2CA308C8958C4"
CE_PIN = "B5E8C21C7A8880A9726C9657C85A8A4578B6BB4595224DBD577ED07BA3E791D4"
MAP_PIN = "57CB5FAE6A1F1D503331CFFB7A668501BA1B70B07D08D47F2DA8BB0173003818"
CE_STAGE = BASE / "user-play-11-phase-a-spu-york-pgo"


def acquire(profile=False):
    deadline = time.monotonic() + 600
    while True:
        if time.monotonic() >= deadline:
            raise TimeoutError("York launch conditions not met within ten minutes")
        if not profile and psutil.cpu_percent(interval=2) >= 30:
            continue
        if any((p.info["name"] or "").lower().startswith(("resistancefom", "resistance2", "resistance3", "r1_ce_", "r2_ce_", "r3_ce_"))
               for p in psutil.process_iter(["name"])):
            time.sleep(2)
            continue
        try:
            return LOCK.open("x")
        except FileExistsError:
            time.sleep(2)


def metrics(frames):
    if not frames or any(not math.isfinite(t) or t <= 0 for t in frames):
        raise ValueError("Invalid frame timings")
    times = sorted(frames)
    n = len(times)
    return (1000 / statistics.mean(times), 1000 / statistics.mean(times[-math.ceil(n / 100):]),
            times[math.ceil(.99 * n) - 1], 100 * sum(t > 16.67 for t in times) / n)


def verify_render(log, ce):
    marker = ("internal resolution x1.50 (1920x1080)" if ce else
              "output 1920x1080, guest frame 1280x720 rendered at 1920x1080")
    with log.open(errors="replace") as stream:
        if not any(marker in line for line in stream):
            raise RuntimeError(f"Unconfirmed native 1080p: {log}")


def inputs(ce):
    files = {k: v for k, v in capture.INPUTS.items()
             if k in (play.ELF, play.HAND) or k.endswith(".dll")}
    if ce:
        build = BASE / "host-fair-pgo"
        files[play.HOST] = build / "r1_ce_play.exe", CE_PIN
        files["play.map"] = build / "play.map", MAP_PIN
        files[play.EBOOT] = capture.PORT / play.EBOOT, play.MENU_REVIEW[2]
    else:
        files[OLD] = capture.VFS.parent / OLD, OLD_PIN
    for source, pin in files.values():
        if not pin or capture.digest(source).upper() != pin:
            raise RuntimeError(f"Unexpected York input: {source}")
    return files


def sample(ce, stage, out, profile=False):
    files = inputs(ce)
    if shutil.disk_usage(BASE).free < 768 * 1024**2:
        raise RuntimeError("Insufficient space for an isolated York stage")
    capture.verify_saves(capture.ORIGINAL)
    if not ce:
        source, pin = files.pop(OLD)
    prepared = out / "prepared"
    play.stage_files(files, prepared)
    if not ce:
        shutil.copyfile(source, prepared / OLD)
        if capture.digest(prepared / OLD).upper() != pin:
            raise RuntimeError("OLD copy mismatch")
    capture.verify_saves(prepared / "saves")
    env = play.environment(stage=stage, menu=ce)
    env = {k: v for k, v in env.items() if not k.upper().startswith("CE_")}
    env.update(RSX_BACKEND="vulkan" if ce else "d3d12", RSX_START_BACKGROUND="1",
               RSX_CLAIM_FOREGROUND="0", RSX_FOCUS_PAUSE="0", PS3_VERBOSE="0",
               R2_BACKGROUND="mute", PS3_MUTE="1", PORT_VOLUME="0", RFOM_BENCH="1",
               RSX_RES_SCALE="1.5", RSX_SCALE="1.5", RSX_VSYNC="1",
               RFOM_BENCH_SETTLE="12", RFOM_BENCH_SECONDS="30", RFOM_SKIP_INTRO="0")
    if not ce:
        env["PS3_ARGV"] = "-nomovies"
    with acquire(profile) as lock:
        owned = False
        try:
            lock.write(f"R1 York {os.getpid()}")
            lock.flush()
            with capture.exclusive_slot():
                capture.verify_saves(capture.ORIGINAL)
                prepared.rename(stage)
                owned = True
                worker = "--profile-worker" if profile else "--worker"
                desktop.run_isolated([sys.executable, "-B", Path(__file__).resolve(),
                                      worker, str(out)], cwd=stage, env=env, timeout=210)
        finally:
            lock.close()
            LOCK.unlink()
            capture.verify_saves(capture.ORIGINAL)
            if owned and ce:
                stage.rename(out / "stage")
    stage = out / "stage"
    verify_render(out / "run.log", ce)
    bench = stage / "logs" / "bench"
    with (bench / "bench_history.csv").open() as stream:
        row, = csv.DictReader(stream)
    if "level20" not in row["level"] or abs(float(row["seconds"]) - 30) > 1:
        raise RuntimeError(f"Unexpected scene or duration: {row}")
    frames, = bench.glob("RFOM_bench_*.csv")
    shutil.copyfile(frames, out / "frames.csv")
    with frames.open() as stream:
        times = [float(r["frame_ms"]) for r in csv.DictReader(stream)]
    if len(times) != int(row["frames"]) or abs(sum(times) - 30000) > 1000:
        raise RuntimeError("Incomplete York sample")
    if not ce:
        files[OLD] = source, pin
    for name, (_, expected) in files.items():
        path = stage / name
        play.check_path(path)
        if capture.digest(path).upper() == expected:
            path.unlink()
    return row["level"], metrics(times)


def run(profile=False):
    batch = BASE / f"york-{time.time_ns()}"
    batch.mkdir()
    print(batch, flush=True)
    level = None
    for i, mode in enumerate("01" if profile else "011001"):
        out = batch / f"{i}-{'CE' if mode == '1' else 'OLD'}"
        out.mkdir()
        stage = CE_STAGE if mode == "1" else out / "stage"
        scene, values = sample(mode == "1", stage, out, profile)
        if level is not None and scene != level:
            raise RuntimeError(f"Different York settings: {level} vs {scene}")
        level = scene
        print(out.name, scene, "profile only" if profile else tuple(round(v, 3) for v in values), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(allow_abbrev=False)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--run", action="store_true")
    group.add_argument("--profile", action="store_true")
    group.add_argument("--profile-worker", type=Path)
    group.add_argument("--worker", type=Path)
    args = parser.parse_args()
    if args.worker or args.profile_worker:
        out = args.worker or args.profile_worker
        ce = out.name.endswith("-CE")
        stage = CE_STAGE if ce else out / "stage"
        verify_desktop(stage)
        if out.parent.parent != BASE or not out.parent.name.startswith("york-"):
            raise RuntimeError("Expected private York output")
        exe, arg = (stage / play.HOST, "--york") if ce else (stage / OLD, stage / play.ELF)
        if capture.digest(exe).upper() != (CE_PIN if ce else OLD_PIN):
            raise RuntimeError("Unexpected York executable")
        del os.environ["R1_CE_DESKTOP"]
        with (out / "run.log").open("xb") as log:
            if args.profile_worker:
                from york_profile import record
                os.environ.update(SPU_INTERP_STATS="5", CE_SPU_WAIT_STATS="1", SPU_DMA_REPEAT_LOG="8")
            host = subprocess.Popen([exe, arg], creationflags=subprocess.CREATE_NO_WINDOW,
                                    stdout=log, stderr=subprocess.STDOUT)
            if args.profile_worker:
                record(host, exe, ce, out)
            if host.wait(timeout=200):
                raise SystemExit(host.returncode)
    else:
        inputs(False)
        inputs(True)
        capture.verify_saves(capture.ORIGINAL)
        if args.run or args.profile:
            run(args.profile)
