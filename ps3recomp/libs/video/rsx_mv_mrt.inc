/* R1_MV_MRT (default 0; 1 = on, 2 = on + per-pixel comparison with the motion pass)
 *
 * The motion pass (fsr_mv_replay) draws every opaque scene draw a second time
 * into the motion / depth targets, after the scene, against its final depth.
 * At 4K that is 10-25% of the scene's GPU time. With R1_MV_MRT the scene draw
 * itself writes the same two outputs as extra render targets: its pipeline gets
 * an "MRT variant" whose VS also runs the previous frame's transform (the motion
 * pass's mv_prv copy, b3) and whose PS writes the motion pass's exact outputs
 * after the game's colour. Draws that wrote their motion this way are "stamped"
 * and the motion pass skips them; everything else is drawn by it as before.
 *
 * Exactness. The motion pass tests each draw against the FINAL depth; a stamp is
 * written against the depth at the time of the draw. The two agree when
 *  - nothing after the stamp lowers the depth without writing its own motion:
 *    stamps only after the last depth clear / depth-writing non-motion draw of
 *    the segment (prescan at its first draw: the window);
 *  - nothing before the stamp that the motion pass draws later can land on it:
 *    every earlier motion draw left unstamped is drawn in the scene, writes
 *    depth with LESS / LEQUAL / ALWAYS and has no depth-raising draw (clear,
 *    GREATER-type or untested write) after it (else no more stamps this segment);
 *  - the stamped draw tests LESS / LEQUAL with no alpha test, KIL, stencil,
 *    polygon offset, depth bounds or logic op, and its viewport and scissor are
 *    exactly the motion pass's.
 * Remaining differences, all on ties: the motion pass pulls its depth 16 units
 * toward the camera (RSX_FSR_MV_BIAS) and compiles its own copy of the VS; on
 * coplanar layers the order of the two can differ. R1_MV_MRT=2 measures it. */

#define MRT_MAP_N 16384u
#define MRT_Q_N   4096u
typedef struct MrtJob {
    ID3D12PipelineState* key;      /* the scene pipeline (AddRef'd while mapped) */
    PsoRec rec;
    int vs_idx; u32 vs_hash, be, uhash, exp32, unorm, cube;
    volatile LONG state;           /* 0 registered, 1 queued, 2 done, 3 failed, 4 dead (flushed while queued) */
    ID3D12PipelineState* pso;
    char* vsrc; char* psrc; int gf;
} MrtJob;
static MrtJob* s_mrt_map[MRT_MAP_N]; static u32 s_mrt_cnt;
static SRWLOCK s_mrt_lock = SRWLOCK_INIT;
static MrtJob* s_mrt_q[MRT_Q_N]; static u32 s_mrt_qh, s_mrt_qt; static HANDLE s_mrt_ev;

static u32 s_mrt_stamp[MAX_DRAWS], s_mrt_drawn[MAX_DRAWS];
static u32 s_mrt_tok = 1;
static int s_mrt_live, s_mrt_om, s_mrt_broken;
static u32 s_mrt_d0, s_mrt_win, s_mrt_next; static int s_mrt_lastR;
static const OffRT* s_mrt_rt;
static ID3D12PipelineState *s_mrt_last_np, *s_mrt_last_mp; static UINT s_mrt_last_nrt;
/* statistics */
static u32 s_mrt_c_mvw, s_mrt_c_stamp, s_mrt_c_win, s_mrt_c_pref, s_mrt_c_vp, s_mrt_c_state, s_mrt_c_pend, s_mrt_c_fail,
           s_mrt_c_skip, s_mrt_c_seg, s_mrt_c_segoff, s_mrt_frames;
/* R1_MV_MRT=2: the scene pass's motion into these, the motion pass's into the real targets */
static ID3D12Resource *s_mrt_sh_mv, *s_mrt_sh_z; static D3D12_RESOURCE_STATES s_mrt_sh_mv_st, s_mrt_sh_z_st;
static ID3D12DescriptorHeap* s_mrt_sh_heap; static u32 s_mrt_sh_w, s_mrt_sh_h, s_mrt_sh_fr; static int s_mrt_sh_fail;
static ID3D12Resource* s_mrt_rb[4]; static u32 s_mrt_rb_pitch[4], s_mrt_rb_w, s_mrt_rb_h, s_mrt_rb_no, s_mrt_rb_nmrt;
static int s_mrt_rb_pend; static u32 s_mrt_disp_n;

static u32 mrt_slot(const void* p) { const u64 v = (u64)(uintptr_t)p >> 4; return (u32)((v * 0x9E3779B97F4A7C15ull) >> 40) & (MRT_MAP_N - 1u); }
static int mrt_zwrite(u32 cull) { return !(cull & 0x100u) || (cull & 0x400u); }
/* the D3D12 depth function the scene pipeline uses (vp_get_fp_pso), 0 = depth off */
static int mrt_zfunc(u32 cull)
{
    if (!(cull & 0x100u)) return (int)D3D12_COMPARISON_FUNC_LESS_EQUAL;
    if (!(cull & 0x200u)) return (cull & 0x400u) ? (int)D3D12_COMPARISON_FUNC_ALWAYS : 0;
    return (int)(((cull >> 12) & 7u) + 1u);
}
static int mrt_rx_blend(u32 b) { return (b & 1u) && !(((b >> 1) & 31u) == 2u && ((b >> 6) & 31u) == 1u); }

