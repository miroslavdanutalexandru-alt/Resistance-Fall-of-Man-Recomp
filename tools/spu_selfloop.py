#!/usr/bin/env python3
"""SPU lifter post pass: computed branches that stay inside the function.

Software-pipelined SPU loops often end with `selb` + `bi`: the next target is
either the loop head (often the function's own entry) or the exit. The lifter
emits every `bi` as "write all cached registers back, return to the trampoline,
look the target up, call it, reload all registers" -- per iteration. This pass
puts a switch in front of each such branch: a target that is the function's own
entry or one of its labels is reached with a plain goto, registers stay in
locals. Anything else falls through to the original trampoline return.

Runtime switch: g_spu_selfloop (env SPU_SELFLOOP=0 turns it off).
Idempotent (marker comment). Usage: spu_selfloop.py <spu_recomp.c>...
"""
import re
import sys

MARK = "/* spu_selfloop */"
FUNC = re.compile(r'^void (\w+_spu_func_([0-9A-Fa-f]{8}))\(spu_context\* ctx\) \{\s*$')
LABEL = re.compile(r'^(loc_([0-9A-Fa-f]{8})):')
LOAD = re.compile(r'^\s+u128 S_\d+ = ctx->gpr\[\d+\];\s*$')
GRP = re.compile(r'^\s+if \(__builtin_expect\(g_spu_grp_entry != 0, 0\)\)')
BI = re.compile(r'^(\s*)\{ _SWB; ctx->pc = (S_\d+)\._u32\[0\]; g_spu_trampoline_fn = spu_indirect_branch; return; \}\s*$')


def process(lines):
    out, i, n_sites, n_funcs = [], 0, 0, 0
    while i < len(lines):
        m = FUNC.match(lines[i])
        if not m:
            out.append(lines[i]); i += 1; continue
        j = i + 1
        while j < len(lines) and lines[j].rstrip() != "}":
            j += 1
        body = lines[i + 1:j]
        if not any(BI.match(l) for l in body):
            out.extend(lines[i:j]); i = j; continue
        entry = int(m.group(2), 16) & 0x3FFFC
        labels = {}
        for l in body:
            lm = LABEL.match(l)
            if lm:
                labels[int(lm.group(2), 16) & 0x3FFFC] = lm.group(1)
        # top label after the register loads (and the group-entry switch)
        k = 0
        while k < len(body) and LOAD.match(body[k]):
            k += 1
        if k < len(body) and GRP.match(body[k]):
            k += 1
        new = body[:k]
        if entry not in labels:
            new.append("loc_self_top: ;\n")
            labels[entry] = "loc_self_top"
        for l in body[k:]:
            bm = BI.match(l)
            if bm:
                ind, reg = bm.group(1), bm.group(2)
                cases = " ".join(f"case 0x{a:05X}u: goto {name};" for a, name in sorted(labels.items()))
                new.append(f"{ind}if (g_spu_selfloop) {{ {MARK} switch ({reg}._u32[0] & 0x3FFFCu) {{ {cases} default: break; }} }}\n")
                n_sites += 1
            new.append(l)
        out.append(lines[i])
        out.extend(new)
        n_funcs += 1
        i = j
    return out, n_sites, n_funcs


def main():
    for path in sys.argv[1:]:
        with open(path, encoding="utf-8", errors="surrogateescape") as f:
            lines = f.readlines()
        if any(MARK in l for l in lines):
            print(f"{path}: already done"); continue
        out, ns, nf = process(lines)
        if ns:
            # declaration once, after the includes
            for idx, l in enumerate(out):
                if not l.startswith("#include") and idx and out[idx - 1].startswith("#include"):
                    out.insert(idx, "extern int g_spu_selfloop;   /* spu_selfloop.py */\n")
                    break
        with open(path, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
            f.writelines(out)
        print(f"{path}: {ns} branch sites in {nf} functions")


if __name__ == "__main__":
    main()
