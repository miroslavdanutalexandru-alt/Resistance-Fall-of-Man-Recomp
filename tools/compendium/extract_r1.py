"""Resistance: Fall of Man -> out/r1/compendium.json + out/r1/img/*.png

Everything comes from the player's game.psarc:
  built/localization/intel_loc_text_tags.<lang>.pkg   intel strings (IGHW text table, 8-byte entries)
  built/localization/core_text_tags.<lang>.pkg        HUD/tutorial strings (fire hints)
  built/anark/intel/intel.ig                          intel menu scene: text-ref table (sec 0x20720) +
                                                      Lua 5.0 scripts (sec 0x20730) holding the tables
  built/anark/intel/images/texturebank_N.bnk(h)       the sketches/photos (SetImageTexture(N))
"""
import argparse
import re
import struct
import sys
from pathlib import Path

from common import Psarc, text_table, ighw_sections, parse_tex_records, decode_tex, fmt_name, save_png, write_json
from r1_anark import intel_tables, text_refs, _emulate, find_proto, chunks

PSARC = str(Path(__file__).resolve().parents[2] / "gamefiles" / "PS3_GAME" / "USRDIR" / "game.psarc")

# R1 font glyphs (PUA-like codepoints in U+0A0A..0A25), see project/stubs.cpp s_glyph_map
GLYPHS = {0x0A0A: "L2", 0x0A0B: "R2", 0x0A12: "Left Stick", 0x0A16: "Right Stick", 0x0A17: "Up", 0x0A18: "Down",
          0x0A19: "Left", 0x0A1A: "Right", 0x0A1B: "Triangle", 0x0A1C: "R1", 0x0A1D: "L1", 0x0A1E: "R2",
          0x0A1F: "Circle", 0x0A20: "Cross", 0x0A21: "R3", 0x0A22: "L2", 0x0A23: "Square", 0x0A24: "Right",
          0x0A25: "Up"}
# R1's English font remaps typographic punctuation onto Latin-1 codepoints
PUNCT = {"\u00b9": "\u2013", "\u00bc": "\u201c", "\u00bd": "\u201d", "\u00bb": "\u2019"}


def clean(s):
    if s is None:
        return None
    s = "".join(("[%s]" % GLYPHS[ord(c)]) if ord(c) in GLYPHS else PUNCT.get(c, c) for c in s)
    return s.replace("\r\n", "\n").strip()


def bank_images(ps, n):
    """texturebank_n -> list of (rgba, record)."""
    hdr = ps.read("built/anark/intel/images/texturebank_%d.bnkh" % n)
    dat = ps.read("built/anark/intel/images/texturebank_%d.bnk" % n)
    if not hdr or not dat:
        return []
    secs = ighw_sections(dat)
    base = secs[0x5400][0][0] if 0x5400 in secs else 0
    out = []
    for r in parse_tex_records(hdr, 0x5300):
        img = decode_tex(dat[base + r["offset"]:], r["w"], r["h"], r["gcm"], r["pitch"])
        if img is not None:
            out.append((img, r))
    return out


