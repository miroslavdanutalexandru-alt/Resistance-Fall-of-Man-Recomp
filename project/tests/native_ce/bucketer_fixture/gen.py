"""Emit the bucketer job's p.elf image and lifted-function table for test_bucketer.c.
Usage: gen.py <relift root> <image> <out.inc>
"""
import pathlib
import re
import struct
import sys

root, image, out = pathlib.Path(sys.argv[1]), sys.argv[2], sys.argv[3]
src = (root / image / "spu_recomp.c").read_text(encoding="utf-8", errors="surrogateescape")
funcs = sorted({int(a, 16) for a in re.findall(rf"^void {image}_spu_func_([0-9A-F]{{8}})\(", src, re.M)})
elf = (root / "_work" / image / "p.elf").read_bytes()
phoff, = struct.unpack(">I", elf[0x1C:0x20])
phentsize, phnum = struct.unpack(">HH", elf[0x2A:0x2E])
segs = []
for i in range(phnum):
    p_type, off, va, _, fs, _ = struct.unpack(">6I", elf[phoff + i * phentsize:phoff + i * phentsize + 24])
    if p_type == 1:
        segs.append((va, elf[off:off + fs]))
with open(out, "w", newline="\n") as f:
    f.write(f'#include "{(root / image / "spu_recomp.c").as_posix()}"\n')
    for va, data in segs:
        f.write(f"static const uint8_t k_seg_{va:X}[] = {{" + ",".join(str(b) for b in data) + "};\n")
    f.write("static const struct { uint32_t va; const uint8_t* p; uint32_t n; } k_segs[] = {\n")
    for va, data in segs:
        f.write(f"    {{ 0x{va:X}u, k_seg_{va:X}, {len(data)}u }},\n")
    f.write("};\nstatic const struct { uint32_t pc; void (*fn)(spu_context*); } k_funcs[] = {\n")
    for a in funcs:
        f.write(f"    {{ 0x{a:X}u, {image}_spu_func_{a:08X} }},\n")
    f.write("};\n")
