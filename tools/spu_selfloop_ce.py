#!/usr/bin/env python3
"""SPU self-loop pass for CE plain relifts (spu_regen output).

The CE lifter keeps guest registers in ctx->gpr and emits every computed
branch as "ctx->pc = <target>; g_spu_trampoline_fn = spu_indirect_branch;
return;". A software-pipelined loop whose `bi` goes back to its own function
entry therefore leaves the function, takes a drain step, runs the full
resolver and calls the same function again -- once per iteration. OLD R1 loops
with a goto (tools/spu_selfloop.py on the old lifter's output).

This pass puts a guard in front of each such site: when the target is the
function's own entry and spu_sl_ok() (ce_spu_selfloop.h) proves the drain step
plus resolver would only call this function again, it jumps back to the top
of the function instead. Registers already live in ctx->gpr, so the state
the function restarts with is the state the call would see.

Runtime switch: SPU_SELFLOOP=0 (env) turns the guard off.
Usage: spu_selfloop_ce.py <in spu_recomp.c> <out spu_recomp.c>
"""
import re
import sys

MARK = "/* spu_selfloop_ce */"
FUNC = re.compile(r'^void (\w+_spu_func_([0-9A-Fa-f]{8}))\(spu_context\* ctx\) \{\s*$')
SITE = re.compile(r'ctx->pc = (ctx->gpr\[(\d+)\]\._u32\[0\]|0x([0-9A-Fa-f]+)u); '
                  r'g_spu_trampoline_fn = spu_indirect_branch; return;')
# Entries the resolver treats specially, besides spu_sl_ok's range test:
# 0xA00 (policy entry trace) and 0x4A40 (LBP job-done HLE) -- never guarded.
SPECIAL = {0xA00, 0x4A40}
LABEL = "spu_sl_top"


def guardable(entry):
    return 0x3000 <= entry < 0x3FF00 and entry not in SPECIAL and not entry & 3


def process(text):
    lines = text.splitlines(keepends=True)
    out, i, sites, funcs = [], 0, 0, 0
    while i < len(lines):
        m = FUNC.match(lines[i])
        if not m:
            out.append(lines[i]); i += 1; continue
        j = i + 1
        while j < len(lines) and lines[j].rstrip("\r\n") != "}":
            j += 1
        if j == len(lines):
            raise SystemExit(f"unterminated function {m.group(1)}")
        name, entry = m.group(1), int(m.group(2), 16)
        body = lines[i + 1:j]
        n = 0
        if guardable(entry):
            new = []
            for l in body:
                def repl(sm):
                    nonlocal n
                    if sm.group(3) is not None:
                        if int(sm.group(3), 16) & 0x3FFFF != entry:
                            return sm.group(0)
                        tgt = f"0x{int(sm.group(3), 16):X}u"
                    else:
                        tgt = sm.group(1)
                    start = sm.start()
                    prev = l[:start].rstrip()
                    if prev and prev[-1] not in "{};":
                        raise SystemExit(f"{name}: unexpected site context: {l.strip()[:120]}")
                    n += 1
                    return (f"{{ if (spu_sl_ok(ctx, {tgt}, 0x{entry:05X}u, {name})) goto {LABEL}; "
                            f"{sm.group(0)} }}")
                new.append(SITE.sub(repl, l))
            body = new
        out.append(lines[i])
        if n:
            out.append(f"{LABEL}: ;\n")
            sites += n; funcs += 1
        out.extend(body)
        i = j
    return "".join(out), sites, funcs


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    src, dst = sys.argv[1], sys.argv[2]
    with open(src, encoding="utf-8", errors="surrogateescape", newline="") as f:
        text = f.read()
    if MARK in text:
        raise SystemExit(f"{src}: already processed")
    body, sites, funcs = process(text)
    if sites:
        inc = '#include "spu_helpers.h"'
        if inc not in body:
            raise SystemExit(f"{src}: no spu_helpers.h include")
        body = body.replace(inc, f'{inc}\n#include "ce_spu_selfloop.h"   {MARK}', 1)
    with open(dst, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write(body)
    print(f"{src}: {sites} self-loop sites in {funcs} functions")


if __name__ == "__main__":
    main()