/* vp_get_fp_pso: a new scene pipeline. Only what an MRT variant can be made of is kept. */
static void mrt_register(ID3D12PipelineState* pso, const PsoRec* rec, int vs_idx, u32 vs_hash, u32 be,
                         u32 uhash, u32 exp32, u32 unorm, u32 cube)
{
    if (!pso || vs_idx < 0 || !rec->depth_enable || rec->stencil || rec->nrt < 1 || rec->nrt > 4) return;
    if (rec->depth_func != D3D12_COMPARISON_FUNC_LESS && rec->depth_func != D3D12_COMPARISON_FUNC_LESS_EQUAL) return;
    if ((rec->ext & (RSX_X_DBOUNDS | RSX_X_WIRE | RSX_X_POINTFILL)) || ((rec->ext >> RSX_X_LOGIC_SHIFT) & 7u) || rec->depth_bias || rec->slope_bias != 0.0f) return;
    if (mrt_rx_blend(rec->blend)) return;
    MrtJob* j = (MrtJob*)calloc(1, sizeof *j);
    if (!j) return;
    j->key = pso; j->rec = *rec; j->vs_idx = vs_idx; j->vs_hash = vs_hash; j->be = be;
    j->uhash = uhash; j->exp32 = exp32; j->unorm = unorm; j->cube = cube;
    AcquireSRWLockExclusive(&s_mrt_lock);
    int put = 0;
    if (s_mrt_cnt < MRT_MAP_N / 4u * 3u) {
        for (u32 i = mrt_slot(pso), k = 0; k < MRT_MAP_N; k++, i = (i + 1u) & (MRT_MAP_N - 1u)) {
            if (!s_mrt_map[i]) { s_mrt_map[i] = j; s_mrt_cnt++; put = 1; break; }
            if (s_mrt_map[i]->key == pso) break;
        }
    }
    if (put) pso->lpVtbl->AddRef(pso);
    ReleaseSRWLockExclusive(&s_mrt_lock);
    if (!put) free(j);
}
static void mrt_job_free(MrtJob* j)
{
    if (j->pso) j->pso->lpVtbl->Release(j->pso);
    free(j->vsrc); free(j->psrc); free(j);
}
/* fp_cache_flush (after the GPU wait): the scene pipelines go, so do their variants */
static void mrt_flush(void)
{
    AcquireSRWLockExclusive(&s_mrt_lock);
    for (u32 i = 0; i < MRT_MAP_N; i++) {
        MrtJob* j = s_mrt_map[i];
        if (!j) continue;
        s_mrt_map[i] = NULL;
        j->key->lpVtbl->Release(j->key);
        if (InterlockedCompareExchange(&j->state, 4, 1) == 1) continue;   /* the worker frees it */
        mrt_job_free(j);
    }
    s_mrt_cnt = 0;
    s_mrt_last_np = s_mrt_last_mp = NULL;
    ReleaseSRWLockExclusive(&s_mrt_lock);
}

