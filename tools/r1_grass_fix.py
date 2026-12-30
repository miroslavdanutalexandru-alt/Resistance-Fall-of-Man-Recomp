#!/usr/bin/env python3
"""CE build: grass-hang fix for the plain relift of jobmod_a841873f6a73_e2B20.

The effects job allocates block 0 of buffer 1 (slot 72, r4=1 r5=0) but frees
block 1 (`il $5,1` at LS 0x5430 and its copy in 0x43C0), leaking block 0.
Same edit as tools/hooks/spu/jobmod_a841873f6a73_e2B20.json for the OLD lift.
RFOM_GRASS_FIX=0 at run time restores the original free.

  r1_grass_fix.py <spu_recomp.c>   (edited in place; exactly 2 sites or error)
"""
import re, sys

SITE = re.compile(r'(ctx->gpr\[80\] = spu_il\(72\);\r?\n\s*ctx->gpr\[3\] = spu_fsmbi\(0x0\);\r?\n'
                  r'\s*ctx->gpr\[4\] = spu_il\(1\);\r?\n\s*ctx->gpr\[5\] = )spu_il\(1\);')
HELPER = ('#include <stdlib.h>\n'
          '/* RFOM grass hang: free block 0 of buffer 1 (the one the job allocated), was block 1. */\n'
          'static int rfom_grass_fix(void) { static int on = -1; if (on < 0) { const char* e = getenv("RFOM_GRASS_FIX"); '
          'on = !(e && e[0] == \'0\'); } return on; }\n')

def main(path):
    txt = open(path, encoding='utf-8', errors='surrogateescape').read()
    txt, n = SITE.subn(r'\1spu_il(rfom_grass_fix() ? 0 : 1);', txt)
    if n != 2:
        raise SystemExit('%s: expected 2 grass-fix sites, found %d' % (path, n))
    anchor = '#include "spu_recomp.h"\n'
    if txt.count(anchor) != 1:
        raise SystemExit('%s: include anchor not found' % path)
    txt = txt.replace(anchor, anchor + HELPER)
    open(path, 'w', encoding='utf-8', errors='surrogateescape', newline='').write(txt)

if __name__ == '__main__':
    if len(sys.argv) != 2: raise SystemExit(__doc__)
    main(sys.argv[1])
