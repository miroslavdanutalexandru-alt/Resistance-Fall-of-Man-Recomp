"""Compile only the virtual pad reset and report tail against an in-memory sink."""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
INPUT = HERE.parents[2] / "ps3recomp" / "libs" / "input"


class PadSequenceTest(unittest.TestCase):
    def test_virtual_delivery(self):
        coop = (HERE / "coop.cmake").read_text()
        reset = coop.split('r1_hook(body "${anchor}" [=[', 1)[1].split("]=])", 1)[0]
        pad = (INPUT / "cellPad.c").read_text(encoding="utf-8")
        tail = pad[pad.index('        static int always = -1;', pad.index("PAD_ALWAYS_CHANGE=1 restores")):]
        tail = tail[:tail.index("    return CELL_OK;")]
        write = '        vm_write32((unsigned long long)ea + 0, (unsigned int)data->len);'
        last = re.search(r'set\(last "([^"]+)"\)', coop)[1]
        self.assertEqual((tail.count(write), tail.count(last)), (1, 1))
        tail = tail.replace(write, """
        int pending = pad_sequence_prepare(&seq, port_no, player, ctrl, data->len, data->button);
""" + write).replace(last, last + """
        if (pending) pad_sequence_commit(&seq, port_no);""")
        constants = "\n".join(re.findall(
            r"^#define CELL_PAD_(?:MAX_CODES|BTN_OFFSET_ANALOG_\w+)[ \t]+\d+",
            (INPUT / "cellPad.h").read_text(encoding="utf-8"), re.M))
        with tempfile.TemporaryDirectory(dir=HERE) as tmp:
            source = Path(tmp) / "fixture.c"
            exe = Path(tmp) / "fixture.exe"
            source.write_text(constants + "\n" + FIXTURE.replace("@RESET@", reset)
                              .replace("@TAIL@", tail), encoding="ascii")
            subprocess.run([r"C:\Program Files\LLVM\bin\clang.exe", "-std=c11", "-Wall",
                            "-Werror", "-I", HERE, source, "-o", exe], cwd=tmp, check=True)
            subprocess.run([exe], cwd=tmp, check=True, timeout=10)


FIXTURE = r"""
#include <assert.h>
#include "pad_sequence.h"
#define PAD_MAX_HOST_PORTS 2
#define getenv(key) NULL
typedef struct { int connected, analog_lx, analog_ly, analog_rx, analog_ry, buttons; } PadHostState;
typedef struct { int len; unsigned short button[CELL_PAD_MAX_CODES]; } Report;
static PadHostState s_host_state[2];
static int s_data_fresh[2], s_pad0_deliv;
static PadSequence seq;
static Report sink[2];
static void poll(void) {
@RESET@
}
static void vm_write32(unsigned ea, unsigned len) {
    assert(ea == 0 || ea == 256);
    sink[ea/256].len = len;
}
static void vm_write16(unsigned ea, unsigned short value) {
    unsigned i = (ea%256-4)/2;
    assert(i < CELL_PAD_MAX_CODES);
    sink[ea/256].button[i] = value;
}
static void deliver(unsigned port_no, unsigned player, unsigned ctrl, int len) {
    PadHostState h = s_host_state[port_no];
    Report report = {len, {0, 0, 8, 32, h.analog_rx, h.analog_ry, h.analog_lx, h.analog_ly, 77}};
    Report *data = &report;
    uintptr_t data_guest = port_no * 256;
    {
@TAIL@
    assert(sink[port_no].button[2] == 8 && sink[port_no].button[3] == 32);
    assert(sink[port_no].button[8] == 77);
}
static void check(unsigned p, int lx, int ly, int rx, int ry, unsigned count) {
    unsigned short *b = sink[p].button;
    assert(b[6] == lx && b[7] == ly && b[4] == rx && b[5] == ry);
    assert(seq.delivered[p] == count);
}
int main(void) {
    PadStep left[] = {{2, 20, 80, 128, 128}, {1, 128, 128, 128, 128}, {1, 210, 90, 128, 128}};
    PadStep right[] = {{1, 128, 128, 128, 128}, {1, 128, 128, 230, 30}};
    PadTrack a = {0, 11, 100, left, 3}, b = {1, 22, 200, right, 2};
    poll();
    s_host_state[0].analog_lx = 39;
    deliver(0,11,100,8);
    check(0,39,128,128,128,0);
    assert(!pad_sequence_arm(&seq,a,a));
    assert(!pad_sequence_arm(&seq,a,(PadTrack){1,11,200,right,2}));
    assert(!pad_sequence_arm(&seq,a,(PadTrack){1,22,100,right,2}));
    assert(pad_sequence_arm(&seq,b,a));
    assert(!pad_sequence_arm(&seq,a,b));
    poll();
    deliver(0,22,200,8);
    check(0,128,128,128,128,0);
    deliver(1,22,100,8);
    check(1,128,128,128,128,0);
    poll();
    deliver(1,22,200,8);
    check(1,128,128,128,128,1);
    deliver(0,11,100,8);
    check(0,20,80,128,128,1);
    deliver(0,11,100,8);
    assert(!sink[0].len && seq.delivered[0] == 1);
    poll();
    deliver(0,11,100,7);
    assert(seq.delivered[0] == 1);
    deliver(1,22,200,20);
    check(1,128,128,230,30,2);
    poll();
    deliver(1,22,200,8);
    check(1,128,128,128,128,3);
    deliver(0,11,100,8);
    check(0,20,80,128,128,2);
    poll();
    deliver(0,11,100,8);
    check(0,128,128,128,128,3);
    poll();
    deliver(0,11,100,8);
    check(0,210,90,128,128,4);
    poll();
    deliver(0,11,100,8);
    check(0,128,128,128,128,5);
    check(1,128,128,128,128,3);
    return 0;
}
"""
