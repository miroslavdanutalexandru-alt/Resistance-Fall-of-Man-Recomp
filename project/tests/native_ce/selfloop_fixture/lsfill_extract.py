#!/usr/bin/env python3
"""RFOM_LS_FILL fixture cases: every 16-byte fill loop tools/r1_ls_fill.py patches in the eC400 relift,
emitted twice (lifted text, patched text) with its register numbers.

  lsfill_extract.py <spu_regen/r1> <out.inc> <expected count>
"""
import os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', '..', '..', 'tools'))
from r1_ls_fill import LOOP, patch

EVENT = re.compile(r'^[ \t]*if \(ctx->int_enable[^\n]*\n', re.M)
NUM = re.compile(r'ctx->gpr\[(\d+)\]')


def main(relift, out, want):
    src = os.path.join(relift, 'jobmod_d9df1fae6681_eC400', 'spu_recomp.c')
    txt = open(src, encoding='utf-8', errors='surrogateescape').read()
    ms = list(LOOP.finditer(txt))
    if len(ms) != want:
        raise SystemExit('%s: expected %d LS fill loops, found %d' % (src, want, len(ms)))
    fns, rows = [], []
    for i, m in enumerate(ms):
        body = EVENT.sub('', m.group(0))       # fixture runs with SPU interrupts off
        fast, n = patch(body)
        if n != 1 or 'S_' in body:
            raise SystemExit('loop %d (%s): not patchable as a plain relift' % (i, m.group('lab')))
        fns.append('static void lf_orig_%d(spu_context* ctx) {\n%s\n}\n' % (i, body))
        fns.append('static void lf_fast_%d(spu_context* ctx) {\n%s\n}\n' % (i, fast))
        c, p, v = (int(NUM.match(m.group(k)).group(1)) for k in (5, 6, 7))
        rows.append('    { "%s", lf_orig_%d, lf_fast_%d, %d, %d, %d, %d },' % (m.group('lab'), i, i, 1 if m.group('t') else 0, c, p, v))
    with open(out, 'w', newline='\n') as f:
        f.write('\n'.join(fns))
        f.write('\nstatic const lf_case lf_cases[] = {\n%s\n};\n' % '\n'.join(rows))


if __name__ == '__main__':
    if len(sys.argv) != 4: raise SystemExit(__doc__)
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]))