def date_of(text):
    """Leading date/time header of a diary fragment, if any."""
    for line in text.split("\n")[:3]:
        m = re.search(r"(\d{1,2}[./-]\d{1,2}[./-]\d{2,4}|\d{1,2}(st|nd|rd|th)? ?\w+\.? ?,? ?'?\d{2,4}|"
                      r"(January|February|March|April|May|June|July|August|September|October|November|December)"
                      r" \d{1,2}\w*,? \d{4}|Day \d+)", line)
        if m:
            return m.group(0).strip()
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--psarc", default=PSARC)
    ap.add_argument("--lang", default="e")
    ap.add_argument("--out", default=str(Path(__file__).parent / "out" / "r1"))
    a = ap.parse_args()
    out = Path(a.out)
    ps = Psarc(a.psarc)

    txt = {}
    for nm in ("intel_loc", "core"):
        b = ps.read("built/localization/%s_text_tags.%s.pkg" % (nm, a.lang))
        for k, s, *_ in text_table(b):
            txt.setdefault(k, s)
    core = text_table(ps.read("built/localization/core_text_tags.%s.pkg" % a.lang))
    ig = ps.read("built/anark/intel/intel.ig")
    refs = text_refs(ig)
    it, tt = intel_tables(ig)

    def ref(v):
        if not isinstance(v, float) or not 0 <= v < len(refs):
            return None, None
        k = refs[int(v)]
        return k, clean(txt.get(k))

    items = None
    loc = None
    for o, f in chunks(ig):
        p = find_proto(f, lambda g: "intelItemData" in g.consts and len(g.consts) > 50)
        if p and items is None:
            items = _emulate(p, ["intelItemData"])["intelItemData"]
        if "LocationsImageHandler" in str(f.source):
            loc = _emulate(f.protos[0], ["imageTable"])["imageTable"]

    img_dir = out / "img"
    saved = {}

    def image(bank, idx=0, kind=""):
        key = (bank, idx)
        if key in saved:
            return saved[key]
        imgs = bank_images(ps, bank)
        if idx >= len(imgs):
            return None
        rgba, r = imgs[idx]
        fn = "%s_bank%03d_%d.png" % (kind, bank, idx)
        save_png(rgba, img_dir / fn)
        saved[key] = {"file": "img/" + fn, "source": "built/anark/intel/images/texturebank_%d.bnk" % bank,
                      "record": idx, "w": r["w"], "h": r["h"], "format": fmt_name(r["gcm"])}
        return saved[key]

    # hint strings from core text that name a weapon
    def hints_for(names):
        hs = []
        for k, s, *_ in core:
            cs = clean(s)
            if not cs or len(cs) > 400 or cs.startswith("Picked up") or re.search(r"(Kills|Accuracy|Shots Fired|Thrown)$", cs):
                continue
            if any(n.lower() in cs.lower() for n in names) and cs.lower() not in [n.lower() for n in names]:
                hs.append({"key": "%06x" % k, "text": cs})
        return hs

    def stat_labels(names):
        return [{"key": "%06x" % k, "text": clean(s)} for k, s, *_ in core
                if any(clean(s) == "%s %s" % (n, suf) for n in names for suf in ("Kills", "Accuracy", "Shots Fired", "Thrown"))]

    # Known data quirk: the carbine entry asks for texture 17 (a notebook page); bank 2 is the carbine sketch
    # and no other entry uses it.
    WEAPON_IMG_FIX = {17: 2}
    ALIASES = {"M5A2 Carbine": ["Carbine", "M5A2"], "Rossmore 236": ["Rossmore", "shotgun"], "Reapers": ["Reaper"],
               "Frag Grenade": ["Frag"], "Air-Fuel Grenade": ["Air-Fuel"], "Hedgehog": ["Hedgehog"],
               "Backlash Grenade": ["Backlash"], "XR-005 Hailstorm": ["Hailstorm"], "L11-2 Dragon": ["Dragon"],
               "L23 Fareye": ["Fareye"], "XR-003 Sapper": ["Sapper"], "L209 LAARK": ["LAARK"]}

    def entry(t, n, e, kind):
        dk, desc = ref(e.get(3))
        nk, name = ref(e.get(5))
        tex = int(e[4]) if isinstance(e.get(4), float) else None
        d = {"id": n, "name": name, "name_key": "%06x" % nk if nk is not None else None,
             "description": desc, "description_key": "%06x" % dk if dk is not None else None}
        if tex is not None:
            fixed = WEAPON_IMG_FIX.get(tex, tex) if kind == "weapon" else tex
            d["image"] = image(fixed, 0, kind)
            d["image_texture_index"] = tex
            if fixed != tex:
                d["image_note"] = "game data points at texture %d (not a weapon sketch); bank %d used instead" % (tex, fixed)
        return d

    weapons, enemies, vehicles = [], [], []
    for n in sorted(it.get(1, {})):
        w = entry(1, n, it[1][n], "weapon")
        names = [w["name"]] + ALIASES.get(w["name"], [])
        w["hints"] = hints_for(names)
        w["stat_labels"] = stat_labels(names)
        weapons.append(w)
    for n in sorted(it.get(2, {})):
        enemies.append(entry(2, n, it[2][n], "enemy"))
    for n in sorted(it.get(3, {})):
        vehicles.append(entry(3, n, it[3][n], "vehicle"))

    # levels: intelItemData keys 2..12 <-> chapter titles (refs 174..184) and locations (refs 311..321)
    chapter_refs = [i for i in range(len(refs)) if txt.get(refs[i]) == "OPERATION: DELIVERANCE"]
    location_refs = [i for i in range(len(refs)) if txt.get(refs[i]) == "York"]
    levels = {}
    for L in sorted(items or {}):
        c = ref(float(chapter_refs[0] + L - 2))[1] if chapter_refs else None
        lo = ref(float(location_refs[0] + L - 2))[1] if location_refs else None
        photos = []
        for k in sorted(loc or {}):
            if k // 10 == L and isinstance(loc[k], dict) and isinstance(loc[k].get(1), float):
                photos.append(image(int(loc[k][1]), 0, "level"))
        levels[L] = {"level": L, "chapter": c, "location": lo, "photos": [p for p in photos if p]}

    intel = []
    trans = (tt or {}).get(4, {})
    for L in sorted(items or {}):
        for slot in sorted(items[L]):
            e = items[L][slot]
            if not isinstance(e, dict):
                continue
            tk, title = ref(e.get(1))
            pickup = int(e[2])
            idx = int(trans.get(pickup, pickup))
            row = it.get(4, {}).get(idx)
            parts = []
            if row:
                for i in sorted(row):
                    if i >= 3:
                        k, s = ref(row[i])
                        if s:
                            parts.append({"key": "%06x" % k, "text": s})
            text = "\n\n".join(p["text"] for p in parts)
            intel.append({"level": L, "chapter": levels[L]["chapter"], "location": levels[L]["location"],
                          "slot": slot, "pickup_id": pickup, "intel_index": idx, "title": title,
                          "title_key": "%06x" % tk if tk is not None else None, "date": date_of(text),
                          "template": row[2][1] if row and isinstance(row.get(2), tuple) else None,
                          "slide": int(row[1]) if row and isinstance(row.get(1), float) else None,
                          "parts": parts, "text": text})

    # document backgrounds (banks 17..50, 106..109): exported as a gallery; per-slide assignment lives in the
    # Anark scene graph and is not decoded yet.
    gallery = []
    for b in list(range(17, 51)) + [106, 107, 108, 109]:
        for i, _ in enumerate(bank_images(ps, b)):
            g = image(b, i, "doc")
            if g:
                gallery.append(g)

    comp = {"game": "Resistance: Fall of Man", "lang": a.lang, "weapons": weapons, "enemies": enemies,
            "vehicles": vehicles, "levels": list(levels.values()), "intel": intel, "document_art": gallery,
            "stats": None, "stats_note": "No readable weapon stat table found in R1 (compiled into game.wad/EBOOT)."}
    write_json(out / "compendium.json", comp)
    print("weapons %d enemies %d vehicles %d intel %d images %d" % (len(weapons), len(enemies), len(vehicles),
                                                                     len(intel), len(saved)))


if __name__ == "__main__":
    sys.exit(main())
