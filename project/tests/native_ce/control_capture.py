"""Offline by default. Separate coordinator gate for the level40 image probe."""
import argparse
import hashlib
from pathlib import Path
import re
import shutil
import tempfile


def check_helpers():
    for name, pin in (
        ("capture.py", "991FC03DCBF2BF5100B456AE2E2D876C3A348863E1014AB1213A0DFD25BF2757"),
        ("desktop.py", "34EA3E962AE346C3FD444DB9F680D4FABC0D0944CE59E13FB795404C4445F2F8"),
    ):
        path = Path(__file__).resolve().with_name(name)
        if hashlib.sha256(path.read_bytes()).hexdigest().upper() != pin:
            raise RuntimeError(f"Changed isolation dependency: {name}")


check_helpers()
import capture as gate

BUILD = gate.ROOT / "control-images"
HOST = r"build_game\ResistanceFoMGame.exe"
INPUTS = {
    **gate.INPUTS,
    HOST: (BUILD / "r1_native_ce_game.exe", "5CF04AB89FD92DBA1DB9D4C0E9E0B9AEC5095DBC696F3DA5862F1E59DD5C1E4F"),
    "game.map": (BUILD / "game.map", "E21CE862B2CFF3974A7DF915219A1C8987A047C689A16221B70BE2B862ADB0CB"),
}
REVIEW = (HOST, "game.map", r"game\game.elf", r"tools\bench_level.ps1")


def preflight(stage=None):
    check_helpers()
    for module in (gate, gate.desktop):
        if Path(module.__file__).resolve().parent != Path(__file__).resolve().parent:
            raise RuntimeError("Unexpected isolation module path")
    for name, (source, expected) in INPUTS.items():
        if gate.digest(stage / name if stage else source).upper() != expected:
            raise RuntimeError(f"SHA256 mismatch: {name}")
    if not (gate.VFS / r"PS3_GAME\USRDIR\packed\levels\level40").is_dir():
        raise RuntimeError("Level 40 unavailable")
    if stage and (any((stage / "logs").glob("control*")) or (stage / "logs" / "run.log").exists()):
        raise RuntimeError("Stale image evidence")
    gate.verify_saves(gate.ORIGINAL)


def verify_images(stage):
    logs = stage / "logs"
    paths = [logs / f"control-{n}.ppm" for n in range(1, 4)]
    if set(logs.glob("control*")) != set(paths):
        raise RuntimeError("Missing or unfinished image request")
    log = (logs / "run.log").read_bytes()
    start = log.find(b"[control]")
    if start < 0 or not all(marker in log[:start] for marker in (
        b"[native-ce] isolated desktop verified, PS3_MUTE set",
        b"[RSX vulkan] headless", b"[rfx] level: level40",
    )):
        raise RuntimeError("Missing pre-control startup evidence")
    events = re.findall(rb"\[control\][^\r\n]*", log)
    if len(events) != 6:
        raise RuntimeError("Incomplete control log")
    owner = size = None
    previous = None
    hashes = []
    for n, path in enumerate(paths, 1):
        request, saved = events[2*n-2:2*n]
        a = re.fullmatch(rb"\[control\] request %d player=([0-9a-f]{8}) ticks=(\d+) t=(\d+)" % n, request)
        b = re.fullmatch(rb"\[control\] saved %d player=([0-9a-f]{8}) t=(\d+)" % n, saved)
        if (not a or not b or not int(a[1], 16) or a[1] != b[1] or owner not in (None, a[1])
                or int(a[2]) < 10 or int(b[2]) < int(a[3])
                or (previous is not None and int(a[3]) - previous < 500)):
            raise RuntimeError(f"Invalid control sequence for image {n}")
        owner, previous = a[1], int(b[2])
        if path.is_symlink() or not path.is_file():
            raise RuntimeError("Unexpected image path")
        with path.open("rb") as stream:
            header = re.fullmatch(rb"P6\n(\d+) (\d+)\n255\n",
                                  b"".join(stream.readline(32) for _ in range(3)))
            if not header:
                raise RuntimeError(f"Invalid PPM header: {path}")
            w, h = map(int, header.groups())
            if (not 1 <= w <= 16384 or not 1 <= h <= 16384 or size not in (None, (w, h))
                    or path.stat().st_size != stream.tell() + 3*w*h):
                raise RuntimeError(f"Invalid PPM dimensions or length: {path}")
            size = w, h
            pixel = stream.read(3)
            if all(chunk == pixel * (len(chunk) // 3) for chunk in iter(lambda: stream.read(49152), b"")):
                raise RuntimeError(f"Flat image: {path}")
        hashes.append(gate.digest(path))
    print(f"Control proxy: {owner.decode()}, {size}, {len(set(hashes))} distinct images", *hashes)


def capture_images(approved):
    if [s.upper() for s in approved] != [INPUTS[name][1] for name in REVIEW]:
        raise RuntimeError("Expected reviewed image host/map/ELF/harness hashes")
    with gate.exclusive_slot():
        preflight()
        stage = Path(tempfile.mkdtemp(prefix="ce-control-", dir=gate.ROOT))
        print(f"Private image capture: {stage}", flush=True)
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
            gate.run_harness(stage)
            verify_images(stage)
            gate.verify_capture(stage)
        finally:
            try:
                gate.verify_saves(backup)
                if saves.exists():
                    saves.rename(stage / "saves-after-run")
                shutil.copytree(backup, saves)
                gate.verify_saves(saves)
            finally:
                gate.verify_saves(gate.ORIGINAL)
                print("Original saves unchanged: 75/75")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture-images", nargs=4, metavar=("HOST", "MAP", "ELF", "HARNESS"))
    args = parser.parse_args()
    if args.capture_images is None:
        preflight()
        print("Image preflight passed. No launch.")
    else:
        capture_images(args.capture_images)
