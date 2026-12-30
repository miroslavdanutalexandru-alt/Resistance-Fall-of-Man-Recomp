"""Wrap the igGeomCullClip (jobmod 6dc2) driver loop's per-slot calls with the
R1_GCC_CAP capture hooks (project/tests/native_ce/r1gc_cap.h).

At 0x70E4 the loop calls 63F8 (process the slot, return 0x7100) then 6078 (put
the slot status, return 0x710C). Phase 0 goes before the 63F8 call line,
phase 1 after it, phase 2 after the 6078 call line.
Usage: r1_gcc_cap.py <spu_recomp.c> (rewritten in place)
"""
import sys

IMG = "jobmod_6dc227fd2bd4_e3378"
MARK = "/* r1_gcc_cap */"


def process(text):
    if MARK in text:
        raise SystemExit("already processed")
    lines = text.splitlines(keepends=True)
    a = [i for i, l in enumerate(lines) if f"ctx->drain_ret_pc = 0x7100; ctx->host_depth++; {IMG}_spu_func_000063F8(ctx);" in l]
    b = [i for i, l in enumerate(lines) if f"ctx->drain_ret_pc = 0x710C; ctx->host_depth++; {IMG}_spu_func_00006078(ctx);" in l]
    if not a or len(a) != len(b) or any(y != x + 3 for x, y in zip(a, b)):
        print(f"r1_gcc_cap: driver call sites not found (63F8 {a}, 6078 {b}): R1_GCC_CAP unavailable")
        return text
    for x, y in sorted(zip(a, b), reverse=True):
        ind = lines[x][:len(lines[x]) - len(lines[x].lstrip())]
        lines.insert(y + 1, f"{ind}R1GC_CAP(ctx, 2);\n")
        lines.insert(x + 1, f"{ind}R1GC_CAP(ctx, 1);\n")
        lines.insert(x, f"{ind}R1GC_CAP(ctx, 0);\n")
    out = "".join(lines)
    inc = '#include "spu_helpers.h"\n'
    if inc not in out:
        raise SystemExit("no spu_helpers.h include")
    return out.replace(inc, f'{inc}#include "r1gc_cap.h"   {MARK}\n', 1)


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    p = sys.argv[1]
    with open(p, encoding="utf-8", errors="surrogateescape", newline="") as f:
        text = f.read()
    out = process(text)
    with open(p, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write(out)
    print(f"{p}: R1_GCC_CAP hooks at 0x70E4")


if __name__ == "__main__":
    main()
