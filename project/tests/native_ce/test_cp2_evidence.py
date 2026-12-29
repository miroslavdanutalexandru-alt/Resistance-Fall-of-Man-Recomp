"""In-memory contract tests, not capture evidence. Never access a saved profile."""
from pathlib import Path
import struct
import unittest
from unittest.mock import patch

import cp2_evidence as cp


OFFSETS = (0x534c, 0x538c, 0x7428)
ORIGIN = 0x40000000
FIRST, POSITION, SECOND = (ORIGIN + n for n in OFFSETS)
HASH = "ab" * 32
OLD = "cd" * 32


def warp_rows(checkpoint=2):
    bridge, command = ORIGIN + 0x7468, ORIGIN + 0x74bc
    rows = [
        f"[warp] store AA 52 52 {cp.ACTIVE} 2",
        f"[warp] compare AA {FIRST} {cp.ACTIVE} 1 2 {FIRST} {POSITION} {SECOND}",
        f"[warp] compare AA {SECOND} {cp.ACTIVE} 2 2 {FIRST} {POSITION} {SECOND}",
        f"[warp] match AA {SECOND} {bridge}",
        f"[progress] bridge AA {bridge} {command}",
        f"[warp] position AA {command} 1 46",
    ]
    members = (135, 136)
    points = ((661.79529, 138.74055, 85.50153), (662.89264, 138.741, 87.95993))
    if checkpoint == 1:
        command = POSITION
        rows = ["[coop-route] consume 52 1 1", f"[warp] store AA 52 52 {cp.ACTIVE} 1",
                f"[warp] compare AA {FIRST} {cp.ACTIVE} 1 1 {FIRST} {POSITION} {SECOND}",
                f"[warp] match AA {FIRST} {command}", f"[warp] position AA {command} 1 45"]
        members = (123, 112)
        points = ((739.74347, 139.03400, 72.13441), (739.56354, 139.03432, 68.82094))
    for i, point in enumerate(points):
        player = 8192 + i*32768
        selected = 65536 + 144*members[i]
        coords = " ".join(map(str, struct.unpack(">3I", struct.pack(">3f", *point))))
        rows.extend([f"[warp] select AA {command} {command+68} {2-i} {selected}",
                     f"[warp] apply AA {command} {selected} 65536 {player} 4096 {coords}",
                     f"[warp] preground AA {player} 4096 {coords}",
                     f"[warp] adjusted AA {player} 4096 {coords}",
                     f"[cp-owner] spawn AA {100+i} {player} {9000+i} {i}",
                     f"[warp] returned AA {command} {player} {coords}"])
    return rows


