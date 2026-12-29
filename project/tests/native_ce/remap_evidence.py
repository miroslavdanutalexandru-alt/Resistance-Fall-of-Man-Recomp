"""Check one nominated CP1 polling cycle, not traversal, save, or movement."""
import argparse
from pathlib import Path
import struct

import cp2_evidence as cp
from activation_review import require

BASE = 0x102CBED4
MAP = BASE + 0x418
LOGICAL = BASE + 0x288


def axis(value):
    return struct.unpack(">I", struct.pack(">f", (value - 128) / 128))[0]


def check(child, epoch, offsets):
    players = cp.window.check_window(child, offsets)
    start, measured = child.split(cp.MEASURE)
    measured, _ = measured.split(cp.FINISH)
    context = next(cp.trace_rows(start, {"[warp]"}))[1]
    cp.controls(start, context, False)
    owners = {}
    for line in start.splitlines():
        if line.startswith("[cp-owner] spawn "):
            player, ctrl, slot = map(int, line.split()[-3:])
            owners[slot] = (player, ctrl)
    require(set(owners) == {0, 1} and {p for p, _ in owners.values()} == set(players)
            and owners[1][1] == owners[0][1] + 0x1AC4, "Unverified controller pair")

    rows = list(cp.trace_rows(measured, {"[remap]"}))
    begins = [i for i, ((_, name), _, args) in enumerate(rows) if name == "begin"]
    matches = [i for i in begins if rows[i][2][:1] == (epoch,)]
    require(epoch > 0 and len(matches) == 1, "Missing or ambiguous polling cycle")
    first = matches[0]
    last = next((i for i in begins if i > first), len(rows))
    require(all((first <= i < last) == (args[:1] == (epoch,))
                for i, (_, _, args) in enumerate(rows)), "Stale or interleaved polling cycle")
    cycle = rows[first:last]

    def take(name):
        require(cycle and cycle[0][:2] == (("[remap]", name), context), f"Expected {name}")
        return cycle.pop(0)[2][1:]

    # RFOM clock +0x90 counts unpaused ticks, independent of polling cadence.
    frame, = take("begin")
    require(frame > 0, "Missing guest clock frame")
    samples = {}
    for port in (0, 1):
        p, ea, status, length, lx, ly = take("poll")
        require(p == port and ea == BASE + 0x420 + port*0x108 and status == 0
                and 8 <= length <= 64 and max(lx, ly) <= 255, "Missing fresh physical report")
        for offset, value in ((16, lx), (18, ly)):
            require(take("copy") == (p, ea+offset, ea+offset+128, value, value), "Wrong raw copy")
        samples[p] = ea+144, lx, ly

    writes = {}
    physical = set()
    for slot in range(4):
        index, table, port = take("map")
        require((index, table) == (slot, MAP+slot), "Wrong mapping source")
        require(port < 8 and port not in physical, "Aliased or invalid pad mapping")
        physical.add(port)
        if slot >= 2:
            if cycle and cycle[0][0][1] == "write":
                extra = take("write")
                require(len(extra) == 8 and extra[:2] == (slot, port) and 2 <= port < 8
                        and extra[5] == LOGICAL + slot*100, "Unexpected extra write")
            continue
        require(port in samples, "Missing or duplicate physical port")
        src, lx, ly = samples.pop(port)
        logical = LOGICAL + slot*100
        expected = (slot, port, src, lx, ly, logical, axis(lx), axis(ly))
        require(take("write") == expected, "Stale remap, raw source or logical value")
        writes[slot] = (port, logical, axis(lx), axis(ly))
    require(take("end") == (frame,), "Guest frame changed while polling")
    result = {}
    for _ in range(2):
        observed, player, ctrl, slot, *state = take("owner")
        require(observed == frame and slot in writes and owners[slot] == (player, ctrl)
                and tuple(state) == writes.pop(slot), "Changed or duplicate owner")
        result[state[0]] = (slot, player, ctrl, players[player]["member"])
    require(not cycle, "Unexpected extra evidence")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("epoch", type=int)
    args = parser.parse_args()
    _, _, child = args.log.read_text(errors="replace").split(cp.GUARD)
    print("Physical port -> (logical slot, player, controller, CP1 member):",
          check(child, args.epoch, cp.window.script_offsets()))
