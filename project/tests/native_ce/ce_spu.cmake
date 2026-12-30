function(r1_quiet_channels)
    if(channels MATCHES "CE_SPU_CH_REPOLL_MS")
        set(anchor "if (n <= 50 || (n % 512) == 0)\n        fprintf(stderr, \"[ch-block]")
        r1_hook(channels "${anchor}"
            "if (n <= 50 || ((n % 512) == 0 && ps3_log_verbose()))\n        fprintf(stderr, \"[ch-block]")
        set(channels "#include \"${R1_CE_ROOT}/runtime/ps3_log.h\"\n${channels}" PARENT_SCOPE)
    endif()
endfunction()

# The solver guard consumes a per-thread DMA ring. Keep that title diagnostic
# alongside CE's channel implementation, without changing the shared headers.
function(r1_ce_channels output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(spu "${R1_CE_ROOT}/runtime/spu")
    set(old "${sdk}/runtime/spu/spu_channels.c")
    set(out "${CMAKE_CURRENT_BINARY_DIR}/ce_spu")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${spu}/spu_channels.c" "${spu}/spu_dma.h" "${old}")
    file(READ "${spu}/spu_channels.c" channels)
    r1_quiet_channels()
    file(READ "${spu}/spu_dma.h" dma)
    # R1 keeps command jobs alive while the PPU has no new work. Zero
    # disables the halt deadline, not CE's yield/backoff or repeat tracking.
    r1_hook(dma "s_secs = e ? strtoull(e, 0, 0) : 30u;"
        "s_secs = e ? strtoull(e, 0, 0) : 0u;")
    r1_hook(dma "if (now - s_since >= s_secs * 1000u)"
        "if (s_secs && now - s_since >= s_secs * 1000u)")
    file(READ "${old}" title)
    native_ce_slice(title "SPU_THREAD_LOCAL spu_dma_trace_ent g_spu_dma_ring[512];"
        "SPU_THREAD_LOCAL uint32_t g_spu_job_entry_sp;" trace)
    native_ce_slice(title "void spu_dbg_dump_all(void (*out)(const char*))"
        "static mfc_engine* mfc_for(spu_context* ctx)" debug)
    # The title's on-demand recorder and CE's writer have distinct state layouts.
    r1_hook(trace "if (ps3_ft_trigger(secs, fp))"
        "extern int r1_trigger_title_trace(double, const char*);
              if (r1_trigger_title_trace(secs, fp))")
    r1_hook(dma "static inline int mfc_do_transfer(spu_context* spu,"
        "extern SPU_THREAD_LOCAL spu_dma_trace_ent g_spu_dma_ring[512];
extern SPU_THREAD_LOCAL uint32_t g_spu_dma_ring_n;
void spu_phys_trace(const spu_context*, uint32_t, uint32_t, uint32_t, uint32_t);
static inline void r1_record_dma(const spu_context* spu, uint32_t cmd, uint32_t lsa, uint32_t ea, uint32_t size)
{
    spu_dma_trace_ent* entry = &g_spu_dma_ring[g_spu_dma_ring_n++ & 511u];
    *entry = (spu_dma_trace_ent){ cmd, lsa, ea, size };
    if (ea - 0x400F0000u < 0x00510000u || ea - 0x10320000u < 0x10000u)
        spu_phys_trace(spu, cmd, lsa, ea, size);
}
static inline int mfc_do_transfer(spu_context* spu,")
    # List elements and ordinary transfers pass through mfc_do_transfer;
    # the accelerated non-list submit bypasses it, including its slow fallback.
    r1_hook(dma "const uint32_t op = cmd & ~7u;   /* GET*, PUT* without a class id;"
        "r1_record_dma(spu, cmd, lsa, (uint32_t)ea, size);
    const uint32_t op = cmd & ~7u;   /* GET*, PUT* without a class id;")
    r1_hook(dma "} else if (mfc_move_fast(spu, lsa, ea, size, op == MFC_GET_CMD)) {"
        "} else if ((r1_record_dma(spu, cmd, lsa, ea, size), mfc_move_fast(spu, lsa, ea, size, op == MFC_GET_CMD))) {")
    # A SPURS kick (ReadyCountStore & co.) ends a lane's poll nap early instead
    # of leaving it to the timer (SPU_POLL_KICK_WAKE=0: timer only). Pins
    # before the waitable-timer nap keep Sleep(1) and get no hook.
    set(poll_wake "${sdk}/runtime/spu/spu_poll_wake.h")
    set(nap_wait "WaitForSingleObject(s_t, INFINITE); return; }")
    string(FIND "${dma}" "${nap_wait}" r1_kick_wake)
    if(r1_kick_wake GREATER -1)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${poll_wake}")
        r1_hook(dma "static inline void spu_poll_nap(void)"
            "#include \"${poll_wake}\"\nstatic inline void spu_poll_nap(void)")
        r1_hook(dma "${nap_wait}" "(void)spu_poll_nap_wait(s_t); return; }")
    endif()
    file(CONFIGURE OUTPUT "${out}/r1_dma.h" CONTENT "@dma@" @ONLY)
    r1_hook(channels "#include \"spu_dma.h\""
        "#include \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ce_spu_hop.h\"
#include \"r1_dma.h\"")
    r1_hook(channels "void spu_indirect_branch(spu_context* ctx)\n{"
        "void (*volatile g_spu_job_begin_hook)(int);
void spu_indirect_branch(spu_context* ctx)
{
    void (*hook)(int) = g_spu_job_begin_hook;
    if (hook && ctx->policy_mode && (ctx->pc & SPU_LS_MASK) >= 0x4000u &&
        (ctx->pc & SPU_LS_MASK) < 0x3E000u && (ctx->gpr[0]._u32[0] & SPU_LS_MASK) == 0x2AA0u)
        hook(ctx->resident_ovl);")
    if(WIN32 AND R1_CE_SPU_STOP_FIXTURE)
        r1_hook_spu_stop()
    endif()
    if(r1_kick_wake GREATER -1)
        string(APPEND channels "\n#define SPU_POLL_WAKE_IMPL\n#include \"${poll_wake}\"\n")
    endif()
    set(src "${out}/spu_channels.c")
    file(CONFIGURE OUTPUT "${src}" CONTENT "@channels@
SPU_THREAD_LOCAL uint32_t g_spu_grp_entry;
extern unsigned char g_spu_coh_bitmap[];
unsigned char* g_spu_coh_bitmap_p = g_spu_coh_bitmap;
int g_spu_selfloop = 1;
volatile int g_spu_selfloop_ce = -1;
int spu_selfloop_ce_init(void)
{
    const char* e = getenv(\"SPU_SELFLOOP\");
    const int on = !(e && e[0] == '0' && !e[1]);
    g_spu_selfloop_ce = on;
    return on;
}
#include <stdio.h>
volatile long long g_r1_native_jobs = -1;
long long r1_native_jobs_init(void)
{
    const char* e = getenv(\"R1_NATIVE_JOBS\");
    long long m = e ? strtoll(e, 0, 16) & 0x7FF : 0x107; /* default: eC080 12940/12200, eC400 12F40 + CC78 (bit-exact fixtures); 6dc2 42C8 + 4410 (0x600) opt-in: no York gain; R1_NATIVE_JOBS=0 = lifted */
    if (m) fprintf(stderr, \"[r1-native-jobs] mask 0x%llX\\n\", m);
    g_r1_native_jobs = m;
    return m;
}@debug@
@trace@
" @ONLY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${spu}/spu_raw.c")
    file(READ "${spu}/spu_raw.c" raw)
    # The PPU patches the tail before upload. R1 registers the stable
    # first 8 KiB separately; prefer CE's full and masked matches first.
    r1_hook(raw "char how[64] = \"\";"
        "char how[64] = \"\";
        if (!entry && run_len >= 0x2000u) {
            const uint64_t head = spu_workload_fingerprint(run, 0x2000u);
            int id = 0;
            spu_lifted_entry_fn match = spu_workload_find_img(head, &id);
            if (match && (id == 300 || id == 301)) {
                entry = match;
                image_id = id;
                masked_fp = 0;
                snprintf(how, sizeof how, \" (R1 head=0x%016llX)\", (unsigned long long)head);
            }
        }")
    r1_hook(raw "static raw_spu s_spu[SPU_RAW_COUNT];"
        "static raw_spu s_spu[SPU_RAW_COUNT];
volatile long g_spu_raw_starts;
unsigned long spu_raw_host_tid(unsigned n)
{
    if (n >= SPU_RAW_COUNT || !s_spu[n].started || !s_spu[n].thread) return 0;
    return GetThreadId(s_spu[n].thread);
}")
    r1_hook(raw "if (!s->thread) RAW_XCHG(&s->started, 0);"
        "if (!s->thread) RAW_XCHG(&s->started, 0);
    else InterlockedIncrement(&g_spu_raw_starts);")
    file(CONFIGURE OUTPUT "${out}/spu_raw.c" CONTENT "@raw@" @ONLY)
    set(spurs_src "${R1_CE_ROOT}/libs/spurs/cellSpurs.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${spurs_src}")
    file(READ "${spurs_src}" spurs)
    if(r1_kick_wake GREATER -1)
        r1_hook(spurs "static void spurs_api_kick(struct SpursInst* si)"
            "#include \"${poll_wake}\"\nstatic void spurs_api_kick(struct SpursInst* si)")
        r1_hook(spurs "__atomic_fetch_add(&g_spurs_api_kicks, 1, __ATOMIC_RELAXED);"
            "__atomic_fetch_add(&g_spurs_api_kicks, 1, __ATOMIC_RELAXED);\n    spu_poll_kick();")
    endif()
    if(pin STREQUAL ce_admit_pin)
        set(lane_lookup "if (!si->ea || !si->kernel_live || lane >= si->nspus + si->nhandoff) continue;
        const unsigned index = lane < si->nspus ? lane : 6u + lane - si->nspus;")
        if(R1_CE_YORK_BENCH)
            r1_hook(spurs "static void spurs_stall_handoff(struct SpursInst* si, u32 ea, u32 enabled)"
                "volatile LONG r1_handoff_count;\nstatic void spurs_stall_handoff(struct SpursInst* si, u32 ea, u32 enabled)")
            r1_hook(spurs "spurs_slot_wake(si, hl);" "InterlockedIncrement(&r1_handoff_count);\n        spurs_slot_wake(si, hl);")
        endif()
    else()
    set(lane_lookup "if (!si->ea || !si->kernel_live || lane >= 2 * si->nspus || lane >= 12) continue;
        const unsigned index = lane;")
    # Each guest identity has a second host worker for a pinned list blocked
    # behind a persistent WWS job. CE owns the context per (instance,wid,SPU).
    r1_hook(spurs "struct SpursPmSlot slots[6];" "struct SpursPmSlot slots[12];")
    r1_hook(spurs "int image_id, busy;" "int image_id, busy;\n    ULONGLONG busy_since;")
    r1_hook(spurs "sn < si->nspus && sn < 6u" "sn < 2 * si->nspus && sn < 12u")
    r1_hook(spurs "sn < si->nspus; sn++" "sn < 2 * si->nspus; sn++")
    r1_hook(spurs "slot->spu_num = sn;" "slot->spu_num = sn % si->nspus;")
    r1_hook(spurs "slot->busy = 1;" "slot->busy_since = GetTickCount64();\n                slot->busy = 1;")
    r1_hook(spurs "if (!vm_read8(ea + wkl_info_off(wid) + 0x18 + sn))"
        "const u32 identity = slot->spu_num;
                const u32 priority = vm_read8(ea + wkl_info_off(wid) + 0x18 + identity);
                if (!priority)")
    r1_hook(spurs "continue; /* priority zero makes this physical lane ineligible */"
        "continue;
                const struct SpursPmSlot* peer = &si->slots[sn < si->nspus ? sn + si->nspus : identity];
                if (!peer->busy && sn >= si->nspus) continue;
                if (peer->busy) {
                    if (peer->wid == wid) continue;
                    u32 q;
                    for (q = 0; q < si->nspus; ++q)
                        if (q != identity && vm_read8(ea + wkl_info_off(wid) + 0x18 + q)) break;
                    if (q != si->nspus) continue;
                    const u32 holder = vm_read8(ea + wkl_info_off(peer->wid) + 0x18 + identity);
                    if ((!holder || priority >= holder) && GetTickCount64() - peer->busy_since < 50) continue;
                }")
    endif()
    # PORT_AUDIO_SPU_BOOST: raise the lane while it runs the sound list (OLD port).
    r1_hook(spurs "static DWORD WINAPI spurs_pm_worker(LPVOID p)"
        "#include \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/audio_lane_boost.inc\"\nstatic DWORD WINAPI spurs_pm_worker(LPVOID p)")
    r1_hook(spurs "ps3_tprof_thread('S', (uint32_t)slot->spu_num);"
        "ps3_tprof_thread('S', (uint32_t)slot->spu_num);\n    int r1_lane_prio = R1_LANE_PRIO_UNSET;")
    r1_hook(spurs "        spu_run_policy_module(slot->fn, slot->image_id, slot->pm, slot->pm_size,"
        "        r1_audio_lane_prio(&r1_lane_prio, slot->wid);\n        spu_run_policy_module(slot->fn, slot->image_id, slot->pm, slot->pm_size,")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/audio_lane_boost.inc")
    if(WIN32 AND R1_CE_SPU_STOP_FIXTURE)
        include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/spu_fixture/workers.cmake")
        r1_track_spurs()
        r1_tracked_workload(tracked)
        string(APPEND spurs "\n#include \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/spu_fixture/spurs_stop.inc\"\n")
    else()
        set(tracked "${spu}/spu_workload.c")
    endif()
    file(CONFIGURE OUTPUT "${out}/cellSpurs.c" CONTENT "@spurs@
unsigned long spurs_lane_host_tid(unsigned lane)
{
    for (int i = 0; i < MAX_SPURS_INST; ++i) {
        struct SpursInst* si = &s_inst[i];
        @lane_lookup@
        HANDLE h = si->slots[index].thread;
        if (h) return GetThreadId(h);
    }
    return 0;
}
" @ONLY)
    # CE SPURS needs host event flags. The R1 PPU thread manager does not
    # implement CE's optional priority-start handshake (off in private play).
    set(event_src "${R1_CE_ROOT}/runtime/syscalls/sys_event.c")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${event_src}")
    file(READ "${event_src}" events)
    r1_hook(events "ppu_thread_note_block(ctx->thread_id);   /* PS3_PRIO_START */" "")
    file(CONFIGURE OUTPUT "${out}/sys_event.c" CONTENT "@events@" @ONLY)
    r1_ce_interp(interp)
    set(${output} "${src};${out}/spu_raw.c;${out}/cellSpurs.c;${out}/sys_event.c;${interp};${tracked}" PARENT_SCOPE)
endfunction()

# S5: R1_SPU_INTERP_CENSUS=1 (ce_spu_census.h) on CE's interpreter entry and step, beside SPU_INTERP_STATS.
function(r1_ce_interp output)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/source_hook.cmake")
    set(spu "${R1_CE_ROOT}/runtime/spu")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${spu}/spu_interp.c"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ce_spu_census.h")
    file(READ "${spu}/spu_interp.c" interp)
    r1_hook(interp "#include \"../platform/mingw_timespec_get.h\"" "#include \"${spu}/../platform/mingw_timespec_get.h\"")
    r1_hook(interp "#include \"spu_interp_tables.inc\""
        "#include \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ce_spu_census.h\"\n#include \"${spu}/spu_interp_tables.inc\"")
    r1_hook(interp "    if (interp_stats_on()) {" "    if (interp_stats_on() | r1_census_on()) {")
    r1_hook(interp "        interp_stats_bump(s_ie_img, s_ie_pc, s_ie_cnt, owner, key);"
        "        if (s_is > 0) interp_stats_bump(s_ie_img, s_ie_pc, s_ie_cnt, owner, key);
        if (s_r1_census_on > 0) r1_census_enter(owner, key);")
    r1_hook(interp "        if (interp_stats_on()) interp_stats_step(ctx);"
        "        if (interp_stats_on()) interp_stats_step(ctx);
        if (s_r1_census_on > 0) r1_census_step();")
    set(out "${CMAKE_CURRENT_BINARY_DIR}/ce_spu/spu_interp.c")
    file(CONFIGURE OUTPUT "${out}" CONTENT "@interp@" @ONLY)
    set(${output} "${out}" PARENT_SCOPE)
endfunction()

function(r1_hook_spu_stop)
    set(honour "static void spu_honour_stop_request(spu_context* ctx)")
    if(channels MATCHES "CE_SPU_PRECISE_WAKE")
        set(precise "#define R1_SPU_ADDRESS_WAKE 1\nstatic int spu_precise_wake_on(void);\nstatic volatile LONG* spu_wake_word_of(const spu_context* ctx);\n")
        r1_hook(channels "return a->ctx->stop_request || spu_ch_ready"
            "return r1_spu_stopping() || a->ctx->stop_request || spu_ch_ready")
    else()
        set(precise "")
    endif()
    r1_hook(channels "${honour}"
        "${precise}#include \"${CMAKE_CURRENT_FUNCTION_LIST_DIR}/spu_fixture/spu_stop.inc\"\n${honour}")
    r1_hook(channels "if (!ctx->stop_request) return;"
        "if (!ctx->stop_request && !r1_spu_stopping()) return;")
    set(run "int spu_run_with_halt(void (*entry)(spu_context*), spu_context* ctx)\n{")
    r1_hook(channels "${run}" "${run}
    r1_spu_run frame;
    if (!r1_run_enter(&frame, ctx)) { ctx->status = SPU_STATUS_STOPPED; return 1; }")
    r1_hook(channels "    spu_float_mode_leave(fpcr_outer);\n    return halted;"
        "    spu_float_mode_leave(fpcr_outer);\n    r1_run_leave(&frame);\n    return halted;")
    set(wrch "void spu_wrch(spu_context* ctx, uint32_t channel, u128 value)\n{")
    r1_hook(channels "${wrch}" "${wrch}\n    spu_honour_stop_request(ctx);")
    r1_hook(channels "if (ctx->stop_request) {\n                yz_lockstep_block_end(ctx);"
        "if (ctx->stop_request || r1_spu_stopping()) {\n                yz_lockstep_block_end(ctx);")
    r1_hook(channels "&& !ctx->stop_request)" "&& !ctx->stop_request && !r1_spu_stopping())")
    set(channels "${channels}" PARENT_SCOPE)
endfunction()
