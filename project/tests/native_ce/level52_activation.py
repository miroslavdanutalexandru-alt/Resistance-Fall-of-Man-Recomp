"""Offline event contract, not a capture adapter. One ordered guest load through first warp."""
from math import dist, isfinite


# ps3gameplay.dat: area +4 points to signed halfword indices into 0x90-byte transforms.
WARPS = {
    1: (45, 0x534C, 0x538C, {123: (739.74347, 139.03400, 72.13441),
                            112: (739.56354, 139.03432, 68.82094)}),
    2: (46, 0x7428, 0x74BC, {135: (661.79529, 138.74055, 85.50153),
                            136: (662.89264, 138.74100, 87.95993)}),
}


def check_warp(events, checkpoint=1):
    """Use script-relative offsets and guest PCs. Require one linked, uninterrupted event chain."""
    area, predicate, position, members = WARPS[checkpoint]
    if len(events) != 7:
        raise ValueError("Incomplete or ambiguous warp trace")
    store, compare, match, command, selected, apply, written = events
    next_offset = position if checkpoint == 1 else 0x7468
    if store != (0x26830C, 52, 0x1034F3E0, checkpoint):
        raise ValueError("Missing level-matched checkpoint store")
    if compare != (0x237D34, predicate, 459, checkpoint, checkpoint) or match != (
            0x237D40, predicate, next_offset):
        raise ValueError("Missing exact Checkpoint Loaded branch")
    if command != (0x242144, position, 355, 1, area):
        raise ValueError("Wrong position command or area")
    _, _, _, member = selected
    if selected != (0x226450, position, area, member) or member not in members:
        raise ValueError("Wrong resolved area member")
    _, _, player, target = apply
    _, address, foot = written
    if (not isinstance(player, int) or not 0 < player <= 0xFFFFFFFF - 0x3E8B
            or apply[:2] != (0x242734, position)
            or (written[0], address) != (0x2AA3B4, player + 0x3E80)):
        raise ValueError("Wrong player or transform write")
    # Immediately after the second store, before 2AA3BC can adjust foot height.
    if (len(target) != 3 or not all(map(isfinite, target)) or dist(target, members[member]) > 0.01
            or tuple(foot) != tuple(target)):
        raise ValueError("Target and written player transform do not match the warp")