/* ---- the variant's shader text ---- */
static char* mrt_vs_text(const char* base)
{
    static const char sigA[] = "VSOutput main(VSInput input) {";
    static const char sigB[] = "VSOutput main(uint _vid : SV_VertexID) {";
    static const char pos[] = "float4 pos:SV_Position;";
    static const char ret[] = "return Out;";
    const char* m = strstr(base, "VSOutput main(");
    if (!m || strstr(base, "rsx_vtex") || strstr(base, "register(b3)") || strstr(base, "register(b4)")) return NULL;
    const int gfv = !strncmp(m, sigB, sizeof sigB - 1);
    if (!gfv && strncmp(m, sigA, sizeof sigA - 1)) return NULL;
    const char* ps = strstr(base, pos);
    if (!ps || ps > m) return NULL;
    const char* r = strstr(m, ret);
    if (!r || strstr(r + 1, ret)) return NULL;
    /* the main with both motion outputs defined (zero; the new main sets them) */
    static const char rinit[] = "Out._mv_cur = (float4)0; Out._mv_prv = (float4)0; return Out;";
    const size_t ml = strlen(m), rp = (size_t)(r - m);
    char* mm = (char*)malloc(ml + sizeof rinit + 8);
    if (!mm) return NULL;
    memcpy(mm, m, rp); memcpy(mm + rp, rinit, sizeof rinit - 1);
    strcpy(mm + rp + sizeof rinit - 1, r + sizeof ret - 1);
    const size_t mml = strlen(mm);
    static const char* f1[] = { "VSOutput main(", "uint _vid : SV_VertexID" };
    static const char* t1[] = { "VSOutput _mv_scene(", "uint _vid" };
    static const char* f2[] = { "VSOutput main(", "uint _vid : SV_VertexID", "vp_c[", "vp_posscale", "vp_posoffset" };
    static const char* t2[] = { "VSOutput mv_prv(", "uint _vid", "vp_cp[", "vp_pps", "vp_ppo" };
    char* c1 = mv_subst(mm, mml, f1, t1, 2);
    char* c2 = mv_subst(mm, mml, f2, t2, 5);
    free(mm);
    if (!c1 || !c2) { free(c1); free(c2); return NULL; }
    static const char ins[] = " float4 _mv_cur:TEXCOORD10; float4 _mv_prv:TEXCOORD11;";
    static const char extra[] =
        "cbuffer VPPrev : register(b3) { float4 vp_cp[512]; float4 vp_pps; float4 vp_ppo; uint4 vp_pbr; };\n"
        "cbuffer MVK : register(b4) { float4 mv_k; };\n";
    const char* tail = gfv
        ? "VSOutput main(uint _vid : SV_VertexID) { VSOutput a = _mv_scene(_vid); VSOutput b = mv_prv(_vid);\n"
        : "VSOutput main(VSInput input) { VSOutput a = _mv_scene(input); VSOutput b = mv_prv(input);\n";
    static const char tail2[] =   /* fsr's motion VS, on the scene's own position */
        "    a._mv_cur = float4(a.pos.xy - mv_k.xy * a.pos.w, a.pos.zw); a._mv_prv = b.pos;\n"
        "    if (mv_k.w > 0.5) { a._mv_cur.z = mv_k.z; a._mv_prv.z = 1e30; } else a._mv_prv.z = mv_k.w < -0.5 ? -1.0 : 0.0; return a; }\n";
    const size_t pe = (size_t)(ps - base) + sizeof pos - 1, pre = (size_t)(m - base);
    const size_t L = pre + sizeof ins + sizeof extra + strlen(c1) + strlen(c2) + strlen(tail) + sizeof tail2 + 16;
    char* out = (char*)malloc(L);
    if (out) {
        size_t o = 0;
        memcpy(out, base, pe); o = pe;
        memcpy(out + o, ins, sizeof ins - 1); o += sizeof ins - 1;
        memcpy(out + o, base + pe, pre - pe); o += pre - pe;
        o += (size_t)sprintf(out + o, "%s%s\n%s\n%s%s", extra, c1, c2, tail, tail2);
    }
    free(c1); free(c2);
    return out;
}
static char* mrt_ps_text(const char* src, int nrt)
{
    static const char pos[] = "float4 position : SV_POSITION;";
    static const char sA[] = "float4 main(PSInput input) : SV_TARGET {";
    static const char sB[] = "PSOutput main(PSInput input) {";
    if (strstr(src, "SV_Depth") || strstr(src, "clip(") || strstr(src, "register(b4)")) return NULL;
    /* Every program carries the dynamic alpha-test discard (rsx_alphatest.x =
     * alpha_ctl bit 16); mrt_draw stamps only draws with that bit clear and no
     * KIL, so it cannot fire. Any other discard (KIL) rejects the program. */
    {   int nd = 0, na = 0;
        for (const char* q = strstr(src, "discard"); q; q = strstr(q + 7, "discard")) nd++;
        for (const char* q = strstr(src, "if (!_rp) discard;"); q; q = strstr(q + 18, "if (!_rp) discard;")) na++;
        if (nd != na) return NULL; }
    const char* ps = strstr(src, pos);
    const char* a = strstr(src, sA);
    const char* b = strstr(src, sB);
    if (!ps || (!a == !b)) return NULL;
    const char* m = a ? a : b;
    if (ps > m) return NULL;
    int nt = 1;
    if (b) {
        const char* s = strstr(src, "struct PSOutput");
        if (!s || s > b) return NULL;
        nt = 0;
        for (const char* q = strstr(s, "SV_TARGET"); q && q < b; q = strstr(q + 9, "SV_TARGET")) nt++;
    }
    if (nt != nrt) return NULL;   /* targets the game's program does not write: undefined both ways, not compared */
    static const char ins[] = " float4 _mv_cur:TEXCOORD10; float4 _mv_prv:TEXCOORD11;";
    const char* rename = a ? "float4 _scene_main(PSInput input) {" : "PSOutput _scene_main(PSInput input) {";
    const size_t ml = a ? sizeof sA - 1 : sizeof sB - 1;
    char wrap[2048]; int w = 0;
    w += snprintf(wrap + w, sizeof wrap - (size_t)w, "cbuffer MVK : register(b4) { float4 mv_k; };\nstruct _MvPsOut {");
    for (int t = 0; t < nrt; t++) w += snprintf(wrap + w, sizeof wrap - (size_t)w, " float4 t%d : SV_TARGET%d;", t, t);
    w += snprintf(wrap + w, sizeof wrap - (size_t)w, " float2 _mv : SV_TARGET%d; float _mz : SV_TARGET%d; };\n", nrt, nrt + 1);
    w += snprintf(wrap + w, sizeof wrap - (size_t)w, "_MvPsOut main(PSInput input) {\n    _MvPsOut o;\n");
    if (a) w += snprintf(wrap + w, sizeof wrap - (size_t)w, "    o.t0 = _scene_main(input);\n");
    else {
        w += snprintf(wrap + w, sizeof wrap - (size_t)w, "    PSOutput s = _scene_main(input);\n");
        for (int t = 0; t < nrt; t++) w += snprintf(wrap + w, sizeof wrap - (size_t)w, "    o.t%d = s.t%d;\n", t, t);
    }
    w += snprintf(wrap + w, sizeof wrap - (size_t)w, "%s",   /* fsr's motion PS */
        "    o._mz = input._mv_prv.z > 1e29 ? input._mv_cur.z : input._mv_prv.z < -0.5 ? (mv_k.w < -1.5 ? -3.0 : -1.0) - saturate(input.position.z) : input.position.z;\n"
        "    if (abs(input._mv_prv.w) < 1e-6 || abs(input._mv_cur.w) < 1e-6) o._mv = float2(0, 0);\n"
        "    else { float2 c = input._mv_cur.xy / input._mv_cur.w, p = input._mv_prv.xy / input._mv_prv.w; o._mv = (p - c) * float2(0.5, -0.5); }\n"
        "    return o;\n}\n");
    if (w <= 0 || (size_t)w >= sizeof wrap) return NULL;
    const size_t sl = strlen(src), pe = (size_t)(ps - src) + sizeof pos - 1, mo = (size_t)(m - src);
    char* out = (char*)malloc(sl + sizeof ins + strlen(rename) + (size_t)w + 16);
    if (!out) return NULL;
    size_t o = 0;
    memcpy(out, src, pe); o = pe;
    memcpy(out + o, ins, sizeof ins - 1); o += sizeof ins - 1;
    memcpy(out + o, src + pe, mo - pe); o += mo - pe;
    memcpy(out + o, rename, strlen(rename)); o += strlen(rename);
    memcpy(out + o, src + mo + ml, sl - mo - ml); o += sl - mo - ml;
    memcpy(out + o, wrap, (size_t)w); o += (size_t)w;
    out[o] = 0;
    return out;
}
static ID3D12PipelineState* mrt_build(MrtJob* j)
{
    char* vt = NULL; char* pt = NULL;
    if (j->gf) { size_t n = 0; char* g = gf_make_text(j->vsrc, &n); if (g) { vt = mrt_vs_text(g); free(g); } }
    else vt = mrt_vs_text(j->vsrc);
    pt = mrt_ps_text(j->psrc, (int)j->rec.nrt);
    ID3D12PipelineState* pso = NULL;
    ID3DBlob *vb = NULL, *pb = NULL, *e = NULL;
    if (vt && pt &&
        SUCCEEDED(shc_compile(vt, strlen(vt), "mrt_mv_vs", "main", "vs_5_0", &vb, &e)) && vb) {
        if (e) { e->lpVtbl->Release(e); e = NULL; }
        if (SUCCEEDED(shc_compile(pt, strlen(pt), "mrt_mv_ps", "main", "ps_5_0", &pb, &e)) && pb) {
            D3D12_INPUT_ELEMENT_DESC il[16];
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pd;
            pso_desc_from_rec(&pd, &j->rec, vb->lpVtbl->GetBufferPointer(vb), vb->lpVtbl->GetBufferSize(vb),
                              pb->lpVtbl->GetBufferPointer(pb), pb->lpVtbl->GetBufferSize(pb), il);
            const UINT n = j->rec.nrt;
            pd.BlendState.IndependentBlendEnable = TRUE;   /* RT1..n-1 already hold RT0's state when it was off */
            for (UINT k = n; k < n + 2u; k++) {
                D3D12_RENDER_TARGET_BLEND_DESC* bd = &pd.BlendState.RenderTarget[k];
                memset(bd, 0, sizeof *bd);
                bd->SrcBlend = bd->SrcBlendAlpha = D3D12_BLEND_ONE; bd->DestBlend = bd->DestBlendAlpha = D3D12_BLEND_ZERO;
                bd->BlendOp = bd->BlendOpAlpha = D3D12_BLEND_OP_ADD; bd->LogicOp = D3D12_LOGIC_OP_NOOP;
                bd->RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            }
            pd.NumRenderTargets = n + 2u;
            pd.RTVFormats[n] = DXGI_FORMAT_R16G16_FLOAT; pd.RTVFormats[n + 1u] = DXGI_FORMAT_R32_FLOAT;
            if (FAILED(pso_create_rec(&pd, &j->rec, &pso))) pso = NULL;
        }
    }
    if (!pso) {
        static volatile LONG nf = 0;
        if (InterlockedIncrement(&nf) <= 4) {
            fprintf(stderr, "[MV-MRT] variant failed (vs 0x%08X fp 0x%08X%s%s): %s -- those draws keep the motion pass%c",
                    j->vs_hash, j->uhash, vt ? "" : ", VS text", pt ? "" : ", PS text",
                    e ? (const char*)e->lpVtbl->GetBufferPointer(e) : "no pipeline", 10);
            if (vt) { FILE* f = fopen("logs/mv_mrt_fail_vs.hlsl", "w"); if (f) { fputs(vt, f); fclose(f); } }
            if (pt) { FILE* f = fopen("logs/mv_mrt_fail_ps.hlsl", "w"); if (f) { fputs(pt, f); fclose(f); } }
        }
    }
    if (e) e->lpVtbl->Release(e);
    if (vb) vb->lpVtbl->Release(vb);
    if (pb) pb->lpVtbl->Release(pb);
    free(vt); free(pt);
    return pso;
}
static DWORD WINAPI mrt_worker(LPVOID p)
{
    (void)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        WaitForSingleObject(s_mrt_ev, INFINITE);
        for (;;) {
            MrtJob* j = NULL;
            AcquireSRWLockExclusive(&s_mrt_lock);
            if (s_mrt_qh != s_mrt_qt) { j = s_mrt_q[s_mrt_qh % MRT_Q_N]; s_mrt_qh++; }
            ReleaseSRWLockExclusive(&s_mrt_lock);
            if (!j) break;
            ID3D12PipelineState* pso = j->state == 4 ? NULL : mrt_build(j);
            free(j->vsrc); free(j->psrc); j->vsrc = j->psrc = NULL;
            j->pso = pso;
            MemoryBarrier();
            if (InterlockedCompareExchange(&j->state, pso ? 2 : 3, 1) != 1) mrt_job_free(j);   /* flushed meanwhile */
        }
    }
    return 0;
}
/* render thread: queue the variant's build (copies of the two programs' text) */
static void mrt_enqueue(MrtJob* j)
{
    const int gfv = j->vs_idx >= VP_VS_CACHE;
    const int vreal = gfv ? j->vs_idx - VP_VS_CACHE : j->vs_idx;   /* the slot the motion pass reads (mv_get_vs) */
    char* vs = NULL; char* ps = NULL;
    AcquireSRWLockShared(&s_vs_lock);
    if (vreal >= 0 && vreal < s_d3d.vp_vs_n && s_d3d.vp_vs[vreal].hash == j->vs_hash && s_d3d.vp_vs[vreal].src && !s_d3d.vp_vs[vreal].pending)
        vs = _strdup(s_d3d.vp_vs[vreal].src);
    if (j->be < FP_BLOB_CACHE) {
        const FPBlobEntry* b = &s_fp_blob[j->be];
        if (b->used && b->mrt_src && b->uhash == j->uhash && b->exp32 == j->exp32 && b->unorm == j->unorm && b->cube == j->cube)
            ps = _strdup(b->mrt_src);
    }
    ReleaseSRWLockShared(&s_vs_lock);
    if (!vs || !ps || s_mrt_qt - s_mrt_qh >= MRT_Q_N) { free(vs); free(ps); j->state = 3; return; }
    j->vsrc = vs; j->psrc = ps; j->gf = gfv;
    if (!s_mrt_ev) {
        s_mrt_ev = CreateEventA(NULL, FALSE, FALSE, NULL);
        if (!s_mrt_ev || !CreateThread(NULL, 1u << 20, mrt_worker, NULL, 0, NULL)) { j->state = 3; return; }
    }
    j->state = 1;
    s_mrt_q[s_mrt_qt % MRT_Q_N] = j; s_mrt_qt++;
    SetEvent(s_mrt_ev);
}
/* the MRT variant of a scene pipeline: NULL = none (yet); *why 1 pending, 2 none */
static ID3D12PipelineState* mrt_variant(ID3D12PipelineState* np, int* why)
{
    if (np == s_mrt_last_np && s_mrt_last_mp) return s_mrt_last_mp;
    ID3D12PipelineState* r = NULL; *why = 2;
    AcquireSRWLockExclusive(&s_mrt_lock);
    for (u32 i = mrt_slot(np), k = 0; k < MRT_MAP_N; k++, i = (i + 1u) & (MRT_MAP_N - 1u)) {
        MrtJob* j = s_mrt_map[i];
        if (!j) break;
        if (j->key != np) continue;
        if (j->state == 0) mrt_enqueue(j);
        if (j->state == 1) *why = 1;
        else if (j->state == 2) { r = j->pso; *why = 0; s_mrt_last_nrt = j->rec.nrt; }
        break;
    }
    ReleaseSRWLockExclusive(&s_mrt_lock);
    if (r) { s_mrt_last_np = np; s_mrt_last_mp = r; }
    return r;
}

