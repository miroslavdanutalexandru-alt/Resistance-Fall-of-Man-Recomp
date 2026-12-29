"""Guest-owned frontend Continue. Offline unless all reviewed capture pins are supplied."""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import tempfile
from threading import Event

import continue_stage as saves
import frontend_job
import parity_gate as parity
from response import gate, images, regular, require


BUILD = gate.ROOT / "frontend-host-01"
COPY = gate.ROOT / "ce-response-script-bel3ydjr" / "saves-after-run"
FRONT = r"build\ResistanceFoM.exe"
EBOOT = r"game\EBOOT.elf"
GAME = r"game\game.elf"
REVIEW = (FRONT, "frontend.map", EBOOT, images.HOST, "game.map", GAME)
INPUTS = {
    FRONT: (BUILD / "r1_native_ce_frontend.exe", "8AABC74AC378B40F381EA89736ABC57C8C06B0EFAFC6E182B91EDD9D139633D1"),
    "frontend.map": (BUILD / "game.map", "FD8DAE3BB6343A9361B9AED8C8A9F75F4DEF01BE588E983A25A3A02B622AC669"),
    EBOOT: (gate.PORT / EBOOT, "59F560D221ACB946F325627317E983D8B81A0DB721A9B25280D8FBD277776177"),
    **{k: v for k, v in parity.INPUTS.items() if k in REVIEW or k.endswith(".dll")},
    **{k.replace("build_game\\", "build\\"): v for k, v in parity.INPUTS.items() if k.endswith(".dll")},
}


def preflight(stage=None, *, inputs=None):
    images.check_helpers()
    helper = Path(__file__).resolve().with_name("frontend_job.py")
    require(Path(frontend_job.__file__).resolve() == helper and gate.digest(helper).upper() ==
            "4B65C3DF52E6C673F37FC78BF09622E420A498C95C22048D9B58FF1233F4E569",
            "Changed frontend job monitor")
    gate.verify_saves(gate.ORIGINAL)
    gate.verify_saves(COPY)
    require(COPY.resolve() == COPY and (gate.VFS / "PS3_GAME" / "USRDIR" / "game.psarc").is_file(),
            "Missing staged profile or VFS")
    if stage:
        require(stage.parent == gate.ROOT and stage.resolve() == stage and
                stage.name.startswith("ce-frontend-"), "Not an isolated frontend stage")
    for name, (source, pin) in (INPUTS if inputs is None else inputs).items():
        path = stage / name if stage else source
        expected = Path(r"D:\Games\ResistancePort") / name if not stage and name in (EBOOT, GAME) else path
        require(regular(path) and path.resolve() == expected and gate.digest(path).upper() == pin,
                f"Unverified frontend input: {name}")
    if stage:
        require(saves.manifest(stage / "backup") == saves.manifest(COPY), "Wrong profile snapshot")


def prepare(*, inputs=None):
    preflight(inputs=inputs)
    stage = Path(tempfile.mkdtemp(prefix="ce-frontend-", dir=gate.ROOT))
    for name, (source, _) in (INPUTS if inputs is None else inputs).items():
        (stage / name).parent.mkdir(exist_ok=True)
        shutil.copyfile(source, stage / name)
    for folder in ("logs", "cache"):
        (stage / folder).mkdir()
    shutil.copytree(COPY, stage / "backup", symlinks=True)
    shutil.copytree(stage / "backup", stage / "saves", symlinks=True)
    preflight(stage, inputs=inputs)
    require(saves.manifest(stage / "saves") == saves.manifest(COPY), "Incorrect staged saves")
    require(not any((stage / "logs").iterdir()) and not (stage / "build" / "ResistanceFoMGame.exe").exists(),
            "Unexpected handoff or sibling override")
    return stage


def invocation(stage):
    # Do not inherit CHILD_*, PS3_ARGV, PS3_EXITSPAWN_DATA, pad scripts or launcher settings.
    env = {k: v for k, v in os.environ.items() if k.upper() in {
        "SYSTEMROOT", "WINDIR", "TEMP", "TMP", "USERPROFILE", "LOCALAPPDATA", "APPDATA",
        "PROGRAMDATA", "PROGRAMFILES", "PROGRAMFILES(X86)", "NUMBER_OF_PROCESSORS"}}
    system = Path(os.environ["SystemRoot"]) / "System32"
    env.update(PATH=str(system), PS3_VFS_ROOT=str(gate.VFS), RFOM_SAVE_DIR=str(stage / "saves"),
               PS3_GAMEDATA_ROOT=str(stage / "saves"), PS3_MUTE="1", PORT_VOLUME="0",
               RSX_START_BACKGROUND="1", RSX_CLAIM_FOREGROUND="0", RSX_DISPLAY="windowed",
               RSX_FOCUS_PAUSE="0", RFOM_DISCORD="0", RFOM_SEAMLESS="0",
               PS3RECOMP_VULKAN_HEADLESS="1", RSX_BACKEND="vulkan",
               PS3RECOMP_SPIRV_CACHE=str(stage / "cache"), PS3RECOMP_GUEST_DIR=str(stage / "cache"),
               RSX_ASYNC_SHADERS="1", RSX_ASYNC_OPAQUE_WAIT="1", RFOM_FPS="60",
               RFOM_BENCH="1", RFOM_BENCH_SECONDS="20", RFOM_BENCH_SETTLE="3",
               RFOM_BENCH_QUIT="1", RFOM_BENCH_SHOTS="off")
    # The frontend forwards these file handles to game.self. The desktop job waits for both.
    return [system / "cmd.exe", "/d", "/c", r"build\ResistanceFoM.exe game\EBOOT.elf >logs\run_out.log 2>logs\run.log"], env


