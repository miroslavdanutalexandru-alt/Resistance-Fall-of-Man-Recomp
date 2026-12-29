"""Run the generated lifetime hooks and file producer without Vulkan or a game host."""
from pathlib import Path
import statistics
import subprocess
import tempfile
import unittest

from adjacent_pass import verify_adjacent
from adjacent_producer import generate

HERE = Path(__file__).resolve().parent
ROOT = Path(r"D:\Games\tmp\r1-scan-cf22")
SOURCE = ROOT / "pass-host-04" / "r1_native_ce_video"
ARCHIVE = ROOT / "ce-control-0kost12q" / "logs" / "r1-pass.txt"


def section(text, begin, end):
    start = text.index(begin)
    return text[start:text.index(end, start)]


def fixture(tmp):
    out = tmp / "generated"
    generate(SOURCE, out)
    engine = (out / "rsx_vulkan_engine.c").read_text("utf-8")
    trace = (out / "adjacent_trace.inc").read_text("utf-8")
    original = (HERE / "pass_trace.inc").read_text("utf-8")
    note = ("static void r1_note(", "static u32 r1_id(")
    return "\n".join((
        STUBS,
        section(engine, "static EngObj s_obj[", "static u32 s_obj_count"),
        section(engine, "static EngObj* eng_obj(u32 handle)\n{", "static int eng_obj_scaled"),
        section(engine, "static u32 eng_obj_add(EngObjKind kind)\n{", "static VkImageView make_view"),
        section(engine, "static void eng_obj_destroy(EngObj* o)\n{", "/* The submit an object"),
        section(engine, "static void eng_collect_retired(void)\n{", "static struct { u32 surface, snap; }"),
        trace[:trace.index("static void r1_arm(")],
        section(original, *note).replace("r1_note(", "baseline("),
        section(trace, *note),
        trace[trace.index("static void r1_finish("):],
        MAIN,
    ))


@unittest.skipUnless(SOURCE.is_dir(), "Needs private one-shot source")
class Lifetime(unittest.TestCase):
    def test_producer(self):
        with tempfile.TemporaryDirectory(dir=ROOT) as directory:
            tmp = Path(directory)
            (tmp / "fixture.c").write_text(fixture(tmp), "utf-8")
            exe = tmp / "fixture.exe"
            subprocess.run([r"C:\Program Files\LLVM\bin\clang.exe", "-std=c11", "-O2",
                            "-Werror", "-D_CRT_SECURE_NO_WARNINGS", "fixture.c", "-o", exe,
                            "-lbcrypt"], cwd=tmp, check=True)
            logs = tmp / "logs"
            for name in ("first", "second"):
                (logs / name).mkdir(parents=True)
            with (logs / "run.log").open("wb") as log:
                subprocess.run([exe], cwd=tmp, stderr=log, timeout=10, check=True)
            a, b = verify_adjacent(logs, (4, 4), lifecycle=True)
            self.assertEqual(a["writes"], [(5, "rt", 7)])
            self.assertEqual(a["owners"][5], a["owners"][7])
            self.assertEqual(a["owners"][5], (3, 1))
            self.assertEqual(b["owners"][7], (3, 3))
            self.assertNotEqual(a["owners"][5], b["owners"][7])
            if ARCHIVE.is_file():
                result = subprocess.check_output([exe, ARCHIVE], cwd=tmp, timeout=30, text=True)
                samples = [list(map(float, row.split())) for row in result.splitlines()]
                self.assertEqual(len(samples), 6)
                print("CPU recorder us/interval (base, tracked, paired delta):",
                      [round(statistics.median(col), 2) for col in zip(*samples)])


