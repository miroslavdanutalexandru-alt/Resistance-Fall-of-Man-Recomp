"""Additional CP1-only offline checks for the frozen activation-level-02 observer."""
import hashlib
import importlib.util
from pathlib import Path
import struct
import sys

import activation_review as review
from activation_review import gate, require


def script_offsets():
    reader = gate.PORT / "tools" / "compendium" / "common.py"
    require(gate.digest(reader) == "51de3aa24b538c4b53a5fdae10d6039164d784dfe11a3568dff21b03e6c919e3",
            "Unreviewed archive reader")
    spec = importlib.util.spec_from_file_location("level52_reader", reader)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    archive = module.Psarc(gate.VFS / "PS3_GAME" / "USRDIR" / "game.psarc")
    script = archive.read("packed/levels/level52/ps3script.dat")
    gameplay = archive.read("packed/levels/level52/ps3gameplay.dat")
    require(hashlib.sha256(script).hexdigest() == "d01478d2cb10f7ba657531b18e91ff9896d33669325ad53f873ff5ccf0d7060e"
            and hashlib.sha256(gameplay).hexdigest() == "777767be3813f23e57dcf29dcc740d716552724647a9f2dc55ccda5d90b7efca",
            "Changed level52 assets")
    table = module.be32(script, 912 + 4)
    offsets = tuple(module.be32(script, table + 4*i) for i in (231, 232, 345))
    require(tuple(module.be32(script, o) for o in offsets) == (459, 355, 459)
            and module.be32(script, offsets[0] + 4) == offsets[1]
            and struct.unpack_from(">II", script, offsets[1] + 0x44) == (1, 45), "Wrong script chain")
    return offsets


def check_window(child, offsets):
    request = "[coop-route] consume 52 1 1"
    measure = "[rfx] benchmark: measuring for 20 s"
    require(child.count(request) == child.count(measure) == 1 and
            child.index(request) < child.find("[warp]") <= child.rfind("[warp]") < child.index(measure),
            "Observations outside load window")
    players = review.decode(child)
    for line in child.splitlines():
        if line.startswith("[warp] compare "):
            # The guest relocates commands. Check relative placement, not a fixed guest base.
            bases = {int(ptr) - off for ptr, off in zip(line.split()[-3:], offsets, strict=True)}
            require(len(bases) == 1 and next(iter(bases)) > 0, "Wrong relocated command layout")
    return players


def verify(stage):
    evidence = review.base.handoff(stage, inputs=review.INPUTS)
    review.check_route(*evidence)
    gate.verify_saves(stage / "saves-after-run")
    players = check_window(evidence[1], script_offsets())
    print("CP1 area 45 writes before measurement:", players)
    print("Command IDs inferred from pinned asset layout. No final resting position or progression claim.")


if __name__ == "__main__":
    review.base.preflight(inputs=review.INPUTS)
    if len(sys.argv) == 1:
        print("Offline script offsets:", script_offsets())
    elif len(sys.argv) == 2:
        verify(Path(sys.argv[1]))
    else:
        raise SystemExit("Expected one existing archive or no arguments")
