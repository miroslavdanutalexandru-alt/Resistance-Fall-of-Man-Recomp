"""Run the reviewed CE Level 40 checkpoint under the isolated desktop harness."""
from pathlib import Path
import ctypes
import argparse
import os
import subprocess
import sys
import time
import traceback

import psutil

import capture
import desktop
import play


BASE = capture.ROOT / "phase-b-session"
LOCK = capture.ROOT.parent / "audit" / "RUN.lock"


def stage_path(training):
    return BASE / ("user-play-11-phase-a-spu-training" if training else "user-play-11-phase-a-spu")


def verify_desktop(stage):
    name = ctypes.create_unicode_buffer(128)
    needed = ctypes.c_ulong()
    user = ctypes.windll.user32
    user.GetThreadDesktop.restype = ctypes.c_void_p
    desk = user.GetThreadDesktop(ctypes.windll.kernel32.GetCurrentThreadId())
    if (not user.GetUserObjectInformationW(ctypes.c_void_p(desk), 2, name, ctypes.sizeof(name),
                                           ctypes.byref(needed)) or not name.value.startswith("R1CE_")
            or name.value != os.environ.get("R1_CE_DESKTOP") or Path.cwd() != stage):
        raise RuntimeError("Expected isolated job")


def worker(out, training=False):
    stage = stage_path(training)
    verify_desktop(stage)
    user = ctypes.windll.user32
    env = play.environment(stage=stage, menu=True)
    if training:
        env = {k: v for k, v in env.items() if not k.upper().startswith("CE_")}
        env["LLVM_PROFILE_FILE"] = str(out / "level40-%p.profraw")
    env.update(RSX_START_BACKGROUND="1", RSX_CLAIM_FOREGROUND="0", RSX_FOCUS_PAUSE="0",
               R2_BACKGROUND="mute", PS3_MUTE="1", PORT_VOLUME="0", PS3_VERBOSE="0", RFOM_SKIP_INTRO="0",
               PS3RECOMP_PSO_WAIT="1", R1_CE_LEVEL40_PROFILE="1")
    log = out / "level40.log"
    with log.open("xb") as stream:
        host = subprocess.Popen([stage / play.HOST, "--profile-level40"], env=env,
                                creationflags=subprocess.CREATE_NO_WINDOW,
                                stdout=stream, stderr=subprocess.STDOUT)
        owner = psutil.Process(host.pid)
        deadline = time.monotonic() + 155
        try:
            with log.open(errors="replace") as reader:
                loaded = playing = False
                intervals = 0
                while time.monotonic() < deadline and host.poll() is None:
                    line = reader.readline()
                    if not line:
                        time.sleep(.1)
                        continue
                    if "[level40] player active" in line:
                        playing = True
                    if "[rfx] level: level40" in line:
                        loaded = True
                    if training:
                        if "[level40] profile dump rc=" in line:
                            if not (loaded and playing and line.rstrip().endswith("rc=0")):
                                raise RuntimeError("Invalid Level 40 training dump")
                            break
                        continue
                    if loaded and playing and "[frametime]" in line:
                        intervals += 1
                        if intervals == 2:
                            break
                else:
                    raise RuntimeError("Level 40 exited or timed out before collection")
            children = [p for p in owner.children() if p.name().lower() == "r1_ce_play.exe"
                        and Path(p.exe()).samefile(stage / play.HOST)]
            if len(children) != 1:
                raise RuntimeError("Expected a single level child")
            child = children[0]
            if training:
                raw = out / f"level40-{child.pid}.profraw"
                reader = Path(r"C:\Program Files\LLVM\bin\llvm-profdata.exe")
                merged = out / "level40.profdata"
                subprocess.run([reader, "merge", raw, "-o", merged], check=True, timeout=20)
                report = subprocess.check_output([reader, "show", merged], text=True, timeout=10)
                if not any(row.startswith("Maximum function count: ") and int(row.split()[-1]) > 0
                           for row in report.splitlines()):
                    raise RuntimeError("Empty SPU training profile")
                (out / "profile.txt").write_text(report)
                return
            with (out / "sample.log").open("x") as report:
                subprocess.run([sys.executable, "-B", capture.PORT / "tools" / "r1_level40_profile.py",
                                "--map", stage / "play.map", "--pid", str(child.pid),
                                "--seconds", "15", "--out", out / "sample"], check=True,
                               timeout=40, stdout=report, stderr=subprocess.STDOUT)
        finally:
            if host.poll() is None:
                for child in owner.children():
                    if not Path(child.exe()).samefile(stage / play.HOST):
                        continue

                    @ctypes.WINFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_ssize_t)
                    def close_window(hwnd, _):
                        pid = ctypes.c_ulong()
                        handle = ctypes.c_void_p(hwnd)
                        user.GetWindowThreadProcessId(handle, ctypes.byref(pid))
                        if pid.value == child.pid:
                            user.PostMessageW(handle, 0x10, 0, 0)
                        return 1

                    user.EnumWindows(close_window, 0)
                    try:
                        child.wait(5)
                    except psutil.TimeoutExpired:
                        child.terminate()
                host.wait(timeout=8)


def run(training=False):
    stage = stage_path(training)
    files = play.inputs(True, True, training=training)
    with LOCK.open("x") as lock:
        try:
            lock.write(f"R1 CE level40 {os.getpid()}")
            lock.flush()
            with capture.exclusive_slot():
                play.stage_files(files, stage)
                capture.verify_saves(stage / "saves")
                out = BASE / f"profile-{time.time_ns()}"
                out.mkdir()
                print(out, flush=True)
                args = ["--train"] if training else []
                desktop.run_isolated([sys.executable, "-B", Path(__file__).resolve(), *args, str(out)],
                                     cwd=stage, env=os.environ, timeout=215)
        finally:
            lock.close()
            LOCK.unlink()
            capture.verify_saves(capture.ORIGINAL)
            print("75/75 original saves unchanged")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(allow_abbrev=False)
    parser.add_argument("--train", action="store_true")
    parser.add_argument("destination", nargs="?", type=Path)
    options = parser.parse_args()
    if options.destination is None:
        run(options.train)
    else:
        destination = options.destination
        try:
            worker(destination, options.train)
        except Exception:
            with (destination / "worker-error.log").open("x") as report:
                traceback.print_exc(file=report)
            raise
