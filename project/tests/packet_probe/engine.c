#include "rsx_draw_engine.c"

extern void probe_event(u32 kind, const rsx_dispatch* state, u32 first, u32 count);
static void on_begin(void* user, const rsx_dispatch* state, u32 primitive)
{
    probe_event(1, state, primitive, 0);
}
static void on_indices(void* user, const rsx_dispatch* state, u32 first, u32 count)
{
    probe_event(2, state, first, count);
}
static void on_end(void* user, const rsx_dispatch* state)
{
    probe_event(3, state, 0, 0);
}
const rsx_dispatch* probe_reset(int watched)
{
    const rsx_dispatch_sink sink = {.begin = on_begin, .draw_index_array = on_indices, .end = on_end};
    eng_method_watch_init();
    eng_run_class_init();
    if (watched) s_run_class[0x181c >> 2] = ENG_RUN_CALL;
    rsx_dispatch_init(&g.rsx, &sink);
    g.ready = 1;
    return &g.rsx;
}

static u32 observed[2], batches[2], ends;
static void observe_end(void* user, const rsx_dispatch* state)
{
    if (!dc.n_packets) return;
    if (ends < 2) {
        observed[ends] = state->constants[3][1];
        batches[ends] = dc.n_packets;
    }
    ++ends;
}

int probe_constants(void)
{
    const rsx_dispatch_sink sink = {.begin = sink_begin, .end = observe_end,
        .draw_index_array = sink_draw_index, .draw_arrays = sink_draw_arrays};
    const u8 upload[] = {0, 0, 0, 0, 0x40, 0, 0, 0};
    for (int mode = 0; mode < 8; ++mode) {
        rsx_dispatch_init(&g.rsx, &sink);
        ends = 0;
        const u32 batch = mode & 1 ? 0x1814 : 0x1824;
        if (mode == 6) rsx_draw_engine_method(0x1DAC, 1);
        rsx_draw_engine_method(0x1EFC, 3);
        rsx_draw_engine_method(0x1F04, 0x3F800000);
        rsx_draw_engine_method(0x1808, mode == 4 ? 6 : 5);
        rsx_draw_engine_method(batch, mode == 5 ? 0x01000000 : 0x02000000);
        rsx_draw_engine_method(0x1F04, 0x3F800000);
        if (ends) return 0;
        switch (mode) {
        case 0: rsx_draw_engine_method_run(0x1F00, 4, 2, upload); break;
        case 1: rsx_draw_engine_upload_run(0x1F00, 2, upload); break;
        case 2: rsx_draw_engine_method_run(0x1F04, 0, 1, upload + 4); break;
        case 7: // Baseline: direct CE dispatch updates both pending ranges at END.
            rsx_dispatch_method(&g.rsx, 0x1F04, 0x40000000);
            break;
        default: rsx_draw_engine_method(0x1F04, 0x40000000); break;
        }
        if (!g.rsx.in_begin_end || g.rsx.constants[3][1] != 0x40000000) return 0;
        rsx_draw_engine_method(batch, 0x02000003);
        rsx_draw_engine_method(0x1808, 0);
        if (mode < 4) {
            if (ends != 2 || observed[0] != 0x3F800000 || observed[1] != 0x40000000 ||
                batches[0] != 1 || batches[1] != 1) return 0;
        } else if (ends != 1 || batches[0] != 2 || observed[0] != 0x40000000) return 0;
    }
    return 1;
}
