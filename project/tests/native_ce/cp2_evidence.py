"""Read-only 52:1 -> 52:2 evidence check. Supply child exe/map then front exe/map SHA256 pins.

Additional stderr observations, in execution order (hex context, decimal guest words):
  [cp-owner] spawn CTX MS PLAYER CTRL PORT between adjusted and returned
  [cp-pad] MS PORT LX LY                   latest guest report on that port
  [cp-owner] hit CTX MS PLAYER CTRL PORT   immediately before the hit
  [progress] hit CTX PLAYER CMD NEXT 0 51  23E858: successful box test
  [progress] less CTX CMD NEXT 1 2         237C60: current checkpoint < 2
  [progress] advance CTX CMD 2             237AB8: guest actually calls advance
  [progress] store CTX 271905760 1 2       268AC8: old and new active values
  [progress] record CTX 1 52 2             co-op record after 2B2BE0
  [cp-io] LOAD|SAVE SHA256                 completed profile transfer on both streams
Reload only: [progress] bridge CTX CMD NEXT at 23816C return (opcode 469).
Neither a CP1 activation log alone nor a modified profile alone qualifies.
"""
import argparse
import json
from pathlib import Path
import re

import activation_window as window
from activation_review import INPUTS, base, coop, gate, images, require, saves
from activation_trace import xyz
from level52_activation import check_warp


ACTIVE = 0x1034F3E0
MEASURE = "[rfx] benchmark: measuring for "
GUARD = "[native-ce] isolated desktop verified, PS3_MUTE set"
FINISH = "[rfx] benchmark (scripted):"
# Evidence policy, not a guest timing or collision threshold.
MAX_PAD_MS = 250
MIN_STICK = 16
MAX_GROUND_DELTA = 1.0


def delta(before, after):
    require(saves.records(before) == ((0, 0), (52, 1)) and
            saves.records(after) == ((0, 0), (52, 2)), "Wrong campaign transition")
    require(before[0xca0:0x1e18] == after[0xca0:0x1e18], "Solo campaign changed")


def transactions(text, stage, front, child, loaded, saved):
    root = f"[saves] folder: {stage / 'saves'} (PS3_GAMEDATA_ROOT)"
    require([s for s in text.splitlines() if "[saves] folder:" in s] == [root, root], "Save routing")
    prefix, menu, level = text.split(root)
    require("[cellSaveData]" not in prefix and "[cp-io]" not in prefix, "Early save transaction")
    load = f"[cp-io] LOAD {loaded}"
    save = f"[cp-io] SAVE {saved}"
    require([s for s in front.splitlines() if "[cp-io]" in s] == [load]
            and front.index(load) < front.find("[coop-route] 002952CC "), "Wrong or late profile load")
    writes = [s for s in child.splitlines() if "[cp-io]" in s]
    require(writes and writes[-1] == save and all(s in (save, f"[cp-io] SAVE {loaded}") for s in writes),
            "Missing or unrelated profile save")
    for segment, action, op, hashes in ((menu, "LOAD", 0, [load]), (level, "SAVE", 1, writes)):
        expected = [f"[cellSaveData] {action} dir='BCUS98107_PROFILE' (new=0)",
                    f"[cellSaveData] file op={op} type=0 name='PROFILE.SAV' off=0 size=13192 buf=13192 -> 13192",
                    f"[cellSaveData] {action} complete for 'BCUS98107_PROFILE'"]
        rows = [s for s in segment.splitlines() if "[cp-io]" in s or
                re.search(r"\[cellSaveData\] (?:LOAD |SAVE |file op=)", s)]
        require(rows == [line for digest in hashes for line in (*expected, digest)],
                f"Missing or incomplete {action}")


def trace_rows(text, tags):
    for line in text.splitlines():
        if not any(tag in line for tag in tags):
            continue
        require(re.fullmatch(r"\[[a-z-]+\] [a-z]+ [0-9a-fA-F]{1,16}(?: [0-9]{1,10})+", line),
                "Malformed observation")
        tag, event, context, *words = line.split()
        require(tag in tags and int(context, 16) and all(int(w) <= 0xffffffff for w in words),
                "Invalid trace word")
        yield (tag, event), int(context, 16), tuple(map(int, words))


