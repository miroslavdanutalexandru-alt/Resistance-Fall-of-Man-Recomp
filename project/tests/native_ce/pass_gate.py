"""Offline preflight and evidence validation only. Never starts a process."""
import argparse
import hashlib
from pathlib import Path
import re
import stat


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


HERE = Path(__file__).resolve().parent
require(hashlib.sha256((HERE / "control_capture.py").read_bytes()).hexdigest().upper() ==
        "179AC0F1938282B8DADD1AEC643F8D420CBE9AD14F479EDE2E7F1AEABBAAEC2C", "Changed image gate")
import control_capture as images

gate = images.gate
BUILD = gate.ROOT / "pass-host-04"
INPUTS = {
    **gate.INPUTS,
    images.HOST: (BUILD / "r1_native_ce_game.exe", "4CFB55919A5B7A183C872A84FB1788C9BC549CCABC4B92E04B081C430254CE09"),
    "game.map": (BUILD / "game.map", "A0602F8038984C717EAD84C3C9E11E47CDC87619804EFFE7782CD854B3D0A1D6"),
}
ARCHIVE_03 = gate.ROOT / "ce-control-u6w9bi1r"
PINS_03 = {
    images.HOST: "7AD5490F05C8E9027D286E281EDBD5504E115637910DED82CA1B0546F7B9EA14",
    "game.map": "26D2BAB4F007BE7239694618CAA907A2C27440318F20E797ECBFF8C12C571C19",
}
ARCHIVE = gate.ROOT / "ce-control-9e3nra5l"
ARCHIVE_PINS = {
    images.HOST: "120E7C4F1C3F02014BB112C488E7772C423762D21923C17820101D0A7A40B9E7",
    "game.map": "B459E82FD745E46A8CC70C483B4FCFCECBF6A53C1AB485619488F79B7818878F",
}
BLIT = ("nv3089", "dma", "pitch", "size", "scale", "clip", "owners", "cursor")
OUTCOMES = {"issued", "issued-fixed", "unclassified", "topology", "targets", "scissor",
            "noverts", "fetch", "rebuild", "empty", "pipeline", "pending", "not-ready",
            "no-packets", "skip-blend", "skip-fp", "dim-quad", "blank-post", "indices", "fp-buffer"}
WIDTHS = {9: 1, 10: 1, 16: 2, 17: 2, 37: 4, 38: 4, 70: 2, 77: 4, 83: 4,
          97: 8, 100: 4, 109: 16, 130: 4}


