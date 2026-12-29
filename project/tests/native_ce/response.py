"""Private paired control experiment. Default: preflight only, never launch."""
import argparse
import csv
import math
import os
from pathlib import Path
import re
import shutil
import tempfile

import control_capture as images
from control_capture import gate
from pass_gate import require, regular


BUILD = gate.ROOT / "response-host-01"
INPUTS = {
    **gate.INPUTS,
    images.HOST: (BUILD / "r1_native_ce_game.exe", "5D61AB334B93585AC7FF7C74C8FFFDF0FAA941FA2FCD1C5E177E19C36ABA6EAC"),
    "game.map": (BUILD / "game.map", "C1D71095DFC3B7EC7BB3C8D13570DF5C05FCD158E0A730E1A054E2C4A94478CE"),
}
MODES = ("neutral", "script")


def preflight(stage=None):
    images.check_helpers()
    flags = (BUILD / "CMakeCache.txt").read_text().splitlines()
    for key in ("RESPONSE", "IMMEDIATE", "D24_ROUND", "PASS_TRACE", "CONTROL_IMAGES", "CONSTANT_BARRIER"):
        value = "ON" if key in ("RESPONSE", "IMMEDIATE", "D24_ROUND") else "OFF"
        require(f"R1_CE_{key}:BOOL={value}" in flags, f"Unexpected {key}")
    for name, (source, pin) in INPUTS.items():
        path = stage / name if stage else source
        expected = Path(r"D:\Games\ResistancePort\game\game.elf") if not stage and name == r"game\game.elf" else path
        require(regular(path) and path.resolve() == expected and gate.digest(path).upper() == pin,
                f"Unverified response input: {name}")
    require((gate.VFS / r"PS3_GAME\USRDIR\packed\levels\level40").is_dir(), "Missing level40")
    gate.verify_saves(gate.ORIGINAL)


def samples(text, mode):
    rows = csv.reader(text.splitlines())
    require(mode in MODES and next(rows, None) == [mode], "Wrong input arm")
    states = []
    owner = previous = None
    for i, row in enumerate(rows):
        require(i <= 240 and len(row) == 10, "Unexpected response record")
        index, tick, player, count, rx, ly = map(int, row[:6])
        require(index == i and tick > 0 and player > 0 and owner in (None, player)
                and (not i or 0 < tick - previous <= 200), "Broken player timeline")
        owner, previous = player, tick
        expected = (128, 128)
        if mode == "script":
            if 31 <= i <= 60:
                expected = (224, 128)
            elif 91 <= i <= 120:
                expected = (32, 128)
            elif 151 <= i <= 210:
                expected = (128, 16)
        require((0 < count <= 256 and (rx, ly) == expected) if i else (count, rx, ly) == (0, 0, 0),
                f"Missing or incorrect guest delivery at {i}")
        state = tuple(map(float, row[6:]))
        require(all(math.isfinite(v) for v in state) and abs(state[0]) < 1000, "Invalid player state")
        if states:
            require(math.dist(states[-1][1:], state[1:]) < 1 and
                    abs(math.remainder(state[0] - states[-1][0], math.tau)) < .35, "Player discontinuity")
        states.append(state)
    require(len(states) == 241, "Incomplete response")
    return states


def compare(neutral, script):
    def turn(a, b):
        return math.remainder(b[0] - a[0], math.tau)

    def quiet(rows, end):
        return all(abs(turn(rows[0], row)) < .04 and math.dist(rows[0][1:], row[1:]) < .15
                   for row in rows[:end + 1])

    require(quiet(neutral, 240) and quiet(script, 30) and
            quiet([neutral[0], script[0]], 1), "Unmatched start or unstable neutral state")
    turns = []
    for start in (30, 90):
        steps = [turn(script[i], script[i+1]) for i in range(start, start+30)]
        angle = sum(steps)
        require(abs(angle) > .12 and sum(s * angle > 0 for s in steps) >= 12 and
                sum(map(abs, steps)) < abs(angle) * 1.25, "No sustained stick response")
        turns.append(angle)
        rest = script[start+40:start+61]
        require(all(abs(turn(rest[0], row)) < .04 for row in rest), "Turn continued after release")
    require(turns[0] * turns[1] < 0, "Yaw did not reverse")
    require(all(math.dist(script[0][1:], row[1:]) < .15 for row in script[:151]),
            "Motion before walk input")
    yaw, x, _, z = script[150]
    along = [(row[1]-x)*math.sin(yaw) + (row[3]-z)*math.cos(yaw) for row in script[150:]]
    require(along[60] > .5 and sum(b-a > .001 for a, b in zip(along[:60], along[1:61])) >= 20
            and min(along[75:]) > .5 and all(math.dist(script[225][1:], row[1:]) < .15
                                           for row in script[225:]), "No sustained forward movement and stop")
    return turns, along[60]