def controls(child, context, movement):
    """Bind both spawn writes and the hit to guest controllers, in stderr order."""
    owners, pads = {}, {}
    tick = 0
    measured = False
    pending = target = None
    hit = False
    for line in child.splitlines():
        if MEASURE in line or FINISH in line:
            require(pending is None and target is None, "Interrupted spawn or hit")
            measured = MEASURE in line
            pads.clear()
        if "[cp-pad]" in line:
            match = re.fullmatch(r"\[cp-pad\] ([0-9]{1,20}) ([01]) ([0-9]{1,3}) ([0-9]{1,3})", line)
            require(match and not (pending and pending[0] == "hit"), "Malformed or interposed pad")
            ms, port, lx, ly = map(int, match.groups())
            require(tick <= ms < 2**64 and max(lx, ly) <= 255, "Invalid pad or time")
            tick = ms
            if measured:
                pads[port] = (ms, max(abs(lx - 128), abs(ly - 128)))
            continue
        if "[cp-owner]" in line:
            match = re.fullmatch(r"\[cp-owner\] (spawn|hit) ([0-9a-fA-F]{1,16}) ([0-9]{1,20}) "
                                 r"([0-9]{1,10}) ([0-9]{1,10}) ([01])", line)
            require(match and int(match[2], 16) == context, "Invalid owner context")
            ms, player, ctrl, port = map(int, match.groups()[2:])
            require(tick <= ms < 2**64 and 0 < ctrl <= 0xffffffff - 0x1abb, "Invalid controller or time")
            tick = ms
            if match[1] == "spawn":
                require(not measured and pending == ("spawn", player) and player not in owners
                        and all(ctrl != c and port != p for c, p in owners.values()), "Unlinked spawn owner")
                owners[player] = ctrl, port
                pending = ("returned", player)
            else:
                require(movement and measured and not hit and pending is None
                        and owners.get(player) == (ctrl, port) and port in pads, "Unlinked hit owner")
                last, strength = pads[port]
                require(ms - last <= MAX_PAD_MS and strength >= MIN_STICK, "Stale or neutral input")
                pending = ("hit", player)
            continue
        if "[warp]" not in line and "[progress]" not in line:
            continue
        (_, event), ctx, fields = next(trace_rows(line, {"[warp]", "[progress]"}))
        require(ctx == context, "Foreign observation context")
        if event in ("returned", "hit"):
            index = 1 if event == "returned" else 0
            require(len(fields) > index and pending == (event, fields[index]), "Missing linked return or hit")
            pending = None
        else:
            require(pending is None, "Interrupted owner observation")
        if event == "apply":
            target = fields[5:]
        elif event == "adjusted":
            require(target and len(fields) == 5 and len(target) == 3 and fields[2::2] == target[::2]
                    and abs(xyz(fields[2:])[1] - xyz(target)[1]) <= MAX_GROUND_DELTA, "Wrong adjustment")
            target = fields[2:]
            pending = ("spawn", fields[0])
        elif event == "returned":
            require(fields[2:] == target, "Wrong returned position")
            target = None
        elif event == "hit":
            hit = True
    require(len(owners) == 2 and pending is None and hit == movement, "Incomplete ownership")


def progression(child, offsets, loaded_hash, saved_hash):
    players = window.check_window(child, offsets)
    require({v["member"] for v in players.values()} == {123, 112}, "Incomplete CP1 spawn")
    _, context, words = next(row for row in trace_rows(child, {"[warp]"}) if row[0][1] == "compare")
    origin = words[4] - offsets[0]
    trigger, test, advance = (origin + off for off in (0x72e4, 0x732c, 0x7370))
    before, after = child.split(MEASURE)
    measured, finish = after.split(FINISH)
    require("[progress]" not in before + finish and "[cp-io]" not in finish, "Outside movement window")
    controls(child, context, True)
    chain = [(name[1], fields) for name, _, fields in trace_rows(measured, {"[progress]"})]
    require(len(chain) == 5 and chain[0][1][0] in players and chain == [
        ("hit", (chain[0][1][0], trigger, test, 0, 51)), ("less", (test, advance, 1, 2)),
        ("advance", (advance, 2)), ("store", (ACTIVE, 1, 2)), ("record", (1, 52, 2))],
        "Missing linked progression")
    early, rest = child.split("[cp-owner] hit ")
    middle, late = rest.split("[progress] record ")
    require(all(s == f"[cp-io] SAVE {loaded_hash}" for s in early.splitlines() if "[cp-io]" in s)
            and "[cp-io]" not in middle and "[cp-io]" in late
            and all(s == f"[cp-io] SAVE {saved_hash}" for s in late.splitlines() if "[cp-io]" in s),
            "Missing or unlinked earned save")


