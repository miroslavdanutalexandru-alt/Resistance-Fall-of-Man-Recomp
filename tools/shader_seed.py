#!/usr/bin/env python3
"""Merge recorded shader pipelines into the shared shader list (shaderseed\\pso_seed_r1.txt).

With PORT_SHADER_RECORD=1 (launcher: Advanced > Testing (new fixes) > "Record shaders built during play") the game
appends every pipeline it had to build during play to shadercache\\pso_recorded_r1.txt. This tool merges one or more
of those files into the seed file that ships with the port; PORT_SHADER_SEED (on when the file exists) adds the seed's
pipelines to every player's start-up shader build (rsx_d3d12_backend.c psol_seed_load).

Only identifiers are accepted: each line is "<fe|game> <level> <caps> <record>", the record being the renderer's
56-byte PsoRec in hex (two shader cache keys + pipeline state). Anything else is rejected, so no shader code or game
data can end up in the shipped file.

  python tools\\shader_seed.py merge [recorded.txt ...] [--seed FILE] [--manifest pso_manifest_*3.bin ...]
  python tools\\shader_seed.py stats [--seed FILE]
  python tools\\shader_seed.py rekey KEYMAP [--seed FILE]

rekey moves the seed to new shader cache keys after a renderer change that alters the shader text: KEYMAP is
shaderscan's SHADERSCAN_KEYMAP output ("old new" key pairs from the same program and state built both ways).
Records whose keys the map does not know are kept as they are and counted.

Both print how many pipelines a fresh install can build from identifiers alone: both shader keys must be in the
offline shader scan's output (shadercache\\shaderscan_manifest.txt, made from the player's own game files); the rest
wait until the player's game compiles that shader once.
"""
import argparse
import os
import re
import struct
import sys

HEADER = "RFPSO-LIST 3 56"
REC_LEN = 56
LINE_RE = re.compile(r"^(fe|game) ([A-Za-z0-9_.-]{1,39}) ([0-9A-Fa-f]{2}) ([0-9A-Fa-f]{%d})$" % (2 * REC_LEN))
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEF_SEED = os.path.join(ROOT, "shaderseed", "pso_seed_r1.txt")
DEF_RECORDED = os.path.join(ROOT, "shadercache", "pso_recorded_r1.txt")
DEF_SCAN = os.path.join(ROOT, "shadercache", "shaderscan_manifest.txt")


class ListError(Exception):
    pass


def read_list(path, need_header):
    """[(prog, level, caps, rec_hex)] from a recorded or seed file; rejects any line that is not a record."""
    out = []
    seen_header = False
    with open(path, "r", encoding="ascii", errors="strict") as f:
        for n, raw in enumerate(f, 1):
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            if line == HEADER:
                seen_header = True
                continue
            m = LINE_RE.match(line)
            if not m:
                raise ListError("%s:%d: not a pipeline record line" % (path, n))
            prog, level, caps, rec = m.groups()
            rec = rec.upper()
            vs, ps = struct.unpack_from("<QQ", bytes.fromhex(rec))
            if not vs or not ps:
                raise ListError("%s:%d: record without shader keys" % (path, n))
            out.append((prog, level, caps.upper(), rec))
    if need_header and out and not seen_header:
        raise ListError("%s: no '%s' header line" % (path, HEADER))
    return out


def read_manifest(path):
    """Records of a pipeline manifest (pso_manifest_fe3.bin / _game3.bin), tagged with level '-'."""
    data = open(path, "rb").read()
    if len(data) < 8 or data[:5] != b"RFPSO" or data[5] != 3 or data[6] != REC_LEN:
        raise ListError("%s: not a version 3 pipeline manifest" % path)
    prog = "game" if "game" in os.path.basename(path).lower() else "fe"
    caps = "%02X" % data[7]
    out = []
    for i in range(8, len(data) - REC_LEN + 1, REC_LEN):
        rec = data[i:i + REC_LEN]
        vs, ps = struct.unpack_from("<QQ", rec)
        if vs and ps:
            out.append((prog, "-", caps, rec.hex().upper()))
    return out


def scan_keys(path):
    keys = set()
    if not path or not os.path.exists(path):
        return None
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            p = line.split()
            if len(p) == 2 and p[0] in ("H", "D") and re.match(r"^[0-9A-Fa-f]{16}\.", p[1]):
                keys.add(int(p[1][:16], 16))
    return keys


def coverage(entries, keys):
    """(buildable from identifiers + the shader scan, total) per program."""
    res = {}
    for prog, _lv, _caps, rec in entries:
        vs, ps = struct.unpack_from("<QQ", bytes.fromhex(rec))
        ok, tot = res.get(prog, (0, 0))
        res[prog] = (ok + (vs in keys and ps in keys), tot + 1)
    return res


def write_seed(path, entries):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    order = {"fe": 0, "game": 1}
    entries = sorted(entries, key=lambda e: (order[e[0]], e[1], e[2], e[3]))
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="ascii", newline="\n") as f:
        f.write(HEADER + "\n")
        f.write("# Shared shader list of the Resistance: Fall of Man PC port (PORT_SHADER_SEED). Pipelines players met\n")
        f.write("# during play: program, level, device caps, renderer pipeline record (two shader cache keys + pipeline\n")
        f.write("# state). Identifiers only; the shaders are built from each player's own game files.\n")
        f.write("# Made with tools\\shader_seed.py merge.\n")
        for e in entries:
            f.write("%s %s %s %s\n" % e)
    os.replace(tmp, path)