/* ---- R1_MV_MRT=2: shadow targets and the comparison ---- */
static D3D12_CPU_DESCRIPTOR_HANDLE mrt_sh_rtv(int i)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h; s_mrt_sh_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(s_mrt_sh_heap, &h);
    h.ptr += (u64)i * s_d3d.device->lpVtbl->GetDescriptorHandleIncrementSize(s_d3d.device, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    return h;
}
/* fsr_mv_begin, the frame's first use of the motion targets */
static void mrt_frame_clear(const float* zc)
{
    if (mrt_env() != 2 || s_mrt_sh_fail) return;
    ID3D12Device* dv = s_d3d.device;
    if (!s_mrt_sh_mv || s_mrt_sh_w != s_fsr_cw || s_mrt_sh_h != s_fsr_ch) {
        static const float z4[4] = {0, 0, 0, 0}, o4[4] = {1, 1, 1, 1};
        if (s_mrt_sh_mv) grave_defer(s_mrt_sh_mv);
        if (s_mrt_sh_z) grave_defer(s_mrt_sh_z);
        s_mrt_sh_mv = s_mrt_sh_z = NULL;
        if (!s_mrt_sh_heap) {
            D3D12_DESCRIPTOR_HEAP_DESC hd = {0}; hd.NumDescriptors = 2; hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            if (FAILED(dv->lpVtbl->CreateDescriptorHeap(dv, &hd, &IID_ID3D12DescriptorHeap, (void**)&s_mrt_sh_heap))) { s_mrt_sh_heap = NULL; s_mrt_sh_fail = 1; return; }
        }
        s_mrt_sh_mv = fsr_tex(s_fsr_cw, s_fsr_ch, DXGI_FORMAT_R16G16_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, z4);
        s_mrt_sh_z = fsr_tex(s_fsr_cw, s_fsr_ch, DXGI_FORMAT_R32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET, o4);
        if (!s_mrt_sh_mv || !s_mrt_sh_z) { fprintf(stderr, "[MV-MRT] comparison targets: allocation failed -- no comparison%c", 10); s_mrt_sh_fail = 1; return; }
        s_mrt_sh_mv_st = s_mrt_sh_z_st = D3D12_RESOURCE_STATE_RENDER_TARGET;
        s_mrt_sh_w = s_fsr_cw; s_mrt_sh_h = s_fsr_ch;
        dv->lpVtbl->CreateRenderTargetView(dv, s_mrt_sh_mv, NULL, mrt_sh_rtv(0));
        dv->lpVtbl->CreateRenderTargetView(dv, s_mrt_sh_z, NULL, mrt_sh_rtv(1));
    }
    static const float z4[4] = {0, 0, 0, 0};
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    fsr_barrier(s_mrt_sh_mv, &s_mrt_sh_mv_st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    fsr_barrier(s_mrt_sh_z, &s_mrt_sh_z_st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cl->lpVtbl->ClearRenderTargetView(cl, mrt_sh_rtv(0), z4, 0, NULL);
    cl->lpVtbl->ClearRenderTargetView(cl, mrt_sh_rtv(1), zc, 0, NULL);
    s_mrt_sh_fr = s_fsr_frame_r + 1u;
}
/* the replay's second pass (mode 2): 0 = no comparison targets this frame */
static int mrt_shadow_rtv(D3D12_CPU_DESCRIPTOR_HANDLE* out2)
{
    if (mrt_env() != 2 || s_mrt_sh_fail || !s_mrt_sh_mv || s_mrt_sh_fr != s_fsr_frame_r + 1u) return 0;
    fsr_barrier(s_mrt_sh_mv, &s_mrt_sh_mv_st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    fsr_barrier(s_mrt_sh_z, &s_mrt_sh_z_st, D3D12_RESOURCE_STATE_RENDER_TARGET);
    out2[0] = mrt_sh_rtv(0); out2[1] = mrt_sh_rtv(1);
    return 1;
}
static float mrt_h2f(u16 h)
{
    const u32 s = (u32)(h >> 15) << 31, e = (h >> 10) & 31u, m = h & 1023u;
    u32 f;
    if (!e) { if (!m) f = s; else { float v = (float)m / 16777216.0f; memcpy(&f, &v, 4); f |= s; } }
    else if (e == 31) f = s | 0x7F800000u | (m << 13);
    else f = s | ((e + 112u) << 23) | (m << 13);
    float r; memcpy(&r, &f, 4); return r;
}
static void mrt_diff_read(void)
{
    if (!s_mrt_rb_pend || (int)(s_done_no - s_mrt_rb_no) <= 0) return;
    s_mrt_rb_pend = 0;
    const u8* p[4] = {0};
    D3D12_RANGE rr = {0, 0};
    int ok = 1;
    for (int i = 0; i < 4; i++)
        if (FAILED(s_mrt_rb[i]->lpVtbl->Map(s_mrt_rb[i], 0, NULL, (void**)&p[i])) || !p[i]) { ok = 0; p[i] = NULL; }
    if (ok) {
        u32 dmv = 0, dz = 0; float mmv = 0.0f, mz = 0.0f;
        for (u32 y = 0; y < s_mrt_rb_h; y++) {
            const u32* a = (const u32*)(p[0] + (size_t)y * s_mrt_rb_pitch[0]);
            const u32* b = (const u32*)(p[2] + (size_t)y * s_mrt_rb_pitch[2]);
            const u32* za = (const u32*)(p[1] + (size_t)y * s_mrt_rb_pitch[1]);
            const u32* zb = (const u32*)(p[3] + (size_t)y * s_mrt_rb_pitch[3]);
            for (u32 x = 0; x < s_mrt_rb_w; x++) {
                if (a[x] != b[x]) {
                    dmv++;
                    const float d0 = fabsf(mrt_h2f((u16)a[x]) - mrt_h2f((u16)b[x])), d1 = fabsf(mrt_h2f((u16)(a[x] >> 16)) - mrt_h2f((u16)(b[x] >> 16)));
                    if (d0 > mmv) mmv = d0;
                    if (d1 > mmv) mmv = d1;
                }
                if (za[x] != zb[x]) {
                    dz++;
                    float fa, fb; memcpy(&fa, &za[x], 4); memcpy(&fb, &zb[x], 4);
                    const float dd = fabsf(fa - fb);
                    if (dd > mz) mz = dd;
                }
            }
        }
        fprintf(stderr, "[MV-MRT] diff: %u of %u motion pixels differ (max %.6g UV), %u depth pixels differ (max %.6g), %u draws from the scene pass%c",
                dmv, s_mrt_rb_w * s_mrt_rb_h, (double)mmv, dz, (double)mz, s_mrt_rb_nmrt, 10);
    }
    for (int i = 0; i < 4; i++) if (p[i]) s_mrt_rb[i]->lpVtbl->Unmap(s_mrt_rb[i], 0, &rr);
}
/* fsr_dispatch, before the camera fill: every 120th frame, both pairs of targets to the CPU */
static void mrt_diff_capture(void)
{
    if (mrt_env() != 2) return;
    mrt_diff_read();
    if (s_mrt_rb_pend || s_mrt_sh_fail || !s_mrt_sh_mv || s_mrt_sh_fr != s_fsr_frame_r + 1u) return;
    if (s_mrt_disp_n++ % 120u) return;
    ID3D12Device* dv = s_d3d.device;
    ID3D12Resource* src[4] = { s_fsr_mv, s_fsr_z, s_mrt_sh_mv, s_mrt_sh_z };
    D3D12_RESOURCE_STATES* st[4] = { &s_fsr_mv_st, &s_fsr_z_st, &s_mrt_sh_mv_st, &s_mrt_sh_z_st };
    if (s_mrt_rb_w != s_fsr_cw || s_mrt_rb_h != s_fsr_ch) {
        for (int i = 0; i < 4; i++) if (s_mrt_rb[i]) { grave_defer(s_mrt_rb[i]); s_mrt_rb[i] = NULL; }
        s_mrt_rb_w = s_fsr_cw; s_mrt_rb_h = s_fsr_ch;
    }
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp[4];
    for (int i = 0; i < 4; i++) {
        D3D12_RESOURCE_DESC d; src[i]->lpVtbl->GetDesc(src[i], &d);
        UINT64 total = 0;
        dv->lpVtbl->GetCopyableFootprints(dv, &d, 0, 1, 0, &fp[i], NULL, NULL, &total);
        s_mrt_rb_pitch[i] = fp[i].Footprint.RowPitch;
        if (!s_mrt_rb[i]) {
            D3D12_HEAP_PROPERTIES hp = {0}; hp.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC bd = {0};
            bd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; bd.Width = total; bd.Height = 1; bd.DepthOrArraySize = 1;
            bd.MipLevels = 1; bd.SampleDesc.Count = 1; bd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            if (FAILED(dv->lpVtbl->CreateCommittedResource(dv, &hp, D3D12_HEAP_FLAG_NONE, &bd, D3D12_RESOURCE_STATE_COPY_DEST,
                                                           NULL, &IID_ID3D12Resource, (void**)&s_mrt_rb[i]))) {
                s_mrt_rb[i] = NULL; s_mrt_sh_fail = 1;
                fprintf(stderr, "[MV-MRT] comparison readback: allocation failed -- no comparison%c", 10);
                return;
            }
        }
    }
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    for (int i = 0; i < 4; i++) {
        fsr_barrier(src[i], st[i], D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_TEXTURE_COPY_LOCATION dl, sl;
        dl.pResource = s_mrt_rb[i]; dl.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dl.PlacedFootprint = fp[i];
        sl.pResource = src[i]; sl.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; sl.SubresourceIndex = 0;
        cl->lpVtbl->CopyTextureRegion(cl, &dl, 0, 0, 0, &sl, NULL);
    }
    s_mrt_rb_no = s_submit_no;   /* in the batch after it: done once s_done_no passes it */
    s_mrt_rb_pend = 1;
    s_mrt_rb_nmrt = s_mrt_c_stamp;
}

/* ---- the draw loop ---- */
static int mrt_stamped(u32 d) { return d < MAX_DRAWS && s_mrt_stamp[d] == s_mrt_tok; }
/* fsr_mv_replay: the draws it skipped (their motion came from the scene pass) */
static void mrt_note_replay(u32 nmrt)
{
    s_mrt_c_skip += nmrt;
}
static void mrt_stats(void)
{
    if (++s_mrt_frames < 600u) return;
    fprintf(stderr, "[MV-MRT] %u frames: %u scene draws wrote their motion (%u skipped by the motion pass) of %u motion draws;"
                    " not: %u before the window, %u after an unsafe draw, %u viewport, %u state, %u pipeline pending, %u no pipeline;"
                    " %u segments (%u ineligible)%c",
            s_mrt_frames, s_mrt_c_stamp, s_mrt_c_skip, s_mrt_c_mvw, s_mrt_c_win, s_mrt_c_pref, s_mrt_c_vp, s_mrt_c_state,
            s_mrt_c_pend, s_mrt_c_fail, s_mrt_c_seg, s_mrt_c_segoff, 10);
    s_mrt_frames = s_mrt_c_stamp = s_mrt_c_skip = s_mrt_c_mvw = s_mrt_c_win = s_mrt_c_pref = s_mrt_c_vp = 0;
    s_mrt_c_state = s_mrt_c_pend = s_mrt_c_fail = s_mrt_c_seg = s_mrt_c_segoff = 0;
}
static int mrt_auger_skip(const D3D12DrawRecord* q)   /* the draw loop's RSX_AUGER_FX rule */
{
    static int ax = -1; if (ax < 0) { const char* e = getenv("RSX_AUGER_FX"); ax = e ? atoi(e) : 1; }
    return q->fp_addr == 0x016764C1u && ax != 2 && (!ax || !(q->gbc_mask & 2u));
}
/* The segment's first scene draw d (the motion pass will cover [d, its end)). */
static void mrt_seg_begin(u32 d, int want, const int* wantm, u32 want_zoff)
{
    if (++s_mrt_tok == 0) s_mrt_tok = 1;
    s_mrt_live = 0; s_mrt_broken = 0;
    if (mrt_env() != 1 && mrt_env() != 2) return;
    s_mrt_c_seg++;
    static int dis = -1;
    if (dis < 0) { dis = getenv("RSX_DEPTH_FORCE") || getenv("DEPTH_OFF") || getenv("CMASK_FORCE") || getenv("CULL_OFF") || getenv("CULL_FLIP") ? 1 : 0;
                   if (dis) fprintf(stderr, "[MV-MRT] off: a depth / cull / mask debug override is set%c", 10); }
    if (want < 0 || dis || s_fsr_ab == 4 || s_fsr_ab == 5 || fsr_dbg_view() || s_fsr_done || !fsr_live() || !mv_init() ||
        want != s_fsr_slot || s_mrt_p_b3 < 0 || !s_fsr_hist) { s_mrt_c_segoff++; return; }
    const OffRT* rt = &s_d3d.off_rt[want];
    if (SC(rt->w) != s_fsr_cw || SC(rt->h) != s_fsr_ch) { s_mrt_c_segoff++; return; }
    fsr_mv_begin();   /* the motion targets: render-target state, cleared on the frame's first use */
    { D3D12_CPU_DESCRIPTOR_HANDLE sh[2];
      if (mrt_env() == 2 && !mrt_shadow_rtv(sh)) { s_mrt_c_segoff++; return; } }
    /* prescan to the segment's end (or past it: only ever fewer stamps) */
    int lastC = -1, lastR = -1;
    u32 du = 0;
    for (u32 e = d; e < T_DRAWCNT && e < MAX_DRAWS; e++) {
        const D3D12DrawRecord* q = &T_DRAWS[e];
        if (!q->is_vp) continue;
        if (q->is_blit) break;
        const int qw = !q->rt_off ? -1 : rt_variants() ? q->rt_slot : off_rt_find(q->rt_off);
        if (qw != want) break;
        int same = 1;
        for (int m = 0; m < 3; m++) {
            const int wm = !q->rt_mrt[m] ? -1 : rt_variants() ? q->rt_mrt_slot[m] : off_rt_find(q->rt_mrt[m]);
            if (wm != wantm[m]) same = 0;
        }
        if (!same || ((zeta_keyed() && qw >= 0) ? q->zeta_off : 0) != want_zoff) break;
        if (q->is_clear) { if (q->clear_mask & 1u) lastC = lastR = (int)e; continue; }
        if (q->fp_addr && fpkill_match(q->fp_addr)) continue;
        D3D12DrawRecord tmp; const D3D12DrawRecord* c = q;
        if (q->fp_addr && !mrt_auger_skip(q) &&
            ((s_fpnb_n && fp_in(s_fpnb, s_fpnb_n, q->fp_addr)) || (s_fpnd_n && fp_in(s_fpnd, s_fpnd_n, q->fp_addr)))) {
            tmp = *q;   /* what the loop will make of it */
            if (s_fpnb_n && fp_in(s_fpnb, s_fpnb_n, q->fp_addr)) tmp.blend_key = 0;
            if (s_fpnd_n && fp_in(s_fpnd, s_fpnd_n, q->fp_addr)) tmp.cull &= ~0x200u;
            c = &tmp;
        }
        if (!mrt_zwrite(c->cull)) continue;
        const int f = mrt_zfunc(c->cull);
        if (f && f != D3D12_COMPARISON_FUNC_NEVER && f != D3D12_COMPARISON_FUNC_LESS && f != D3D12_COMPARISON_FUNC_EQUAL &&
            f != D3D12_COMPARISON_FUNC_LESS_EQUAL) lastR = (int)e;   /* may raise the depth */
        int rx = 0, zf = 0;
        const int mvw = mv_classify(c, rt, &rx, &zf, 0, &du, &du, &du) && !rx && !zf;
        if (!mvw || !mv_get_pso(c, 0, 0, 0)) lastC = (int)e;   /* writes depth, not its motion */
    }
    s_mrt_d0 = s_mrt_next = d;
    s_mrt_win = (u32)(lastC + 1);
    s_mrt_lastR = lastR;
    s_mrt_rt = rt;
    s_mrt_live = 1;
}
/* fsr_mv_replay: the segment ends (its stamps stay readable until the next one begins) */
static void mrt_seg_end(void)
{
    if (s_mrt_live) mrt_stats();
    s_mrt_live = 0; s_mrt_om = 0;
}
/* 1 = draw e, left to the motion pass, could land on a later stamp there */
static int mrt_hazard(u32 e)
{
    const D3D12DrawRecord* q = &T_DRAWS[e];
    if (!q->is_vp || q->is_clear || q->fsr != 1 || s_mrt_stamp[e] == s_mrt_tok) return 0;
    int rx = 0, zf = 0; u32 du = 0;
    if (!mv_classify(q, s_mrt_rt, &rx, &zf, 0, &du, &du, &du) || rx) return 0;
    if (zf || s_mrt_drawn[e] != s_mrt_tok || !mrt_zwrite(q->cull)) return 1;
    const int f = mrt_zfunc(q->cull);
    if (f != D3D12_COMPARISON_FUNC_LESS && f != D3D12_COMPARISON_FUNC_LESS_EQUAL && f != D3D12_COMPARISON_FUNC_ALWAYS) return 1;
    return (int)e < s_mrt_lastR;
}
static void mrt_om_restore(const rsx_mtr_rp_base* rpb, D3D12_CPU_DESCRIPTOR_HANDLE dsv)
{
    s_d3d.cmd_list->lpVtbl->OMSetRenderTargets(s_d3d.cmd_list, rpb->nrt, rpb->rtv, FALSE, &dsv);
    s_mrt_om = 0;
}
/* Every draw of the loop while a segment is live (or the motion targets are bound),
 * after its state is set: the pipeline it is to be drawn with. */
static ID3D12PipelineState* mrt_draw(const D3D12DrawRecord* dr, u32 d, ID3D12PipelineState* np,
                                     const D3D12_VIEWPORT* fvp, const D3D12_RECT* fsc,
                                     const rsx_mtr_rp_base* rpb, D3D12_CPU_DESCRIPTOR_HANDLE dsv)
{
    if (!s_mrt_live || d >= MAX_DRAWS) { if (s_mrt_om) mrt_om_restore(rpb, dsv); return np; }
    s_mrt_drawn[d] = s_mrt_tok;
    ID3D12PipelineState* mp = NULL;
    int rx = 0, zf = 0; u32 du = 0;
    if (dr->fsr == 1 && mv_classify(dr, s_mrt_rt, &rx, &zf, 0, &du, &du, &du) && !rx) {
        s_mrt_c_mvw++;
        int why = 0;
        if (zf) s_mrt_c_state++;
        else if (s_mrt_broken) s_mrt_c_pref++;
        else if (d < s_mrt_win) s_mrt_c_win++;
        else {
            for (u32 e = s_mrt_next; e < d; e++)
                if (mrt_hazard(e)) { s_mrt_broken = 1; break; }
            s_mrt_next = d;
            const int f = mrt_zfunc(dr->cull);
            D3D12_VIEWPORT vp; D3D12_RECT sc;
            fsr_mv_vp(dr, (float)s_mrt_rt->w, (float)s_mrt_rt->h, &vp, &sc);
            if (s_mrt_broken) s_mrt_c_pref++;
            else if (!fvp || memcmp(&vp, fvp, sizeof vp) || memcmp(&sc, fsc, sizeof sc)) s_mrt_c_vp++;
            else if ((f != D3D12_COMPARISON_FUNC_LESS && f != D3D12_COMPARISON_FUNC_LESS_EQUAL) || ((dr->alpha_ctl >> 16) & 1u) ||
                     fp_kil_has(dr->fp_addr) || (dr->cull >> 16) || ((dr->cmask >> 4) & (RSX_X_DBOUNDS | RSX_X_WIRE | RSX_X_POINTFILL)) ||
                     ((dr->cmask >> 4 >> RSX_X_LOGIC_SHIFT) & 7u) || rpb->nrt > 4) s_mrt_c_state++;
            else if (!mv_get_pso(dr, 0, 0, 0)) s_mrt_c_pend++;   /* the motion pass would not draw it either */
            else if (!(mp = mrt_variant(np, &why))) { if (why == 1) s_mrt_c_pend++; else s_mrt_c_fail++; }
            else if (s_mrt_last_nrt != rpb->nrt) { mp = NULL; s_mrt_c_state++; }   /* its two outputs follow the pipeline's targets */
        }
    }
    if (!mp) { if (s_mrt_om) mrt_om_restore(rpb, dsv); return np; }
    ID3D12GraphicsCommandList* cl = s_d3d.cmd_list;
    D3D12_CPU_DESCRIPTOR_HANDLE rh[6];
    const UINT n = rpb->nrt;
    for (UINT i = 0; i < n; i++) rh[i] = rpb->rtv[i];
    if (mrt_env() == 2) { D3D12_CPU_DESCRIPTOR_HANDLE sh[2]; mrt_shadow_rtv(sh); rh[n] = sh[0]; rh[n + 1] = sh[1]; }
    else { rh[n] = fsr_rtv(0); rh[n + 1] = fsr_rtv(1); }
    cl->lpVtbl->OMSetRenderTargets(cl, n + 2u, rh, FALSE, &dsv);
    s_mrt_om = 1;
    cl->lpVtbl->SetGraphicsRootConstantBufferView(cl, (UINT)s_mrt_p_b3, s_fsr_hist->lpVtbl->GetGPUVirtualAddress(s_fsr_hist) + dr->fsr_prev);
    { float k[4] = { dr->fsr_jnx, dr->fsr_jny, (float)d, 0.0f };   /* as fsr_mv_replay */
      if (s_cf_armed && dr->fsr_mt == 0) k[3] = -1.0f;
      else if (s_cf_armed && dr->fsr_mt == 5) k[3] = -2.0f;
      cl->lpVtbl->SetGraphicsRoot32BitConstants(cl, (UINT)s_mrt_p_b4, 4, k, 0); }
    s_mrt_stamp[d] = s_mrt_tok;
    s_mrt_next = d + 1u;
    s_mrt_c_stamp++;
    return mp;
}
/* the loop's pipeline filter: np is already bound as its MRT variant */
static int mrt_bound_as(ID3D12PipelineState* np, ID3D12PipelineState* cur)
{
    return s_mrt_live && cur && np == s_mrt_last_np && cur == s_mrt_last_mp;
}