def reload_warp(child, offsets):
    before, after = child.split(MEASURE)
    require("[warp]" not in after and "[progress]" not in after, "Late reload observation")
    rows = list(trace_rows(before, {"[warp]", "[progress]"}))
    require(len(rows) == 16 and len({ctx for _, ctx, _ in rows}) == 1, "Incomplete reload chain")
    controls(child, rows[0][1], False)

    def take(event):
        name, _, words = rows.pop(0)
        require(name == ("[progress]" if event == "bridge" else "[warp]", event), f"Missing {event}")
        return words

    require(take("store") == (52, 52, ACTIVE, 2), "Missing CP2 store")
    first, address, wanted, active, pred, position, second = take("compare")
    origin = pred - offsets[0]
    require(origin > 0 and (first, address, wanted, active) == (pred, ACTIVE, 1, 2)
            and (position, second) == (origin + offsets[1], origin + offsets[2]), "Wrong CP1 comparison")
    require(take("compare") == (second, ACTIVE, 2, 2, pred, position, second), "Wrong CP2 comparison")
    bridge, cmd = origin + 0x7468, origin + 0x74bc
    require(take("match") == (second, bridge) and take("bridge") == (bridge, cmd)
            and take("position") == (cmd, 1, 46), "Broken CP2 branch or area")
    players = set()
    table = None
    for remaining, member in ((2, 135), (1, 136)):
        select = take("select")
        owner, selected, base_ptr, player, matrix, *target = take("apply")
        require(owner == cmd and matrix and base_ptr and table in (None, base_ptr)
                and selected == base_ptr + member * 0x90 and player not in players
                and select == (cmd, cmd + 0x44, remaining, selected), "Wrong warp member or player")
        table = base_ptr
        players.add(player)
        written = take("preground")
        adjusted, returned = take("adjusted"), take("returned")
        require(len(target) == 3 and written == (player, matrix, *target)
                and adjusted[:2] == (player, matrix) and returned[:2] == (cmd, player)
                and len(adjusted) == len(returned) == 5, "Wrong player write")
        check_warp([(0x26830c, 52, ACTIVE, 2), (0x237d34, offsets[2], 459, 2, 2),
                    (0x237d40, offsets[2], bridge-origin), (0x242144, cmd-origin, 355, 1, 46),
                    (0x226450, cmd-origin, 46, member), (0x242734, cmd-origin, player, xyz(target)),
                    (0x2aa3b4, player + 0x3e80, xyz(written[2:]))], checkpoint=2)


