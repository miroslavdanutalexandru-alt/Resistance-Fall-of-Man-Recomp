"""Prepare or inspect a private activation stage. No launch command."""
import argparse
from pathlib import Path
import re

import coop_continue as coop
from activation_trace import decode
from coop_continue import base, gate, images, require, saves


BUILD = gate.ROOT / "activation-level-02"
INPUTS = {
    **coop.INPUTS,
    images.HOST: (BUILD / "r1_native_ce_game.exe", "428FE317443DD61478BBE5382E3C11ADE2A59C4AFA30DDDA760FAE5D0A555962"),
    "game.map": (BUILD / "game.map", "8B070BA5E0CA2A196321F1C792706C9E73DD2CDCF1055178BD970555BC901F4F"),
}


def check_route(front, child, data, level):
    require(level == "52" and data[:10] == b"ELFtastic!" and data[16:22] == b"\x01\0\0\0\0\x02",
            "Wrong level or mode")
    actions = [s for s in front.splitlines() if "[coop-route]" in s]
    require(len(actions) == 3 and actions[:2] == ["[coop-route] 003345D8 272673944 0",
                                                "[coop-route] 003345D8 272669472 0"]
            and re.fullmatch(r"\[coop-route\] 002952CC 1 \d+", actions[2])
            and "[coop-pad]" in front and "[exitspawn] path=" in front
            and front.index(actions[1]) < front.index("[coop-pad]") < front.index(actions[2])
            < front.index("[exitspawn] path=") and "[warp]" not in front, "Wrong initialization or selection")
    coop.controller_reports(front[:front.index(actions[2])], menu=True)
    coop.controller_reports(front, menu=True)
    request = "[coop-route] consume 52 1 1"
    require([s for s in child.splitlines() if "[coop-route]" in s] ==
            ["[coop-route] 002696D8 1 0", request], "Wrong profile route or reset")
    card = "[rfx] benchmark: Start on the level card"
    measure = "[rfx] benchmark: measuring for 20 s"
    pads = [s for s in child.splitlines() if "[coop-pad]" in s or card in s or "benchmark: measuring" in s]
    require(pads.count("[coop-pad] 1 0") == 1 and pads[-1] == measure and
            child.index(request) < child.index("[coop-pad] 1 0") < child.index(measure),
            "Missing neutral P2 or measurement")
    pads.remove("[coop-pad] 1 0")
    if pads[0] == "[coop-pad] 0 0":
        pads.pop(0)
    require(1 <= pads.count(card) <= 10 and
            pads == [card, "[coop-pad] 0 8", "[coop-pad] 0 0"] * pads.count(card) + [measure]
            and child.index(request) < child.index(card), "Unpaired or late level-card input")


def verify(stage):
    evidence = base.handoff(stage, inputs=INPUTS)
    check_route(*evidence)
    gate.verify_saves(stage / "saves-after-run")
    child = evidence[1]
    require("[warp]" in child and child.index("[coop-route] consume") < child.index("[warp]"),
            "Missing post-request observations")
    players = decode(child)
    for player, observations in players.items():
        print(f"Area 45 player {player:#x}:", observations)
    print("Position write observed. Function return is not a final resting position or progression proof.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--prepare", action="store_true")
    mode.add_argument("--verify", type=Path)
    args = parser.parse_args()
    base.preflight(inputs=INPUTS)
    require(saves.records((base.COPY / saves.PROFILE).read_bytes()) == ((0, 0), (52, 1)), "Wrong profile")
    if args.verify:
        verify(args.verify)
    elif args.prepare:
        print("Offline stage:", base.prepare(inputs=INPUTS))
    else:
        print("Offline pins verified. No launch.")
