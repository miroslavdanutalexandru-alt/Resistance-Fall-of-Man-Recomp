#include "../r1_record_profile.h"

int main(void)
{
    R1RecordProfile p = {0};
    int outside = r1_rp_enter(&p, R1_RP_FINALIZE, 1);
    r1_rp_leave(&p, outside, 90);
    int draw = r1_rp_enter(&p, R1_RP_INDEXED, 100);
    int extend = r1_rp_enter(&p, R1_RP_EXTEND, 110);
    int decode = r1_rp_enter(&p, R1_RP_DECODE, 112);
    r1_rp_leave(&p, decode, 120);
    r1_rp_leave(&p, extend, 125);
    int cpu = r1_rp_enter(&p, R1_RP_CPU, 130);
    int fin = r1_rp_enter(&p, R1_RP_FINALIZE, 135);
    r1_rp_leave(&p, fin, 140);
    r1_rp_leave(&p, cpu, 160);
    r1_rp_leave(&p, draw, 170);
    if (p.phase || p.invalid || p.ticks[R1_RP_INDEXED] != 25 ||
        p.ticks[R1_RP_EXTEND] != 7 || p.ticks[R1_RP_DECODE] != 8 ||
        p.ticks[R1_RP_FINALIZE] != 5 || p.ticks[R1_RP_CPU] != 25) return 1;

    draw = r1_rp_enter(&p, R1_RP_ARRAYS, 300);
    int cb = r1_rp_enter(&p, R1_RP_CONSTANTS, 310);
    r1_rp_leave(&p, cb, 315);
    r1_rp_leave(&p, draw, 320);
    if (p.invalid || p.ticks[R1_RP_ARRAYS] != 15 || p.ticks[R1_RP_CONSTANTS] != 5) return 2;
    draw = r1_rp_enter(&p, R1_RP_INDEXED, 400);
    r1_rp_leave(&p, draw, 399);
    return !p.invalid;
}
