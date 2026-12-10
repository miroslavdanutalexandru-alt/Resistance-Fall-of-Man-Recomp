"""R1: recover the intel menu tables from the Anark intel.ig scripts (Lua 5.0 bytecode) by symbolic execution.

intel_table[type][n] = {slide, template, text ref..., title ref} where refs index the .ig's text-reference
section (0x20720: u32 count, then u32 {u8 kind=4, u24 text key}). type: 1 weapons, 2 chimera, 3 vehicles, 4 intel.
intel_translation_table[type][pickup number] = n.
"""
from lua50 import Reader, decode, OPS, MAXSTACK, chunks

INDEX = {"WEAPONS_INDEX": 1, "CHIMERA_INDEX": 2, "VEHICLE_INDEX": 3, "INTEL_INDEX": 4}


def _emulate(f, root_names):
    """Run straight-line code of f; returns {root name: {type: {n: value}}} for SETTABLEs into tracked tables."""
    R = {}
    out = {nm: {} for nm in root_names}
    k = lambda x: f.consts[x - MAXSTACK] if x >= MAXSTACK else R.get(x)  # noqa
    for ins in f.code:
        op, a, b, c, bx = decode(ins)
        nm = OPS[op] if op < len(OPS) else None
        if nm == "LOADK":
            R[a] = f.consts[bx]
        elif nm == "MOVE":
            R[a] = R.get(b)
        elif nm == "NEWTABLE":
            R[a] = {}
        elif nm == "GETTABLE":
            key = k(c)
            src = R.get(b)
            if b == 0 and isinstance(key, str):
                if key in INDEX:
                    R[a] = float(INDEX[key])
                elif key in root_names:
                    R[a] = ("root", key)
                elif key == "intel_template":
                    R[a] = ("tpl",)
                else:
                    R[a] = ("self", key)
            elif isinstance(src, tuple) and src[0] == "root":
                R[a] = ("sub", src[1], key)
            elif isinstance(src, tuple) and src[0] == "tpl":
                R[a] = ("template", int(key) if isinstance(key, float) else key)
            else:
                R[a] = None
        elif nm == "SETLIST" or nm == "SETLISTO":
            t = R.get(a)
            if isinstance(t, dict):
                n = (bx % 32) + 1
                base = bx - bx % 32
                for i in range(1, n + 1):
                    t[base + i] = R.get(a + i)
        elif nm == "SETTABLE":
            t = R.get(a)
            key, val = k(b), k(c)
            if isinstance(t, tuple) and t[0] == "root" and isinstance(key, float):
                out[t[1]][int(key)] = val
            elif isinstance(t, tuple) and t[0] == "sub" and isinstance(key, float):
                out[t[1]].setdefault(int(t[2]) if isinstance(t[2], float) else t[2], {})[int(key)] = val
            elif isinstance(t, dict):
                t[key] = val
        elif nm in ("CALL", "SELF", "GETGLOBAL", "GETUPVAL", "ADD", "SUB", "MUL", "DIV", "POW", "UNM", "CONCAT"):
            R[a] = None
    return out


def find_proto(f, pred):
    if pred(f):
        return f
    for p in f.protos:
        r = find_proto(p, pred)
        if r:
            return r
    return None


def intel_tables(ig):
    """-> (intel_table, translation_table) from an intel.ig."""
    it = tt = None
    for o, f in chunks(ig):
        p = find_proto(f, lambda g: "intel_table" in g.consts and "template2TextBox" in g.consts)
        if p and it is None:
            it = _emulate(p, ["intel_table"])["intel_table"]
        q = find_proto(f, lambda g: "intel_translation_table" in g.consts and len(g.consts) > 20 and
                       "Trouble in looking up translation table\n" not in g.consts)
        if q and tt is None:
            tt = _emulate(q, ["intel_translation_table"])["intel_translation_table"]
    return it, tt


def text_refs(ig):
    """The .ig text-reference section (0x20720): list of text keys (24-bit) by index."""
    import struct
    from common import ighw_sections
    s = ighw_sections(ig).get(0x20720)
    if not s:
        return []
    off = s[0][0]
    n = struct.unpack_from(">I", ig, off)[0]
    return [struct.unpack_from(">I", ig, off + 4 + 4 * i)[0] & 0xFFFFFF for i in range(n)]
