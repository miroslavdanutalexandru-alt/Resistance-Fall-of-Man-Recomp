"""Generate private two-flip Vulkan sources only. Never configure, build or launch a host."""
import argparse
from pathlib import Path


def replace_once(text, anchor, replacement):
    if text.count(anchor) != 1:
        raise ValueError(f"Missing or ambiguous source hook: {anchor}")
    return text.replace(anchor, replacement)


def generate(source, output):
    engine = (source / "rsx_vulkan_engine.c").read_text("utf-8")
    encode = (source / "rsx_vulkan_encode.inc").read_text("utf-8")
    trace = Path(__file__).with_name("pass_trace.inc").read_text("utf-8")
    include, = [line for line in encode.splitlines() if line.startswith('#include "') and
                line.endswith('/pass_trace.inc"')]
    encode = replace_once(encode, include, '#include "adjacent_trace.inc"')
    engine = replace_once(engine, "static EngObj s_obj[ENG_MAX_OBJECTS];", """
static EngObj s_obj[ENG_MAX_OBJECTS];
static u32 r1_generation[ENG_MAX_OBJECTS];
static int r1_lifecycle_error;""")
    engine = replace_once(engine, "s_obj[slot].kind = kind;", """s_obj[slot].kind = kind;
    if ((r1_generation[slot] & 1) || !++r1_generation[slot]) r1_lifecycle_error = 1;""")
    destroy = "static void eng_obj_destroy(EngObj* o)\n{"
    engine = replace_once(engine, destroy, destroy + """
    const u32 slot = (u32)(o - s_obj);
    if (!(r1_generation[slot] & 1) || !++r1_generation[slot]) r1_lifecycle_error = 1;""")
    trace = replace_once(trace, "static int r1_active, r1_started, r1_failed;", """
static int r1_active, r1_started, r1_failed, r1_second, r1_selected_once;
static u32 r1_previous;
static struct { u32 event, handle, owner, generation; } r1_life[R1_EVENTS];
static u32 r1_life_count;""")
    trace = replace_once(trace, "r1_frame = frame;", """if (r1_selected_once++ ||
        (r1_second && (!frame || frame != r1_previous + 1))) r1_failed = 1;
    r1_frame = frame;""")
    anchor = "r1_events[r1_count].op = op;"
    trace = replace_once(trace, anchor, """
    // Resolve views when encoding the command, not after the fence or at the next flip.
    if (!strcmp(op, "rt") || !strcmp(op, "copy") || !strcmp(op, "helper") ||
        !strcmp(op, "clear") || !strcmp(op, "present")) {
        const u32 handle = !strcmp(op, "rt") ? c :
            (!strcmp(op, "clear") || !strcmp(op, "present")) ? a : b;
        const EngObj* owner = eng_owner(handle);
        if (!owner) { r1_failed = 1; return; }
        const u32 slot = (u32)(owner - s_obj);
        if (!(r1_generation[slot] & 1)) { r1_failed = 1; return; }
        r1_life[r1_life_count].event = r1_count + 1;
        r1_life[r1_life_count].handle = handle;
        r1_life[r1_life_count].owner = slot + 1;
        r1_life[r1_life_count++].generation = r1_generation[slot];
    }
    """ + anchor)
    trace = replace_once(trace, "if (r1_failed || r1_lost", """if (r1_lifecycle_error ||
        r1_selected_once != 1 || r1_failed || r1_lost""")
    for ext in ("txt", "rgba"):
        path = rf'"logs\\r1-pass.{ext}"'
        trace = replace_once(trace, path, rf'r1_second ? "logs\\second\\r1-pass.{ext}" : "logs\\first\\r1-pass.{ext}"')
    marker = '    fprintf(stderr,"[r1-pass] next '
    trace = replace_once(trace, marker, r"""    FILE* life = fopen(r1_second ? "logs\\second\\owners.bin" : "logs\\first\\owners.bin", "wbx");
    if (!life) { r1_failed = 1; return; }
    const u32 bytes = r1_life_count * sizeof r1_life[0];
    const size_t saved = fwrite(r1_life, 1, bytes, life);
    if (fclose(life) || saved != bytes ||
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE,NULL,0,(PUCHAR)r1_life,bytes,hashes,32)) {
        r1_failed = 1; return;
    }
    char digest[65];
    for (int i = 0; i < 32; ++i) snprintf(digest + 2*i,3,"%02x",hashes[i]);
    fprintf(stderr,"[r1-life] frame=%u trace=%.64s owners=%s\n",r1_frame,hex,digest);
""" + marker)
    trace = replace_once(trace, "r1_frame,surface,hex,hex+64);", """r1_frame,surface,hex,hex+64);
    if (!r1_second) {
        r1_previous = r1_frame;
        r1_second = 1;
        r1_count = r1_used = r1_draws = r1_blits = r1_life_count = 0;
        r1_selected_once = r1_image_bytes = r1_handle = 0;
        r1_active = 1;
    }""")
    output.mkdir()
    for name, data in (("rsx_vulkan_engine.c", engine), ("rsx_vulkan_encode.inc", encode),
                       ("adjacent_trace.inc", trace)):
        (output / name).write_text(data, encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="Generated one-shot r1_native_ce_video directory")
    parser.add_argument("output", type=Path, help="New private directory; logs need first and second subdirectories")
    args = parser.parse_args()
    generate(args.source, args.output)
