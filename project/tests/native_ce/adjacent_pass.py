"""Offline only: two pass bundles (first, second) bound to one ordered run.log."""
import hashlib
import re
import struct

from pass_gate import regular, require, verify_pair


def verify_adjacent(logs, size=(1280, 720), *, lifecycle=False):
    log = logs / "run.log"
    require(regular(log), "Missing run log")
    data = log.read_bytes()
    markers = re.findall(rb"\[r1-pass\][^\r\n]*", data)
    require(len(markers) == 2, "Expected two pass markers in one run")
    life = re.findall(rb"\[r1-life\][^\r\n]*", data)
    if lifecycle or life:
        require(len(life) == 2 and data.index(life[0]) < data.index(markers[0]) <
                data.index(life[1]) < data.index(markers[1]), "Missing or reordered lifecycle markers")
    generations = {}
    flips = []
    for name, marker in zip(("first", "second"), markers):
        bundle = logs / name
        require(bundle.resolve() == logs.resolve() / name, "Redirected pass bundle")
        summary = verify_pair(bundle, marker, size, require_guest=True)
        raw = (bundle / "r1-pass.txt").read_bytes()
        require(b"trace=" + hashlib.sha256(raw).hexdigest().encode() + b" " in marker,
                "Trace changed after verification")
        lines = raw.decode("ascii").splitlines()
        require(summary.startswith(lines[0] + " selection=matched "), "Unmatched display")
        header = dict(field.split("=") for field in lines[0].split())
        frame = int(header["frame"])
        require(frame <= 0xffffffff and (not flips or frame == flips[0]["frame"] + 1),
                "Nonconsecutive frames")
        display = {key: int(header[key], 16 if key == "offset" else 10)
                   for key in ("buffer", "target", "loc", "offset", "handle")}
        # Recorded destinations, not proof of pixel coverage.
        writes = []
        for index, line in enumerate(lines[1:], 1):
            op, *args = line.split()
            if op == "present":
                break
            if op in ("rt", "copy", "helper", "clear"):
                owner = int(args[{"rt": 2, "copy": 1, "helper": 1, "clear": 0}[op]])
                writes.append((index, op, owner))
        flip = dict(frame=frame, display=display, writes=writes)
        if life:
            path = bundle / "owners.bin"
            require(regular(path) and path.stat().st_size == 16 * (len(writes) + 1),
                    "Missing or incomplete owner records")
            owners = path.read_bytes()
            expected = (f"[r1-life] frame={frame} trace={hashlib.sha256(raw).hexdigest()} "
                        f"owners={hashlib.sha256(owners).hexdigest()}")
            require(life[len(flips)] == expected.encode(), "Owner digest mismatch")
            flip["owners"] = {}
            destinations = writes + [(index, "present", display["handle"])]
            for (event, op, handle), record in zip(destinations, struct.iter_unpack("<4I", owners), strict=True):
                number, recorded, owner, generation = record
                require((event, handle) == (number, recorded) and 0 < owner <= 4096 and
                        generation & 1 and generation >= generations.get(owner, 0) and
                        (op != "present" or owner == handle), "Invalid owner lifecycle")
                generations[owner] = generation
                flip["owners"][event] = (owner, generation)
        flips.append(flip)
    return flips