class Evidence(unittest.TestCase):
    def test_profile_transition(self):
        blob = bytearray(0x3388)
        blob[:4] = b"IGSD"
        struct.pack_into(">II", blob, 0x2310, 52, 1)
        before = bytes(blob)
        with self.assertRaises(RuntimeError):
            cp.delta(before, blob)
        struct.pack_into(">I", blob, 0x2314, 2)
        cp.delta(before, blob)
        blob[0xca0] = 1
        with self.assertRaises(RuntimeError):
            cp.delta(before, blob)

    def test_incomplete_io(self):
        stage = Path("fixture")
        root = f"[saves] folder: {stage / 'saves'} (PS3_GAMEDATA_ROOT)"
        rows = []
        for op, action in enumerate(("LOAD", "SAVE")):
            rows.extend([root, f"[cellSaveData] {action} dir='BCUS98107_PROFILE' (new=0)",
                         f"[cellSaveData] file op={op} type=0 name='PROFILE.SAV' off=0 size=13192 buf=13192 -> 13192",
                         f"[cellSaveData] {action} complete for 'BCUS98107_PROFILE'",
                         f"[cp-io] {action} {HASH if op else OLD}"])
        front = rows[4] + "\n[coop-route] 002952CC 1 42"
        child = rows[-1]
        stdout = "\n".join(rows)
        cp.transactions(stdout, stage, front, child, OLD, HASH)
        for i in range(len(rows)):
            with self.subTest(missing=i), self.assertRaises(RuntimeError):
                cp.transactions("\n".join(rows[:i] + rows[i+1:]), stage, front, child, OLD, HASH)
        for out, menu, level in [(stdout, front.replace(OLD, HASH), child),
                                 (stdout, "\n".join(reversed(front.splitlines())), child),
                                 (stdout, front, child.replace(HASH, OLD)),
                                 (stdout.replace(HASH, OLD), front, child),
                                 (stdout.replace(OLD, HASH), front.replace(OLD, HASH), child),
                                 (stdout, front, child + "\n" + child)]:
            with self.subTest(menu=menu, level=level), self.assertRaises(RuntimeError):
                cp.transactions(out, stage, menu, level, OLD, HASH)

    def test_progress_links(self):
        trigger, less, advance = (ORIGIN + n for n in (0x72e4, 0x732c, 0x7370))
        measure = cp.MEASURE + "20 s"
        pad = "[cp-pad] 200 0 128 112"
        hit = "[cp-owner] hit AA 210 8192 9000 0"
        record, save = "[progress] record AA 1 52 2", f"[cp-io] SAVE {HASH}"
        rows = warp_rows(1) + [measure, pad, "[cp-pad] 200 1 128 128", hit,
                f"[progress] hit AA 8192 {trigger} {less} 0 51",
                f"[progress] less AA {less} {advance} 1 2", f"[progress] advance AA {advance} 2",
                f"[progress] store AA {cp.ACTIVE} 1 2", record, save, cp.FINISH]
        text = "\n".join(rows)
        cp.progression(text, OFFSETS, OLD, HASH)
        for old, new in [(pad, ""), (pad, "[cp-pad] 200 0 128 113"),
                         (pad, pad + "\n[cp-pad] 200 0 128 128"),
                         (measure + "\n" + pad, pad + "\n" + measure),
                         ("200 1 128", "199 1 128"), ("AA 210", "AA 199"), ("AA 210", "AA 999"),
                         ("AA 210", "BB 210"), (hit, ""), ("210 8192 9000 0", "210 8192 9001 0"),
                         ("210 8192 9000 0", "210 8192 9000 1"), ("hit AA 8192", "hit AA 40960"),
                         ("9001 1", "9000 1"), ("9001 1", "9001 0"), ("spawn AA 100", "spawn BB 100"),
                         ("0 51", "1 51"), ("[progress] store AA", "[progress] store BB"),
                         ("1 52 2", "0 52 2"), (str(trigger), str(trigger+4)),
                         (record + "\n" + save, save + "\n" + record),
                         (HASH, OLD), ("[progress] advance", "[progress] reset")]:
            with self.subTest(old=old), self.assertRaises(RuntimeError):
                cp.progression(text.replace(old, new), OFFSETS, OLD, HASH)

    def test_four_review_pins(self):
        pins = [f"{n:02x}" * 32 for n in range(10, 14)]
        with patch.object(cp.base, "preflight"), patch.object(cp.window, "script_offsets"), \
                patch.object(cp, "archive", side_effect=StopIteration) as archive:
            for i in range(4):
                with self.subTest(pin=i), self.assertRaises(RuntimeError):
                    cp.verify("one", "two", *pins[:i], "bad", *pins[i+1:])
            with self.assertRaises(RuntimeError):
                cp.verify("one", "two", *pins[:2], *pins[:2])
            archive.assert_not_called()
            with self.assertRaises(StopIteration):
                cp.verify("one", "two", *pins)
            reviewed = archive.call_args.args[1]
            for key, pin in zip((cp.images.HOST, "game.map", cp.base.FRONT, "frontend.map"), pins):
                self.assertEqual(reviewed[key][1], pin.upper())

    def test_reload_must_start_and_end_with_earned_tree(self):
        before, after = {cp.saves.PROFILE: OLD}, {cp.saves.PROFILE: HASH}
        with patch.object(cp.base, "preflight"), patch.object(cp.window, "script_offsets"), \
                patch.object(cp.saves, "manifest", return_value=before), patch.object(Path, "read_bytes"), \
                patch.object(cp, "delta"), patch.object(cp, "progression"), patch.object(cp, "archive") as archive:
            for start, end in ((before, after), (after, before)):
                archive.side_effect = [("", before, after), ("", start, end)]
                with self.assertRaisesRegex(RuntimeError, "earned save tree"):
                    cp.verify(Path("one"), Path("two"), OLD, HASH, "ef"*32, "12"*32)

    def test_reload_requires_intermediate_return_and_both_writes(self):
        rows = warp_rows()
        text = "\n".join(rows) + "\n" + cp.MEASURE
        cp.reload_warp(text, OFFSETS)
        for old, new in [("bridge AA", "bridge BB"), (" 1 46", " 1 45"),
                         (" 2 2 ", " 2 1 "), ("preground AA 8192", "preground AA 40960"),
                         (rows[4], rows[4].replace(str(ORIGIN+0x74bc), str(ORIGIN+0x7468))),
                         (rows[-2], ""), ("spawn AA 101", "spawn AA 99"),
                         (rows[-1], rows[-1].rsplit(" ", 1)[0] + " 0"),
                         (rows[-3], rows[-3].rsplit(" ", 1)[0] + " 0"),
                         (rows[-1], "")]:
            with self.subTest(old=old), self.assertRaises(RuntimeError):
                cp.reload_warp(text.replace(old, new), OFFSETS)
        height = rows[-1].split()[-2]
        for value in ("0", str(int(height)+1)):
            changed = text.replace(rows[-3], rows[-3].replace(height, value)).replace(
                rows[-1], rows[-1].replace(height, value))
            if value == "0":
                with self.assertRaises(RuntimeError):
                    cp.reload_warp(changed, OFFSETS)
            else:
                cp.reload_warp(changed, OFFSETS)
