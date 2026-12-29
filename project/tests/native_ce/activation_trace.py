"""Read-only decoder for a single level52 load. No host or process control."""
import math
import re
import struct

from level52_activation import check_warp


def require(condition, message):
    if not condition:
        raise ValueError(message)


def xyz(words):
    values = struct.unpack(">3f", struct.pack(">3I", *words))
    require(all(map(math.isfinite, values)), "Non-finite position")
    return values


def decode(child):
    rows = []
    for line in child.splitlines():
        if "[warp]" not in line:
            continue
        require(re.fullmatch(r"\[warp\] [a-z]+ [0-9A-Fa-f]+(?: [0-9]+)+", line), "Malformed event")
        _, kind, context, *args = line.split()
        fields = tuple(map(int, args))
        require(int(context, 16) and max(fields) <= 0xFFFFFFFF, "Invalid context or word")
        rows.append((kind, context, fields))
    require(rows and rows[0][0] == "store", "Missing initial checkpoint store")
    _, context, store = rows[0]
    require(store == (52, 52, 0x1034F3E0, 1), "Unexpected active checkpoint")
    cursor = 1

    def take(kind):
        nonlocal cursor
        require(cursor < len(rows) and rows[cursor][:2] == (kind, context), f"Expected associated {kind}")
        cursor += 1
        return rows[cursor - 1][2]

    results = {}
    seen_second = False
    command = script = base = None
    while cursor < len(rows):
        if rows[cursor][0] == "compare":
            ptr, address, wanted, active, first, position, other = take("compare")
            require(address == store[2] and active == 1 and first and position and other
                    and len({first, position, other}) == 3, "Wrong checkpoint source or command table")
            require(script in (None, (first, position, other)), "Changed script")
            script = first, position, other
            if wanted == 2:
                require(not seen_second and ptr == other and (not command or results), "Wrong second predicate")
                seen_second = True
                continue
            require(not command and wanted == 1 and ptr == first, "Wrong or repeated first predicate")
            predicate, command = first, position
            require(take("match") == (predicate, command), "Wrong taken branch")
            require(take("position") == (command, 1, 45), "Wrong area command")
            continue
        require(command is not None and wanted == 1, "Unlinked warp")
        cmd, descriptor, remaining, resolved = take("select")
        require(cmd == command and descriptor == cmd + 0x44 and remaining in (1, 2), "Unlinked selection")
        cmd, selected, table, player, matrix, *target = take("apply")
        require(cmd == command and table and base in (None, table) and selected == resolved
                and selected == table + (123 if remaining == 2 else 112) * 0x90
                and matrix and player not in results, "Wrong member, player or table")
        base = table
        member = (selected - table) // 0x90
        require(member not in {r["member"] for r in results.values()}, "Repeated member")
        require(take("preground") == (player, matrix, *target), "Wrong pre-ground write")
        adjusted = take("adjusted")
        returned = take("returned")
        require(adjusted[:2] == (player, matrix) and returned[:2] == (cmd, player),
                "Unlinked ground adjustment")
        require(len(target) == len(adjusted[2:]) == len(returned[2:]) == 3, "Missing position")
        require(adjusted[2::2] == (target[0], target[2]), "Unexpected horizontal adjustment")
        point = xyz(target)
        check_warp([(0x26830C, 52, address, active), (0x237D34, 0x534C, 459, wanted, active),
                    (0x237D40, 0x534C, 0x538C), (0x242144, 0x538C, 355, 1, 45),
                    (0x226450, 0x538C, 45, member), (0x242734, 0x538C, player, point),
                    (0x2AA3B4, player + 0x3E80, point)])
        results[player] = dict(member=member, preground=point, adjusted=xyz(adjusted[2:]),
                               returned=xyz(returned[2:]))
    require(results, "No linked player transform")
    return results