def regular(path):
    return (path.is_file() and not path.is_symlink() and
            not getattr(path.lstat(), "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)


def preflight(stage=None, *, completed=False):
    images.check_helpers()
    for module in (images, gate, gate.desktop):
        require(Path(module.__file__).resolve().parent == HERE, "Unexpected helper path")
    for name, (source, expected) in INPUTS.items():
        path = stage / name if stage else source
        if completed and stage == ARCHIVE:
            expected = ARCHIVE_PINS.get(name, expected)
        if completed and stage == ARCHIVE_03:
            expected = PINS_03.get(name, expected)
        require(regular(path) and gate.digest(path).upper() == expected, f"Unverified input: {name}")
    if stage:
        logs = stage / "logs"
        require(logs.resolve() == stage.resolve() / "logs", "Redirected logs")
        if not completed:
            require(not any(logs.glob("r1-pass*")) and not any(logs.glob("control*"))
                    and not (logs / "run.log").exists(), "Stale evidence")
    require((gate.VFS / r"PS3_GAME\USRDIR\packed\levels\level40").is_dir(), "Missing level40")
    gate.verify_saves(gate.ORIGINAL)


def verify_pair(logs, log, size=(1280, 720), *, require_guest=False):
    trace, image = logs / "r1-pass.txt", logs / "r1-pass.rgba"
    require(set(logs.glob("r1-pass*")) == {trace, image} and regular(trace) and regular(image),
            "Missing or unexpected pass evidence")
    require(0 < trace.stat().st_size <= 4194304 and image.stat().st_size == 4 * size[0] * size[1],
            "Invalid evidence size")
    raw, rgba = trace.read_bytes(), image.read_bytes()
    markers = re.findall(rb"\[r1-pass\][^\r\n]*", log)
    require(len(markers) == 1, "Missing or ambiguous pass marker")
    marker = re.fullmatch(rb"\[r1-pass\] next frame=(\d+) handle=(\d+) trace=([a-f0-9]{64}) rgba=([a-f0-9]{64})", markers[0])
    require(marker and marker[3] == hashlib.sha256(raw).hexdigest().encode() and
            marker[4] == hashlib.sha256(rgba).hexdigest().encode(), "Pass digest mismatch")
    lines = raw.decode("ascii").splitlines()
    require(raw.endswith(b"\n") and len(lines) >= 4, "Truncated trace")
    header = re.fullmatch(r"frame=(\d+) buffer=([0-7]) target=(\d+) loc=[01] offset=([0-9a-f]{8}) "
                          r"handle=(\d+) draws=(\d+) lost=0 skipped=0", lines[0])
    require(header and header[1] == marker[1].decode() and header[5] == marker[2].decode(),
            "Surface mismatch or evidence loss")
    selected = int(lines[0].split()[3][-1]), int(header[4], 16)
    footer = re.fullmatch(r"end events=(\d+) samples=(\d+) blits=(\d+)", lines[-1])
    require(footer, "Missing trace footer")
    events, samples, blits = map(int, footer.groups())
    require(1 <= events <= 32768 and 1 <= samples <= 512 and len(lines) == events + samples + 2,
            "Incomplete event or sample count")
    slots = []
    selection = None
    transfers = []
    group = []
    guest = attempts = rejected = unknown = 0
    immediate = None
    snapshots = issued_immediate = 0
    draws = 0
    for index, line in enumerate(lines[1:1+events], 1):
        row = re.fullmatch(r"([a-z0-9-]+) (\d{1,10}) (\d{1,10}) (\d{1,10})", line)
        require(row, "Invalid event")
        op, a, b, c = row[1], int(row[2]), int(row[3]), int(row[4])
        require((op == "present") == (index == events), "Expected exactly one final present")
        require(max(a, b, c) <= 0xffffffff, "Event value overflow")
        if immediate and not guest:
            require(op == "guest", "Detached immediate record")
        if op == "immediate" and not guest and not group:
            require(a in (0x1884, 0x1508, 0x1c0c, 0x1e40, 0x1900, 0x1940, 0x1984, 0x0a84)
                    and 0 < b <= 4096 and c in (0, b), "Invalid immediate record")
            immediate = (b, c)
            snapshots += b
        elif guest or (op == "guest" and not group):
            if guest == 0:
                require(a in (0, 1), "Invalid guest location")
            elif guest == 1:
                require(op == "program" and c <= 1, "Missing guest program")
            else:
                require(op in OUTCOMES and c == draws, "Invalid guest outcome")
                if immediate:
                    require(op != "no-packets", "Lost immediate packets")
                    if op in ("issued", "issued-fixed"):
                        require(immediate[0] == immediate[1], "Missing immediate vertices")
                        issued_immediate += 1
                    immediate = None
                attempts += 1
                rejected += op not in ("issued", "issued-fixed", "unclassified")
                unknown += op == "unclassified"
            guest = (guest + 1) % 3
        elif op in BLIT or group:
            require(op == BLIT[len(group)], "Incomplete NV3089 group")
            group.append((a, b, c))
            if len(group) == len(BLIT):
                require(c == draws and group[0][2] < 1024 and group[6][2] < 256, "Invalid NV3089 metadata")
                transfers.append(group)
                group = []
        elif op == "selection":
            require(selection is None and ((a == 0 and b == c == 0xffffffff) or
                    (b in (0, 1) and a == (1 if (b, c) == selected else 2))), "Invalid display selection")
            selection = ("unregistered-fallback", "matched", "missing-surface-fallback")[a]
        elif op == "draw":
            draws += 1
            require(a == draws and b > 0, "Invalid draw order")
        elif op == "rt":
            require(a == draws and draws and b < 4 and c, "Invalid writer")
        elif op == "bind":
            require(draws and a < 20 and b, "Invalid texture consumer")
        elif op in ("helper", "copy"):
            require(a and b and c == draws, "Invalid source edge")
        elif op in ("color", "depth", "present"):
            require(a and b == len(slots) and c == draws, "Invalid sample reference")
            slots.append(op)
            if op == "present":
                require(a == int(header[5]), "Wrong presented handle")
        else:
            require(op in ("clear", "clear-ds") and a, "Unknown event")
    require(selection and not group and len(transfers) == blits <= 128, "Missing selection or blit records")
    require(draws == int(header[6]) and len(slots) == samples, "Missing draws or passes")
    if require_guest:
        require(not unknown and (not draws or attempts > rejected), "Incomplete guest draw coverage")
    for slot, line in enumerate(lines[events+1:-1]):
        row = re.fullmatch(r"pixels (\d+) (\d+)x(\d+) vk=(\d+) ((?:[0-9a-f]+ ){8}[0-9a-f]+)", line)
        require(row and int(row[1]) == slot, "Invalid pixel record")
        w, h, fmt = map(int, row.groups()[1:4])
        points = row[5].split()
        require(w and h and fmt in WIDTHS and (fmt == 130) == (slots[slot] == "depth")
                and all(len(p) == WIDTHS[fmt] * 2 for p in points), "Invalid sample format")
        if slots[slot] == "present":
            require((w, h) == size and fmt == 37, "Invalid presented format")
            for i, point in enumerate(points):
                offset = 4 * (((i // 3 + 1) * h // 4) * w + (i % 3 + 1) * w // 4)
                require(rgba[offset:offset+4].hex() == point, "Present pixels disagree")
    summary = f"{lines[0]} selection={selection} blits={blits}"
    if attempts:
        summary += f" attempts={attempts} rejected={rejected} unknown={unknown}"
    if snapshots:
        summary += f" snapshots={snapshots} issued_immediate={issued_immediate}"
    return summary


def verify_stage(stage):
    preflight(stage, completed=True)
    logs = stage / "logs"
    images.verify_images(stage)
    gate.verify_capture(stage)
    log = (logs / "run.log").read_bytes()
    require(log.find(b"[control] request 1 ") < log.find(b"[r1-pass]") < log.find(b"[control] saved 3 "),
            "Pass outside control window")
    with (logs / "control-1.ppm").open("rb") as stream:
        require(stream.read(16) == b"P6\n1280 720\n255\n", "Unexpected control dimensions")
    print("Next present, not control-1:", verify_pair(logs, log, require_guest=stage != ARCHIVE))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify-stage", type=Path)
    args = parser.parse_args()
    if args.verify_stage:
        verify_stage(args.verify_stage)
    else:
        preflight()
        print("Pass host preflight passed. No launch.")
