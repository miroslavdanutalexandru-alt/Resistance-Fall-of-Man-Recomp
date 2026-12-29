"""Private input-only co-op Continue. Preflight by default; never force a level or checkpoint."""
import argparse
from pathlib import Path
import re

import frontend_continue as base
from frontend_continue import gate, images, require, saves


FRONT = gate.ROOT / "coop-front-01"
LEVEL = gate.ROOT / "coop-level-01"
INPUTS = {
    **base.INPUTS,
    base.FRONT: (FRONT / "r1_native_ce_frontend.exe", "7711CEC61CF4090BD160C1DF138D9FC379DB3682B3A2640A4A50E077472BD10B"),
    "frontend.map": (FRONT / "game.map", "6075127F4BBE14186CD756E04E1D743534F728E34CC42CE1A4C39F03A436B1D5"),
    images.HOST: (LEVEL / "r1_native_ce_game.exe", "1221064EA388357C1AD978CC45BE8F4ABE6A5673B07B4A65FEDB3929258015DA"),
    "game.map": (LEVEL / "game.map", "002A3E171A413D500AC780309AA30CF50588A29B5051313DB3442A0C0455A98F"),
}


def invocation(stage):
    argv, env = base.invocation(stage)
    env.update(PAD_COOP="1", RFOM_BENCH_SCRIPT="120:START,8:DOWN,6:CROSS,6:DOWN,8:CROSS")
    return argv, env


def controller_reports(text, *, menu=False):
    states = [[], []]
    for line in text.splitlines():
        if "[coop-pad]" not in line:
            continue
        report = re.fullmatch(r"\[coop-pad\] ([01]) (\d+)", line)
        require(report is not None, "Malformed controller report")
        states[int(report[1])].append(int(report[2]))
    require(states[1] == [0], "Missing or active P2")
    if menu:
        # The callback may precede release of the last Cross.
        expected = [0, 8, 0, 64, 0, 16384, 0, 64, 0, 16384]
        require(states[0] in (expected, expected + [0]), "Unexpected menu input sequence")
    else:
        require(states[0] == [0], "Missing or active child P1")


def route(front, child, data, level):
    # EBOOT 2952CC and 295338 both set +0x10; only the former requests Continue.
    require(data[:10] == b"ELFtastic!" and data[16:22] == b"\x01\0\0\0\0\x02" and level == "52",
            "Unexpected profile mode, direct level or destination")
    actions = [s for s in front.splitlines() if "[coop-route]" in s]
    require(len(actions) == 1 and re.fullmatch(r"\[coop-route\] 002952CC 1 \d+", actions[0])
            and "[exitspawn] path=" in front and front.index(actions[0]) < front.index("[exitspawn] path="),
            "Wrong menu callback or profile reset")
    require([s for s in child.splitlines() if "[coop-route]" in s] ==
            ["[coop-route] 002696D8 1 0", "[coop-route] consume 52 1 1"],
            "Missing guest co-op profile route or checkpoint 1 request")
    controller_reports(front[:front.index(actions[0])], menu=True)
    controller_reports(front, menu=True)
    controller_reports(child)


def verify(stage):
    evidence = base.handoff(stage, inputs=INPUTS)
    route(*evidence)
    after = saves.manifest(stage / "saves-after-run")
    require(after[saves.PROFILE] == gate.digest(base.COPY / saves.PROFILE), "Changed co-op profile")
    print("Co-op Continue requested level 52 checkpoint 1; level 52 observed. Restoration and progress unproven.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--prepare", action="store_true")
    action.add_argument("--verify", type=Path)
    action.add_argument("--capture", nargs=6, metavar=base.REVIEW)
    args = parser.parse_args()
    base.preflight(inputs=INPUTS)
    require(saves.records((base.COPY / saves.PROFILE).read_bytes())[1] == (52, 1), "Wrong co-op snapshot")
    if args.capture:
        base.capture(args.capture, inputs=INPUTS, command=invocation, validate=verify)
    elif args.verify:
        verify(args.verify)
    elif args.prepare:
        print("Offline stage:", base.prepare(inputs=INPUTS))
    else:
        print("Co-op pair and archived profile preflight only. No launch.")