def verify(stage, mode):
    require(stage.parent == gate.ROOT and stage.resolve() == stage and
            stage.name.startswith(f"ce-response-{mode}-"), "Unexpected response stage")
    preflight(stage)
    for folder in ("backup", "saves"):
        gate.verify_saves(stage / folder)
    logs = stage / "logs"
    require(logs.resolve() == logs and regular(logs / "response.csv") and regular(logs / "run.log"),
            "Missing or redirected evidence")
    gate.verify_capture(stage)
    log = (logs / "run.log").read_text(errors="replace")
    require(re.search(r'(?m)^\[ppu\] argv\[2\] @0x\w+ = "-checkpoint"\n'
                      r'\[ppu\] argv\[3\] @0x\w+ = "2"$', log) and
            0 <= log.find("[rfx] benchmark: measuring for 20 s") < log.find("[rfx] benchmark (scripted):")
            and "still running, measuring anyway" not in log, "Wrong checkpoint or incomplete run")
    return samples((logs / "response.csv").read_text(), mode)


def run(stage, mode):
    require(mode in MODES, "Wrong input arm")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(
        ("PS3", "RFOM_", "RSX_", "PORT_", "CHILD_", "FREEZE_RELAUNCH", "PAD_", "R1_", "KBM_"))}
    env.update(R1_VFS=str(gate.VFS), R1_RESPONSE=mode)
    command = r"""
    $ErrorActionPreference = 'Stop'
    & .\tools\bench_level.ps1 -Level 40 -Checkpoint 2 -Settle 3 -Seconds 20 -TimeoutSec 110 -Env @{
        PS3_VFS_ROOT=$env:R1_VFS; RFOM_SAVE_DIR="$pwd\saves"; PS3_MUTE='1'; PORT_VOLUME='0'
        RSX_START_BACKGROUND='1'; RSX_CLAIM_FOREGROUND='0'; RSX_DISPLAY='windowed'; RSX_FOCUS_PAUSE='0'
        RFOM_DISCORD='0'; FREEZE_RELAUNCH=''; RFOM_BENCH_SHOTS='off'; PS3RECOMP_VULKAN_HEADLESS='1'
        RSX_BACKEND='vulkan'; PS3RECOMP_SPIRV_CACHE="$pwd\cache"; PS3RECOMP_GUEST_DIR="$pwd\cache"
        PS3RECOMP_GUEST_LIST='1'; PS3RECOMP_PSO_LIST='1'; RSX_ASYNC_SHADERS='1'
        RSX_ASYNC_OPAQUE_WAIT='1'; RSX_PIPE_LOG='1'
    }
    exit $LASTEXITCODE
    """
    shell = Path(os.environ["SystemRoot"]) / r"System32\WindowsPowerShell\v1.0\powershell.exe"
    gate.desktop.run_isolated([shell, "-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden",
                               "-Command", command], cwd=stage, env=env)


def arm(mode):
    preflight()
    stage = Path(tempfile.mkdtemp(prefix=f"ce-response-{mode}-", dir=gate.ROOT))
    print(mode, stage, flush=True)
    for name, (source, _) in INPUTS.items():
        (stage / name).parent.mkdir(exist_ok=True)
        shutil.copyfile(source, stage / name)
    (stage / "cache").mkdir()
    backup, saves = stage / "backup", stage / "saves"
    shutil.copytree(gate.ORIGINAL, backup)
    gate.verify_saves(backup)
    shutil.copytree(backup, saves)
    gate.verify_saves(saves)
    preflight(stage)
    try:
        run(stage, mode)
    finally:
        try:
            gate.verify_saves(backup)
            if saves.exists():
                saves.rename(stage / "saves-after-run")
            shutil.copytree(backup, saves)
            gate.verify_saves(saves)
        finally:
            gate.verify_saves(gate.ORIGINAL)
    return verify(stage, mode)


def capture_pair(approved):
    require([v.upper() for v in approved] == [INPUTS[n][1] for n in images.REVIEW],
            "Expected reviewed response host/map/ELF/harness hashes")
    with gate.exclusive_slot():
        return compare(*(arm(mode) for mode in MODES))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--capture-pair", nargs=4, metavar=("HOST", "MAP", "ELF", "HARNESS"))
    action.add_argument("--verify-pair", type=Path, nargs=2, metavar=("NEUTRAL", "SCRIPT"))
    args = parser.parse_args()
    if not args.capture_pair and not args.verify_pair:
        preflight()
        print("Response preflight passed. No launch.")
    else:
        turns, distance = (capture_pair(args.capture_pair) if args.capture_pair else
                           compare(*(verify(p, m) for p, m in zip(args.verify_pair, MODES))))
        print(f"Yaw changes (rad): {turns}; forward displacement: {distance:.3f} m. Not mission parity.")
