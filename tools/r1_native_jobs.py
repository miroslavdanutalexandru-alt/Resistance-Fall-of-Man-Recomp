#!/usr/bin/env python3
"""R1 native SPU job kernels for CE plain relifts (after tools/spu_selfloop_ce.py).

R1's York-hot SPU job loops (jobmod eC080 / eC400 audio DSP: 0x12940 / 0x12F40
a software-pipelined 4-lane biquad IIR, 0x12200 / 0x12780 a fixed-point
resampler with linear interpolation) are straight-line functions whose only
exit is the computed branch back to their own entry (loop) or out (done). The
plain lift keeps every SPU register in ctx->gpr (a union, so each op is a load
and a store through ctx) and leaves the function once per iteration.

For each picked function this pass emits a native kernel NAME_r1nj: the same
ops in the same order (so the same rounding: the same spu_helpers.h inlines,
compiled in the same translation unit with the same flags) on registers held
in locals for the whole loop, local store accessed through the hoisted base
(r1nj_ld / r1nj_st in r1_native_jobs.h, same bytes as spu_ls_read128 / write128),
looping in place while spu_sl_ok() (ce_spu_selfloop.h, the tested self-loop
guard, which also keeps steps / dbg_recent) proves the drain step plus resolver
would only call this function again. Registers are written back once, at exit,
followed by the lifted exit (pc + spu_indirect_branch trampoline).

The lifted function gains a gate at its top (outside the self-loop label):
    if (r1nj_on(BIT, ctx)) { NAME_r1nj(ctx); return; }
r1nj_on() declines (nothing written, the lifted body runs) unless the kernel's
bit is in R1_NATIVE_JOBS (hex mask, read once; default 0x107 in ce_spu.cmake) and no
local-store diagnostic is armed (g_spu_ls_rdiag / g_spu_ls_wdiag == 0).

A function qualifies only if, after `spu_sl_top: ;`, every statement up to its
single self-loop site is a register assignment from SPU op helpers / LS reads,
an LS write, or a comment, and nothing reachable follows the site (no label).
Anything else: the pass refuses that pick (build error), so a relift that
changes shape cannot silently get a wrong kernel.

Usage: r1_native_jobs.py <in spu_recomp.c> <out spu_recomp.c> <entry>:<bit> ...
       r1_native_jobs.py --scan <spu_recomp.c>    (list qualifying functions)
"""
import re
import sys

MARK = "/* r1_native_jobs */"
FUNC = re.compile(r'^void (\w+_spu_func_([0-9A-Fa-f]{8}))\(spu_context\* ctx\) \{\s*$')
GPR = re.compile(r"ctx->gpr\[(\d+)\]")
ASSIGN = re.compile(r"^ctx->gpr\[(\d+)\] = (.*);$")
STORE = re.compile(r"^spu_ls_write128\(ctx, (.*)\);$")
COMMENT = re.compile(r"^/\*[^*]*\*/;$")
SITE = re.compile(r"^\{ if \(spu_sl_ok\(ctx, ctx->gpr\[(\d+)\]\._u32\[0\], 0x([0-9A-F]+)u, (\w+)\)\) "
                  r"goto spu_sl_top; ctx->pc = ctx->gpr\[\1\]\._u32\[0\]; "
                  r"g_spu_trampoline_fn = spu_indirect_branch; return; \}$")
LABEL = re.compile(r"^\w+:")
# Only pure SPU op helpers may appear in a kernel expression.
CALL = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
BAD = re.compile(r"^spu_(rdch|wrch|rchcnt|stop|halt|unsupported|indirect|trace|drain|link|img|lifted|"
                 r"dma|mfc|sl_ok|ls_write|hop)")


def _expr_ok(e):
    t = GPR.sub("R", e).replace("spu_ls_read128(ctx, ", "spu_ls_read128(")
    if re.search(r"\bctx\b", t):
        return False
    for c in CALL.findall(t):
        if not c.startswith("spu_") or BAD.match(c):
            return False
    return True


def _analyse(name, entry, body):
    """body: lines after the function header up to (not incl.) the closing brace.
    Returns (stmts, site_reg) or raises ValueError(reason)."""
    stmts = [l.strip() for l in body]
    if not stmts or stmts[0] != "spu_sl_top: ;":
        raise ValueError("no self-loop label first")
    out, site = [], None
    for k, s in enumerate(stmts[1:], 1):
        if not s:
            continue
        if site is not None:
            if LABEL.match(s):
                raise ValueError(f"label after the exit: {s[:60]}")
            continue
        m = SITE.match(s)
        if m:
            if int(m.group(2), 16) != entry or m.group(3) != name:
                raise ValueError("site for another entry")
            site = int(m.group(1))
            continue
        if COMMENT.match(s):
            continue
        m = ASSIGN.match(s)
        if m and _expr_ok(m.group(2)):
            out.append(("set", int(m.group(1)), m.group(2)))
            continue
        m = STORE.match(s)
        if m and _expr_ok(m.group(1)) and re.fullmatch(r".*, ctx->gpr\[\d+\]", m.group(1)):
            out.append(("st", None, m.group(1)))
            continue
        raise ValueError(f"unsupported statement: {s[:80]}")
    if site is None:
        raise ValueError("no self-loop site")
    return out, site


