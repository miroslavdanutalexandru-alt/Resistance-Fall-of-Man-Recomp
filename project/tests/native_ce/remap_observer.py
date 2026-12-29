"""Generate two private observation units only. Never build or stage a host."""
import argparse
import hashlib
from pathlib import Path


def pinned(path, digest):
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest().upper() != digest:
        raise ValueError(f"Unexpected observer input: {path}")
    return raw.decode("utf-8")


def insert(text, anchor, code):
    if text.count(anchor) != 1:
        raise ValueError(f"Missing or ambiguous anchor: {anchor}")
    return text.replace(anchor, anchor + "\n" + code)


def generate(progress):
    src = Path(__file__).resolve().parents[3] / "recompiled_game" / "ppu_recomp_001.cpp"
    raw = pinned(src, "C0808496D3BC02F8710F03DD8E5A7BFB2CB0ADB820F3D42F69705F7D32516A99")
    owner = pinned(progress, "5C9FFE99767CF4E8E791C26332FFB9622B34882E4B5FD40F37BEC5709FEFBAC3")
    entry = "void func_000D4BC4(ppu_context* ctx) {"
    start = raw.index(entry)
    end = raw.index("\n}", start)
    body = raw[start:end]
    body = insert(body, entry, r'''
        unsigned observed_port = 0, observed_ea = 0, observed_lx = 0, observed_ly = 0;
        ++remap_epoch;
        fprintf(stderr, "[remap] begin %p %u %u\n", (void*)ctx, remap_epoch, vm_read32(0x10330BD0u));''')
    body = insert(body, "ctx->lr = R_lr = 0x000D5234; func_0066AA88(ctx); DRAIN_TRAMPOLINE(ctx); _RCX_RL;",
                  r'''        if (observed_port < 2) {
            unsigned len = R_3 == 0 ? vm_read32(observed_ea) : 0;
            fprintf(stderr, "[remap] poll %p %u %u %u %u %u %u %u\n",
                    (void*)ctx, remap_epoch, observed_port, observed_ea, (unsigned)R_3, len,
                    len >= 8 ? (unsigned)vm_read16(observed_ea+16) : 0u,
                    len >= 8 ? (unsigned)vm_read16(observed_ea+18) : 0u);
        }''')
    body = insert(body, "ctx->gpr[4] = R_4 = R_28 + (int64_t)(0x10);",
                  "        observed_port = (unsigned)R_3; observed_ea = (unsigned)R_4;")
    body = insert(body, "vm_write16(R_4 + 0x80, R_0);", r'''
        if (observed_port < 2 && (R_4 == observed_ea+16 || R_4 == observed_ea+18))
            fprintf(stderr, "[remap] copy %p %u %u %u %u %u %u\n", (void*)ctx,
                    remap_epoch, observed_port, (unsigned)R_4, (unsigned)R_4+128u,
                    (unsigned)R_0, (unsigned)vm_read16(R_4+128));''')
    body = insert(body, "ctx->gpr[9] = R_9 = vm_read8(R_11 + 0x0);", r'''
        observed_lx = observed_ly = ~0u;
        fprintf(stderr, "[remap] map %p %u %u %u %u\n", (void*)ctx, remap_epoch,
                (unsigned)R_28, (unsigned)R_11, (unsigned)R_9);''')
    # The two digital-button branches load LX separately before merging.
    for offset, axis, count in (("94", "lx", 2), ("96", "ly", 1)):
        anchor = f"ctx->gpr[9] = R_9 = vm_read16(R_11 + 0x{offset});"
        if body.count(anchor) != count:
            raise ValueError(f"Changed {axis} load paths")
        body = body.replace(anchor, anchor + f"\n        observed_{axis} = (unsigned)R_9;")
    body = insert(body, "vm_write32(R_5 + 0xC, tmp); }", r'''
        fprintf(stderr, "[remap] write %p %u %u %u %u %u %u %u %u %u\n",
                (void*)ctx, remap_epoch, (unsigned)R_28, (unsigned)vm_read8(0x102CC2ECu+R_28),
                (unsigned)R_11+0x94u, observed_lx, observed_ly,
                (unsigned)R_5, vm_read32(R_5), vm_read32(R_5+4));''')
    body = insert(body, "loc_000D5140:", r'''
        fprintf(stderr, "[remap] end %p %u %u\n", (void*)ctx, remap_epoch, vm_read32(0x10330BD0u));''')
    poll = '#include <stdio.h>\nthread_local unsigned remap_epoch = 0;\n' + raw[:start] + body + raw[end:]
    owner = insert(owner, "void func_002AB0A8(ppu_context* ctx) {", r'''
        {
            extern thread_local unsigned remap_epoch;
            unsigned p = (unsigned)ctx->gpr[3];
            unsigned c = p && p <= 0xffffc16cu ? vm_read32(p+0x3E90) : 0;
            unsigned slot = c && c <= 0xffffe540u ? vm_read32(c+0x1AB8) : ~0u;
            unsigned data = slot < 4 ? vm_read32(c+0x1ABC) : 0;
            bool valid = slot < 4 && data == 0x102CC15Cu+100*slot;
            fprintf(stderr, "[remap] owner %p %u %u %u %u %u %u %u %u %u\n",
                    (void*)ctx, remap_epoch, vm_read32(0x10330BD0u), p, c, slot,
                    slot < 4 ? (unsigned)vm_read8(0x102CC2ECu+slot) : ~0u, data,
                    valid ? vm_read32(data) : 0u, valid ? vm_read32(data+4) : 0u);
        }''')
    return poll, owner


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("progress_005", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    units = generate(args.progress_005)
    args.output.mkdir(exist_ok=False)
    for index, text in zip(("001", "005"), units):
        (args.output / f"remap_{index}.cpp").write_bytes(text.encode("utf-8"))