def archive(stage, pins, cp):
    require(stage.parent == gate.ROOT and stage.resolve() == stage and stage.name.startswith("ce-frontend-"),
            "Unexpected stage")
    for name, (_, pin) in pins.items():
        path = stage / name
        require(path.resolve() == path and base.regular(path) and gate.digest(path).upper() == pin,
                f"Unverified input: {name}")
    logs = stage / "logs"
    require(not (logs / "exitspawn_level.bin").exists() and all(
        (logs / name).resolve() == logs / name and base.regular(logs / name)
        for name in ("exits.json", "run.log", "run_out.log", "exitspawn_data.bin")), "Invalid logs")
    base.check_exits(json.loads((logs / "exits.json").read_text()))
    text = (logs / "run.log").read_text(errors="replace")
    data = (logs / "exitspawn_data.bin").read_bytes()
    require(text.count(GUARD) == 2 and text.count("[exitspawn] path=") == 1
            and not re.search(r"-(?:level|checkpoint)\b|\[ppu\] argv\[[1-9]", text, re.I)
            and len(data) == 4096 and data[:10] == b"ELFtastic!" and data[16:22] == b"\1\0\0\0\0\2",
            "Forced arguments or wrong handoff")
    prefix, front, child = text.split(GUARD)
    require(not any(t in prefix for t in ("[cp-io]", "[coop-"))
            and not any(t in prefix + front for t in ("[progress]", "[warp]", "[cp-owner]", "[cp-pad]"))
            and all(part.count("[RSX vulkan] headless") == 1 for part in (front, child))
            and '[exitspawn] path="/dev_bdvd/PS3_GAME/USRDIR/game.self" argv="" envp=""' in front
            and f"[exitspawn] started {stage / images.HOST}" in text
            and "[ppu] exitspawn data: 4096 bytes" in child
            and re.findall(r"(?m)^\[rfx\] level: level(\d+)\b", child) == ["52"]
            and "[rfx] benchmark (scripted):" in child, "Missing isolated guest route")
    actions = [s for s in front.splitlines() if "[coop-route]" in s]
    require(len(actions) == 3 and actions[:2] == ["[coop-route] 003345D8 272673944 0",
                                                "[coop-route] 003345D8 272669472 0"]
            and re.fullmatch(r"\[coop-route\] 002952CC 1 \d+", actions[2])
            and front.index(actions[1]) < front.index("[coop-pad]") < front.index(actions[2])
            < front.index("[exitspawn] path="), "Not co-op Continue")
    coop.controller_reports(front[:front.index(actions[2])], menu=True)
    coop.controller_reports(front, menu=True)
    request = f"[coop-route] consume 52 {cp} 1"
    require([s for s in child.splitlines() if "[coop-route]" in s] ==
            ["[coop-route] 002696D8 1 0", request] and child.index(request) < child.find("[warp]")
            and child.count(MEASURE) == 1, "Wrong checkpoint request or reset")
    start, measured = child.split(MEASURE)
    card = "[rfx] benchmark: Start on the level card"
    pads = [s for s in start.splitlines() if "[coop-pad]" in s or card in s]
    require(pads.count("[coop-pad] 1 0") == 1 and card not in measured
            and (cp == 1 or "[coop-pad]" not in measured), "Wrong child input context")
    pads.remove("[coop-pad] 1 0")
    if pads[:1] == ["[coop-pad] 0 0"]:
        pads.pop(0)
    require(1 <= pads.count(card) <= 10 and pads == [card, "[coop-pad] 0 8", "[coop-pad] 0 0"] * pads.count(card),
            "Unpaired level-card input")
    backup = saves.manifest(stage / "backup")
    after = saves.manifest(stage / "saves-after-run")
    transactions((logs / "run_out.log").read_text(errors="replace"), stage, front, child,
                 backup[saves.PROFILE], after[saves.PROFILE])
    require(saves.manifest(stage / "saves") == backup, "Stage not restored")
    return child, backup, after


def verify(source, reload, host_pin, map_pin, front_pin, front_map_pin):
    require(source != reload, "Reload must be independent")
    pins = dict(INPUTS)
    for key, pin in ((images.HOST, host_pin), ("game.map", map_pin),
                     (base.FRONT, front_pin), ("frontend.map", front_map_pin)):
        require(re.fullmatch("[0-9a-fA-F]{64}", pin), "Missing reviewed pin")
        pins[key] = (None, pin.upper())
    require(len({p.upper() for p in (host_pin, map_pin, front_pin, front_map_pin)}) == 4,
            "Reused observer pin")
    base.preflight(inputs={k: v for k, v in pins.items() if v[0] is not None})
    offsets = window.script_offsets()
    child, before, after = archive(source, pins, 1)
    require(before == saves.manifest(base.COPY) and before.keys() == after.keys()
            and {k for k in before if before[k] != after[k]} == {saves.PROFILE}, "Wrong save delta")
    delta((source / "backup" / saves.PROFILE).read_bytes(),
          (source / "saves-after-run" / saves.PROFILE).read_bytes())
    progression(child, offsets, before[saves.PROFILE], after[saves.PROFILE])
    second, clone, end = archive(reload, pins, 2)
    require(clone == after == end, "Reload did not preserve the exact earned save tree")
    reload_warp(second, offsets)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("source", type=Path)
    parser.add_argument("reload", type=Path)
    parser.add_argument("host_pin")
    parser.add_argument("map_pin")
    parser.add_argument("front_pin")
    parser.add_argument("front_map_pin")
    verify(**vars(parser.parse_args()))
    print("Observed 52:1 -> 52:2 save, independent Continue and two area 46 player writes.")