def merge(seed, inputs):
    """(merged entries, added count). A record keeps the level of its first appearance (the seed's own first)."""
    have = {}
    for e in seed:
        have.setdefault((e[0], e[2], e[3]), e)
    added = 0
    for e in inputs:
        k = (e[0], e[2], e[3])
        if k not in have:
            have[k] = e
            added += 1
    return list(have.values()), added


def print_stats(entries, scan_path):
    levels = {}
    for prog, lv, _c, _r in entries:
        levels[(prog, lv)] = levels.get((prog, lv), 0) + 1
    for (prog, lv), n in sorted(levels.items()):
        print("  %-4s %-12s %5d" % (prog, lv, n))
    keys = scan_keys(scan_path)
    if keys is None:
        print("coverage: no shader scan output (%s); run the launcher's shader scan first" % scan_path)
        return
    cov = coverage(entries, keys)
    ok = sum(v[0] for v in cov.values())
    tot = sum(v[1] for v in cov.values())
    for prog, (o, t) in sorted(cov.items()):
        print("coverage %-4s: %d of %d pipelines (%.1f%%) buildable from identifiers + the player's game files"
              % (prog, o, t, 100.0 * o / t if t else 0.0))
    if tot:
        print("coverage all : %d of %d (%.1f%%); the other %d wait until the player's game compiles their shader once"
              % (ok, tot, 100.0 * ok / tot, tot - ok))


def read_keymap(path):
    """{old: new} from shaderscan's SHADERSCAN_KEYMAP file; an old key mapped two ways is dropped."""
    m, bad = {}, set()
    with open(path, "r", encoding="ascii") as f:
        for line in f:
            p = line.split()
            if len(p) != 2:
                continue
            a, b = int(p[0], 16), int(p[1], 16)
            if m.get(a, b) != b:
                bad.add(a)
            m[a] = b
    for a in bad:
        del m[a]
    return m, len(bad)


def rekey(entries, kmap):
    """(entries with mapped keys, stats). The rest of each record (pipeline state) is unchanged."""
    out, st = [], {"vs_mapped": 0, "vs_changed": 0, "ps_mapped": 0, "ps_changed": 0, "both_mapped": 0}
    for prog, lv, caps, rec in entries:
        raw = bytearray(bytes.fromhex(rec))
        vs, ps = struct.unpack_from("<QQ", raw)
        nv, np_ = kmap.get(vs), kmap.get(ps)
        st["vs_mapped"] += nv is not None
        st["ps_mapped"] += np_ is not None
        st["both_mapped"] += nv is not None and np_ is not None
        st["vs_changed"] += nv is not None and nv != vs
        st["ps_changed"] += np_ is not None and np_ != ps
        struct.pack_into("<QQ", raw, 0, vs if nv is None else nv, ps if np_ is None else np_)
        out.append((prog, lv, caps, raw.hex().upper()))
    return out, st


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    m = sub.add_parser("merge", help="merge recorded files into the seed file")
    m.add_argument("recorded", nargs="*", help="recorded files (default: shadercache\\pso_recorded_r1.txt)")
    m.add_argument("--manifest", nargs="*", default=[], help="also take every record of these pso_manifest_*3.bin")
    m.add_argument("--seed", default=DEF_SEED)
    m.add_argument("--scan", default=DEF_SCAN, help="shaderscan_manifest.txt for the coverage line")
    m.add_argument("--dry-run", action="store_true")
    s = sub.add_parser("stats", help="per-level counts and coverage of the seed file")
    s.add_argument("--seed", default=DEF_SEED)
    s.add_argument("--scan", default=DEF_SCAN)
    r = sub.add_parser("rekey", help="move the seed file to new shader cache keys (shaderscan SHADERSCAN_KEYMAP file)")
    r.add_argument("keymap")
    r.add_argument("--seed", default=DEF_SEED)
    r.add_argument("--scan", default=DEF_SCAN)
    r.add_argument("--dry-run", action="store_true")
    a = ap.parse_args(argv)
    try:
        seed = read_list(a.seed, True) if os.path.exists(a.seed) else []
        if a.cmd == "stats":
            print("%s: %d pipelines" % (a.seed, len(seed)))
            print_stats(seed, a.scan)
            return 0
        if a.cmd == "rekey":
            kmap, amb = read_keymap(a.keymap)
            out, st = rekey(seed, kmap)
            out, _ = merge([], out)
            print("%s: %d key pairs (%d ambiguous, dropped)" % (a.keymap, len(kmap), amb))
            print("%d pipelines: vertex key known %d (changed %d), pixel key known %d (changed %d), both known %d; %d after"
                  " removing duplicates" % (len(seed), st["vs_mapped"], st["vs_changed"], st["ps_mapped"], st["ps_changed"],
                                            st["both_mapped"], len(out)))
            if not a.dry_run:
                write_seed(a.seed, out)
            print_stats(out, a.scan)
            return 0
        files = a.recorded or ([DEF_RECORDED] if os.path.exists(DEF_RECORDED) else [])
        if not files and not a.manifest:
            print("nothing to merge: no recorded file given and %s does not exist" % DEF_RECORDED)
            return 1
        inputs = []
        for p in files:
            got = read_list(p, False)
            print("%s: %d records" % (p, len(got)))
            inputs += got
        for p in a.manifest:
            got = read_manifest(p)
            print("%s: %d records" % (p, len(got)))
            inputs += got
    except (ListError, OSError, UnicodeDecodeError) as e:
        print("error: %s" % e, file=sys.stderr)
        return 2
    merged, added = merge(seed, inputs)
    print("%s: %d pipelines before, %d added, %d now" % (a.seed, len(seed), added, len(merged)))
    if not a.dry_run:
        write_seed(a.seed, merged)
    print_stats(merged, a.scan)
    return 0


if __name__ == "__main__":
    sys.exit(main())