def _loc(e):
    e = GPR.sub(lambda m: "r" + m.group(1), e)
    return e.replace("spu_ls_read128(ctx, ", "r1nj_ld(_ls, ")


def _kernel(name, entry, stmts, site):
    regs, written = set(), set()
    for kind, d, e in stmts:
        regs |= {int(x) for x in GPR.findall(e)}
        if kind == "set":
            regs.add(d); written.add(d)
    regs |= {0, site}
    rs = sorted(regs)
    o = [f"static void {name}_r1nj(spu_context* ctx)\n{{\n",
         "    uint8_t* const _ls = ctx->ls;\n"]
    o += [f"    u128 r{r} = ctx->gpr[{r}];\n" for r in rs]
    o.append("    for (;;) {\n")
    for kind, d, e in stmts:
        if kind == "set":
            o.append(f"        r{d} = {_loc(e)};\n")
        else:
            a, v = e.rsplit(", ", 1)
            o.append(f"        r1nj_st(_ls, {_loc(a)}, {_loc(v)});\n")
    if 0 in written:
        o.append("        ctx->gpr[0] = r0;\n")   # spu_sl_ok reads the link register
    o.append(f"        if (spu_sl_ok(ctx, r{site}._u32[0], 0x{entry:05X}u, {name})) continue;\n")
    o += [f"        ctx->gpr[{r}] = r{r};\n" for r in sorted(written)]
    o.append(f"        ctx->pc = r{site}._u32[0]; g_spu_trampoline_fn = spu_indirect_branch; return;\n")
    o.append("    }\n}\n")
    return "".join(o), len(stmts)


# Direct-goto loops (no indirect back-edge, so the self-loop pass leaves them
# alone; eC400 0xCC78): labels, conditional / plain gotos to those labels and
# one SPU_RET exit. Each label's interrupt check is the only way out besides
# SPU_RET; it is a no-op while ctx->int_enable is 0, which nothing in such a
# body can change, so the gate requires int_enable == 0 and the kernel drops
# the checks.
GLABEL = re.compile(r"^(loc_[0-9A-F]{8}):$")
GCHECK = re.compile(r"^if \(ctx->int_enable && \(ctx->event_status & ctx->event_mask\)\) \{ ctx->pc = 0x([0-9A-F]+); "
                    r"g_spu_trampoline_fn = (\w+)_spu_func_([0-9A-F]{8}); return; \}$")
GCOND = re.compile(r"^if \(ctx->gpr\[(\d+)\]\._u32\[0\] (==|!=) 0\) goto (loc_[0-9A-F]{8});$")
GGOTO = re.compile(r"^goto (loc_[0-9A-F]{8});$")


def _analyse_goto(name, entry, body):
    """Returns the statement list for a direct-goto loop or raises ValueError."""
    image = name.rsplit("_spu_func_", 1)[0]
    stmts = [l.strip() for l in body if l.strip()]
    out, labels, targets, rets, prev_label = [], set(), set(), 0, None
    for s in stmts:
        if prev_label is not None:
            m = GCHECK.match(s)
            if not m or m.group(2) != image or int(m.group(1), 16) != int(m.group(3), 16) \
                    or f"loc_{m.group(3)}" != prev_label:
                raise ValueError(f"label {prev_label} without its interrupt check")
            prev_label = None
            continue
        m = GLABEL.match(s)
        if m:
            labels.add(m.group(1)); out.append(("label", None, m.group(1))); prev_label = m.group(1)
            continue
        if COMMENT.match(s):
            continue
        m = GCOND.match(s)
        if m:
            targets.add(m.group(3)); out.append(("if", int(m.group(1)), (m.group(2), m.group(3))))
            continue
        m = GGOTO.match(s)
        if m:
            targets.add(m.group(1)); out.append(("goto", None, m.group(1)))
            continue
        if s == "SPU_RET(ctx);":
            rets += 1; out.append(("ret", None, None))
            continue
        m = ASSIGN.match(s)
        if m and _expr_ok(m.group(2)):
            out.append(("set", int(m.group(1)), m.group(2)))
            continue
        m = STORE.match(s)
        if m and _expr_ok(m.group(1)) and re.fullmatch(r".*, ctx->gpr\[\d+\]", m.group(1)):
            out.append(("st", None, m.group(1)))
            continue
        raise ValueError(f"unsupported statement: {s[:80]}")
    if prev_label is not None or not labels or targets - labels or rets != 1:
        raise ValueError("not a closed direct-goto loop with one SPU_RET")
    if not any(k == "if" for k, _, _ in out):
        raise ValueError("no loop branch")
    last = out[-1][0]
    if last not in ("ret", "goto"):
        raise ValueError("falls off the end")
    return out