def check_exits(result):
    roles = {"shell", "frontend", "level"}
    require(isinstance(result, dict) and set(result) in (roles, roles | {"console"}) and
            all(isinstance(row, list) and len(row) == 2 and type(row[0]) is int and
                0 < row[0] <= 0xffffffff and type(row[1]) is int for row in result.values()) and
            len({row[0] for row in result.values()}) == len(result), "Missing or invalid process evidence")
    for role, (pid, code) in result.items():
        require(code == 0, f"{role} PID {pid} exited with code {code:#x}")


def handoff(stage, *, inputs=None):
    preflight(stage, inputs=inputs)
    gate.verify_saves(stage / "saves")
    logs = stage / "logs"
    require(logs.resolve() == logs and not (logs / "exitspawn_level.bin").exists() and
            all(regular(logs / name) for name in ("run.log", "run_out.log", "exitspawn_data.bin", "exits.json")),
            "Missing native logs or handoff")
    check_exits(json.loads((logs / "exits.json").read_text()))
    text = (logs / "run.log").read_text(errors="replace")
    out = (logs / "run_out.log").read_text(errors="replace")
    guard = "[native-ce] isolated desktop verified, PS3_MUTE set"
    require(text.count(guard) == 2 and text.count("[RSX vulkan] headless") == 2 and
            text.count("[exitspawn] path=") == 1 and not re.search(r"-(checkpoint|level)\b", text, re.I),
            "Missing isolation or unexpected boot arguments")
    front, child = text.split(guard)[1:]
    require("[rfx] benchmark mode (front end)" in front and
            re.search(r'(?im)^\[exitspawn\] path="[^"]*/game\.self"', front) and
            f"[exitspawn] started {stage / images.HOST}" in text and
            "[ppu] exitspawn data: 4096 bytes" in child and "[rfx] benchmark mode (level program)" in child,
            "Missing native frontend-to-level sequence")
    root = f"[saves] folder: {stage / 'saves'} (PS3_GAMEDATA_ROOT)"
    require([s for s in out.splitlines() if s.startswith("[saves] folder:")] == [root, root],
            "Unexpected save routing")
    load = out.split(root)[1]
    markers = ("[cellSaveData] LOAD dir='BCUS98107_PROFILE' (new=0)",
               "[cellSaveData] file op=0 type=0 name='PROFILE.SAV' off=0 size=13192 buf=13192 -> 13192",
               "[cellSaveData] LOAD complete for 'BCUS98107_PROFILE'")
    require(all(load.count(m) == 1 for m in markers) and load.index(markers[0]) <
            load.index(markers[1]) < load.index(markers[2]) and
            "[cellSaveData] SAVE dir=" not in load[:load.index(markers[2])], "Missing frontend profile read")
    data = (logs / "exitspawn_data.bin").read_bytes()
    require(len(data) == 4096 and data[16] == 1, "Guest did not request profile boot")
    levels = set(re.findall(r"(?m)^\[rfx\] level: level(\d+)\b", child))
    require(len(levels) == 1 and "[rfx] benchmark (scripted):" in child, "Missing level completion")
    return front, child, data, levels.pop()


def verify(stage):
    _, _, data, level = handoff(stage)
    print("Guest handoff level field:", int.from_bytes(data[17:21], "big"), "observed:", level,
          "saved records:", saves.records((stage / "backup" / saves.PROFILE).read_bytes()))
    print("Handoff evidence only; restored checkpoint and gameplay progression not established.")


def capture(pins, *, inputs=None, command=invocation, validate=verify):
    selected = INPUTS if inputs is None else inputs
    require([p.upper() for p in pins] == [selected[k][1] for k in REVIEW], "Expected reviewed frontend and level pins")
    with gate.exclusive_slot():
        stage = prepare(inputs=inputs)
        print(stage, flush=True)
        argv, env = command(stage)
        drained = Event()
        try:
            result = frontend_job.run(argv, stage, env, {stage / FRONT: "frontend", stage / images.HOST: "level"},
                                      drained)
            require(drained.is_set(), "Missing job drain confirmation")
            with (stage / "logs" / "exits.json").open("x") as stream:
                json.dump(result, stream)
            check_exits(result)
        finally:
            try:
                require(drained.is_set(), f"Job drain unconfirmed; staged saves quarantined at {stage}")
                gate.verify_saves(stage / "backup")
                (stage / "saves").rename(stage / "saves-after-run")
                shutil.copytree(stage / "backup", stage / "saves")
                gate.verify_saves(stage / "saves")
            finally:
                gate.verify_saves(gate.ORIGINAL)
                gate.verify_saves(COPY)
        validate(stage)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--prepare", action="store_true")
    action.add_argument("--verify", type=Path)
    action.add_argument("--capture", nargs=6, metavar=REVIEW)
    args = parser.parse_args()
    if args.capture:
        capture(args.capture)
    elif args.verify:
        verify(args.verify)
    elif args.prepare:
        print("Offline stage only:", prepare())
    else:
        preflight()
        print("Frontend preflight only. No launch.")