STUBS = r"""
#include <windows.h>
#include <stdio.h>
#include <assert.h>
#include <stdint.h>
#include <string.h>
typedef uint32_t u32;
typedef uint64_t u64;
typedef unsigned char u8;
typedef int EngObjKind, VkBuffer, VkResult, MemAlloc;
enum { ENG_MAX_OBJECTS=4096, OBJ_COLOR=1, OBJ_VIEW=2, VK_SUCCESS=0 };
typedef struct { u32 kind, alias, img, view, att, ms_img, ms_att, mem, ms_mem; } EngObj;
static u32 s_obj_count, s_obj_free[ENG_MAX_OBJECTS], s_obj_free_count;
static u32 s_retired[2], s_retired_count, s_rec_count;
static u64 s_retired_fence[2], completed;
static int fence_done(u64 f) { return f <= completed; }
#define vkDestroyImageView(...) ((void)0)
#define vkDestroyImage(...) ((void)0)
#define mem_free(...) ((void)0)
static u8 staging[1024*1024];
#define mem_ptr(p) staging
"""

MAIN = r"""
static void flip(u32 frame) {
    r1_selected(frame, 1, 0, 0, 0, 3);
    r1_note("guest",0,0,1);
    r1_note("program",1,0,0);
    r1_note("issued",1,1,0);
    r1_note("draw",++r1_draws,1,0);
    r1_note("rt",1,0,7);
    r1_note("selection",1,0,0);
    r1_note("present",3,0,1);
    r1_used = 1;
    r1_samples[0].w = r1_samples[0].h = r1_samples[0].bytes = 4;
    r1_samples[0].fmt = 37;
    r1_image_bytes = 64;
    memset(staging, frame, sizeof staging);
    r1_finish(completed, VK_SUCCESS, 3);
    assert(!r1_failed && !r1_lifecycle_error);
}

static char ops[R1_EVENTS][32];
static u32 count;
typedef void (*Recorder)(const char*,u32,u32,u32);
static Recorder volatile record;
static double measure(Recorder fn) {
    LARGE_INTEGER freq, start, end;
    QueryPerformanceFrequency(&freq);
    record = fn;
    QueryPerformanceCounter(&start);
    for (int n=0; n<100; ++n) {
        r1_count = r1_life_count = 0;
        for (u32 i=0; i<count; ++i) record(ops[i],3,3,7);
        assert(r1_count == count && !r1_failed && !r1_lost);
    }
    QueryPerformanceCounter(&end);
    return (end.QuadPart-start.QuadPart)*1e4/freq.QuadPart;
}
static void bench(const char* path) {
    FILE* f = fopen(path,"rb");
    char line[512];
    assert(f && fgets(line,sizeof line,f));
    while (count<R1_EVENTS && fgets(line,sizeof line,f)) {
        assert(sscanf(line,"%31s",ops[count])==1);
        if (!strcmp(ops[count++],"present")) break;
    }
    fclose(f);
    assert(count && !strcmp(ops[count-1],"present"));
    measure(baseline); measure(r1_note);
    for (int i=0; i<6; ++i) {
        double a,b;
        if (i%2) { b=measure(r1_note); a=measure(baseline); }
        else { a=measure(baseline); b=measure(r1_note); }
        printf("%.3f %.3f %.3f\n",a,b,b-a);
    }
}
int main(int argc, char** argv) {
    for (u32 i=1; i<=6; ++i) { assert(eng_obj_add(OBJ_COLOR)==i); eng_obj(i)->img=i; }
    assert(eng_obj_add(OBJ_VIEW)==7);
    eng_obj(7)->alias=3;
    r1_active=1;
    if (argc==2) { bench(argv[1]); return 0; }
    completed=1;
    flip(363);
    assert(r1_active && r1_second);
    s_retired[0]=7; s_retired[1]=3; s_retired_count=2;
    s_retired_fence[0]=s_retired_fence[1]=2;
    eng_collect_retired();
    assert(eng_owner(7)==eng_obj(3) && r1_generation[2]==1);
    completed=2;
    eng_collect_retired();
    assert(!eng_owner(7) && !eng_obj(3) && r1_generation[2]==2);
    assert(eng_obj_add(OBJ_COLOR)==3);
    eng_obj(3)->img=13;
    assert(eng_obj_add(OBJ_VIEW)==7);
    eng_obj(7)->alias=3;
    flip(364);
    assert(!r1_active && r1_generation[6]==3);
    return 0;
}
"""