def _kernel_goto(name, stmts):
    regs, written = {0}, set()
    for kind, d, e in stmts:
        if kind in ("set", "st"):
            regs |= {int(x) for x in GPR.findall(e)}
        if kind == "set":
            regs.add(d); written.add(d)
        if kind == "if":
            regs.add(d)
    o = [f"static void {name}_r1nj(spu_context* ctx)\n{{\n",
         "    uint8_t* const _ls = ctx->ls;\n"]
    o += [f"    u128 r{r} = ctx->gpr[{r}];\n" for r in sorted(regs)]
    for kind, d, e in stmts:
        if kind == "label":
            o.append(f"{e}: ;\n")
        elif kind == "set":
            o.append(f"    r{d} = {_loc(e)};\n")
        elif kind == "st":
            a, v = e.rsplit(", ", 1)
            o.append(f"    r1nj_st(_ls, {_loc(a)}, {_loc(v)});\n")
        elif kind == "if":
            o.append(f"    if (r{d}._u32[0] {e[0]} 0) goto {e[1]};\n")
        elif kind == "goto":
            o.append(f"    goto {e};\n")
        else:
            o += [f"    ctx->gpr[{r}] = r{r};\n" for r in sorted(written)]
            o.append("    SPU_RET(ctx);\n")
    o.append("}\n")
    return "".join(o), sum(k in ("set", "st") for k, _, _ in stmts)


def _functions(lines):
    i = 0
    while i < len(lines):
        m = FUNC.match(lines[i])
        if not m:
            i += 1; continue
        j = i + 1
        while j < len(lines) and lines[j].rstrip("\r\n") != "}":
            j += 1
        yield i, j, m.group(1), int(m.group(2), 16)
        i = j


def process(text, picks):
    """picks: {entry: bit}. Returns (text, [(entry, bit, name, nstmts)])."""
    lines = text.splitlines(keepends=True)
    done, kernels, inserts = [], [], {}
    for i, j, name, entry in _functions(lines):
        if entry not in picks:
            continue
        try:
            stmts, site = _analyse(name, entry, lines[i + 1:j])
            k, n = _kernel(name, entry, stmts, site)
            gate = f"r1nj_on({picks[entry]}, ctx)"
        except ValueError as e:
            if "no self-loop label first" not in str(e):
                raise SystemExit(f"{name}: not a native-kernel loop ({e})")
            try:
                k, n = _kernel_goto(name, _analyse_goto(name, entry, lines[i + 1:j]))
            except ValueError as e2:
                raise SystemExit(f"{name}: not a native-kernel loop ({e2})")
            gate = f"r1nj_on({picks[entry]}, ctx) && !ctx->int_enable"
        kernels.append((i, f"static void {name}(spu_context* ctx);\n" + k))
        inserts[i] = f"    if ({gate}) {{ {name}_r1nj(ctx); return; }}\n"
        done.append((entry, picks[entry], name, n))
    missing = set(picks) - {d[0] for d in done}
    if missing:
        raise SystemExit("entries not found: " + ", ".join(f"0x{e:X}" for e in sorted(missing)))
    out = []
    kat = dict(kernels)
    for idx, l in enumerate(lines):
        if idx in kat:
            out.append(kat[idx])
        out.append(l)
        if idx in inserts:
            out.append(inserts[idx])
    return "".join(out), done


def scan(text):
    lines = text.splitlines(keepends=True)
    for i, j, name, entry in _functions(lines):
        try:
            stmts, site = _analyse(name, entry, lines[i + 1:j])
        except ValueError:
            continue
        yield entry, name, len(stmts)


def main():
    a = sys.argv[1:]
    if len(a) == 2 and a[0] == "--scan":
        with open(a[1], encoding="utf-8", errors="surrogateescape", newline="") as f:
            for entry, name, n in scan(f.read()):
                print(f"0x{entry:05X} {name} {n} ops")
        return
    if len(a) < 3:
        raise SystemExit(__doc__)
    src, dst = a[0], a[1]
    picks = {}
    for p in a[2:]:
        e, b = p.split(":")
        picks[int(e, 16)] = int(b)
    with open(src, encoding="utf-8", errors="surrogateescape", newline="") as f:
        text = f.read()
    if MARK in text:
        raise SystemExit(f"{src}: already processed")
    inc = '#include "ce_spu_selfloop.h"'
    if inc not in text:
        raise SystemExit(f"{src}: run tools/spu_selfloop_ce.py first")
    body, done = process(text, picks)
    body = body.replace(inc, f'{inc}\n#include "r1_native_jobs.h"   {MARK}', 1)
    with open(dst, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write(body)
    for entry, bit, name, n in done:
        print(f"{src}: native kernel bit {bit} {name} ({n} ops)")


if __name__ == "__main__":
    main()
