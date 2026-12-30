#!/usr/bin/env python3
"""CE build: RFOM_LS_FILL native fast path for 16-byte local-store fill loops (r1_ls_fill.h).

Finds, in a relifted SPU module, loops of the two shapes
    loc_X: [event check]  C = spu_ai(C, -16); spu_ls_write128(ctx, P._u32[0] + 0x0, V); P = spu_ai(P, 16);
           if (C._u32[0] != 0) goto loc_X;                                   -> r1_ls_fill_ne
    ...    T = spu_clgti(C, 15); if (T._u32[0] != 0) goto loc_X;             -> r1_ls_fill_gt15
(C, P, V, T = ctx->gpr[n] or S_n, all different) and puts the native call in front of the body.

  r1_ls_fill.py <spu_recomp.c> <expected site count>   (edited in place; other count = error)
"""
import re, sys

R = r'(ctx->gpr\[\d+\]|S_\d+)'
LOOP = re.compile(
    r'(?P<head>(?P<lab>loc_[0-9A-F]{8}):\r?\n(?:[ \t]*if \(ctx->int_enable[^\n]*\n)?)'
    r'(?P<body>(?P<ind>[ \t]*)' + R + r' = spu_ai\(\5, -16\);\r?\n'
    r'[ \t]*spu_ls_write128\(ctx, ' + R + r'\._u32\[0\] \+ 0x0, ' + R + r'\);\r?\n'
    r'[ \t]*\6 = spu_ai\(\6, 16\);\r?\n'
    r'(?:[ \t]*if \(\5\._u32\[0\] != 0\) goto (?P=lab);'
    r'|[ \t]*(?P<t>' + R[1:-1] + r') = spu_clgti\(\5, 15\);\r?\n[ \t]*if \((?P=t)\._u32\[0\] != 0\) goto (?P=lab);))')


def patch(txt):
    n = 0

    def rep(m):
        nonlocal n
        c, p, v, t = m.group(5), m.group(6), m.group(7), m.group('t')
        if len({c, p, v} | ({t} if t else set())) != (4 if t else 3):
            return m.group(0)
        n += 1
        fn = 'r1_ls_fill_gt15' if t else 'r1_ls_fill_ne'
        return '%s%s%s(ctx, &%s, &%s, &%s);\n%s' % (m.group('head'), m.group('ind'), fn, c, p, v, m.group('body'))

    return LOOP.sub(rep, txt), n


def main(path, want):
    txt = open(path, encoding='utf-8', errors='surrogateescape').read()
    txt, n = patch(txt)
    if n != want:
        raise SystemExit('%s: expected %d LS fill loops, found %d' % (path, want, n))
    anchor = '#include "spu_recomp.h"\n'
    if txt.count(anchor) != 1:
        raise SystemExit('%s: include anchor not found' % path)
    txt = txt.replace(anchor, anchor + '#include "r1_ls_fill.h"  /* RFOM_LS_FILL (tools/r1_ls_fill.py) */\n')
    open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(txt)


if __name__ == '__main__':
    if len(sys.argv) != 3: raise SystemExit(__doc__)
    main(sys.argv[1], int(sys.argv[2]))
