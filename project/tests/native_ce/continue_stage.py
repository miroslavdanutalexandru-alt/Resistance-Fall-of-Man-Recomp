"""Offline only. Prepare a save-only Continue stage; never create a handoff or start a process."""
import argparse
from pathlib import Path
import re
import shutil
import struct
import tempfile

import response
from response import gate, regular, require


PROFILE = Path(r"dev_hdd0\home\00000001\savedata\BCUS98107_PROFILE\PROFILE.SAV")


def records(blob):
    require(len(blob) == 0x3388 and blob[:4] == b"IGSD", "Invalid R1 profile")
    # PPU 2B233C/2B2388 select campaign; 2741CC/2741FC read level/checkpoint.
    return tuple(struct.unpack_from(">II", blob, 0x10 + 0xc90 + arm * 0x1178 + 0x4f8)
                 for arm in range(2))


def transition(before, after):
    changes = [(i, old, new) for i, (old, new) in enumerate(zip(records(before), records(after)))
               if old != new]
    require(len(changes) == 1, "Expected exactly one changed campaign checkpoint")
    arm, old, new = changes[0]
    # A forced level40/cp2 start or a profile-only write is not progression.
    require(new[0] == 40 and 2 < new[1] < 255 and (old[0] != 40 or old[1] < new[1]),
            "No later level40 checkpoint")
    return arm, old, new


def manifest(root):
    require(root.is_dir() and root.resolve() == root, "Redirected save root")
    files = {}
    for path in root.rglob("*"):
        require(path.resolve() == path and not path.is_junction() and not path.is_symlink(),
                "Linked save entry")
        if path.is_dir():
            continue
        require(regular(path) and path.stat().st_nlink == 1, "Nonprivate save entry")
        files[path.relative_to(root)] = gate.digest(path)
    require(PROFILE in files, "Missing active profile")
    return files


def operation(stage, action):
    path = stage / "logs" / "run_out.log"
    require(regular(path) and path.resolve() == path, "Missing or redirected save log")
    lines = path.read_text(errors="replace").splitlines()
    folder = f"[saves] folder: {stage / 'saves' / PROFILE.parent.parent}"
    require([s for s in lines if s.startswith("[saves] folder:")] == [folder], "Wrong save root")
    events = [s for s in lines[lines.index(folder)+1:] if s.startswith("[cellSaveData]")]
    start = f"[cellSaveData] {action} dir='BCUS98107_PROFILE' (new=0)"
    end = f"[cellSaveData] {action} complete for 'BCUS98107_PROFILE'"
    op = int(action == "SAVE")
    data = f"[cellSaveData] file op={op} type=0 name='PROFILE.SAV' off=0 size=13192 buf=13192 -> 13192"
    transactions = [s for s in events if s in (start, end) or
                    (s.startswith(f"[cellSaveData] file op={op} ") and "name='PROFILE.SAV'" in s)]
    require(transactions and transactions == [start, data, end] * transactions.count(start),
            "Incomplete profile transaction")
    if not op:
        require(not any("SAVE dir=" in s or "file op=1 " in s for s in events[:events.index(end)]),
                "Write before profile load")


def candidate(stage):
    require(stage.parent == gate.ROOT and stage.resolve() == stage and
            stage.name.startswith("ce-response-script-"), "Expected private script stage")
    response.preflight(stage)
    gate.verify_capture(stage)
    for name in ("backup", "saves"):
        gate.verify_saves(stage / name)
    log = (stage / "logs" / "run.log").read_text(errors="replace")
    require(re.search(r'(?m)^\[ppu\] argv\[2\] @0x\w+ = "-checkpoint"\n'
                      r'\[ppu\] argv\[3\] @0x\w+ = "2"$', log), "Wrong source checkpoint")
    operation(stage, "SAVE")
    saved = stage / "saves-after-run"
    files = manifest(saved)
    require(files.keys() == manifest(stage / "backup").keys(), "Changed save tree layout")
    change = transition((stage / "backup" / PROFILE).read_bytes(), (saved / PROFILE).read_bytes())
    return saved, files, change


def prepare(stage):
    saved, files, change = candidate(stage)
    dest = Path(tempfile.mkdtemp(prefix="ce-continue-", dir=gate.ROOT))
    try:
        shutil.copytree(saved, dest / "saves", symlinks=True)
        require(manifest(dest / "saves") == files == manifest(saved), "Save clone mismatch")
        (dest / "logs").mkdir()
        (dest / "source.txt").write_text(stage.name + "\n" + files[PROFILE] + "\n")
    finally:
        gate.verify_saves(gate.ORIGINAL)
    return dest, change


def verify(stage, dest):
    _, files, change = candidate(stage)
    require(dest.parent == gate.ROOT and dest.resolve() == dest and dest.name.startswith("ce-continue-"),
            "Expected private Continue stage")
    require(regular(dest / "source.txt") and (dest / "source.txt").read_text().splitlines()
            == [stage.name, files[PROFILE]] and manifest(dest / "saves") == files, "Reload tree mismatch")
    operation(dest, "LOAD")
    logs = dest / "logs"
    hand = logs / "exitspawn_data.bin"
    log = logs / "run.log"
    require(regular(hand) and regular(log) and not (logs / "exitspawn_level.bin").exists(),
            "Missing native handoff or forced level")
    block = hand.read_bytes()
    require(len(block) == 4096 and block[0x10] == 1 and
            struct.unpack_from(">I", block, 0x11)[0] == 0, "Not a profile-only Continue handoff")
    text = log.read_text(errors="replace")
    require("-checkpoint" not in text.lower() and "-level" not in text.lower() and
            "[ppu] exitspawn data: 4096 bytes" in text and "[rfx] level: level40" in text,
            "Missing level or forced start")
    gate.verify_saves(gate.ORIGINAL)
    return change


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("source", type=Path)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--prepare", action="store_true")
    action.add_argument("--verify", type=Path)
    args = parser.parse_args()
    if args.prepare:
        print("Save-only stage:", prepare(args.source))
    elif args.verify:
        print("Profile LOAD and handoff evidence:", verify(args.source, args.verify))
    else:
        print("Candidate campaign change:", candidate(args.source)[2])
    print("Neither gameplay transition nor restored player checkpoint proven. No launch.")
