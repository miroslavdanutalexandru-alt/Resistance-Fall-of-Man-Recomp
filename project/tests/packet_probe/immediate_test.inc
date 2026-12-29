#define CHECK_IMM(expr) do { if (!(expr)) { \
    fprintf(stderr,"immediate:%d %s (outcome %s)\n",__LINE__,#expr,r1_outcome ? r1_outcome : "-"); return 0; \
} } while (0)

static void imm_run(u32 method, const float* values, u32 n, int bulk)
{
    u32 words[4];
    for (u32 i = 0; i < n; ++i) {
        u32 bits;
        memcpy(&bits, values+i, 4);
        if (!bulk) rsx_draw_engine_method(method + 4*i, bits);
        words[i] = ps3_bswap32(bits);
    }
    if (bulk) rsx_draw_engine_method_run(method, 4, n, (const u8*)words);
}

int fixture_immediate(void)
{
    void (*m)(u32,u32) = rsx_draw_engine_method;
    const float pos[][4] = {{-1,-1,-1,1},{3,-1,-1,1},{-1,3,-1,1}};
    const float uv[][2] = {{0,1},{2,1},{0,-1}};
    const u32 methods[] = {0x1880,0x1500,0x1c00};
    u32* regs;
    const u8* klass;
    CHECK_IMM(rsx_draw_engine_store_view(&regs,&klass));
    m(0x194,0xfeed0000); m(0x200,256u<<16); m(0x204,256u<<16);
    m(0x210,0x40000); m(0x220,1);
    m(0x1740,0x71042); m(0x1680,0xfffffff0);
    m(0x194c,0);
    imm_run(0x1880,pos[0],2,1);
    CHECK_IMM(!dc.n_immediate);
    m(0x1808,6); m(0x1808,0);
    CHECK_IMM(!dc.n_packets && !dc.n_immediate);
    m(0x1808,6); imm_run(0x18c0,uv[0],2,1); m(0x1500,0); m(0x1504,0); m(0x1808,0);
    CHECK_IMM(!dc.n_packets && !dc.n_immediate);
    for (u32 k = 0; k < 3; ++k) for (int bulk = 0; bulk <= 1; ++bulk) {
        CHECK_IMM(klass[(methods[k]+4*(k+1))>>2] != 0);
        m(0x1808,6);
        for (u32 i = 0; i < 3; ++i) {
            imm_run(0x18c0,uv[i],2,bulk);
            imm_run(methods[k],pos[i],k+2,bulk);
        }
        imm_run(0x18c0,uv[0],2,bulk);
        m(0x1808,0);
        CHECK_IMM(dc.n_immediate == 3 && dc.n_verts == 3 && dc.out_verts);
        CHECK_IMM(r1_outcome && !strncmp(r1_outcome,"OK",2));
        CHECK_IMM(dc.layout.slot_by_attr[8] >= 0 && dc.layout.slot_by_attr[3] >= 0);
        for (u32 i = 0; i < 3; ++i) {
            const float* v = (const float*)(dc.out_verts + i * dc.layout.stride);
            CHECK_IMM(v[0] == pos[i][0] && v[1] == pos[i][1] && v[2] == (k ? -1 : 0) && v[3] == 1);
            CHECK_IMM(!memcmp(v + 4*dc.layout.slot_by_attr[8],uv[i],8));
            CHECK_IMM(v[4*dc.layout.slot_by_attr[3]+3] == 0);
        }
        fprintf(stderr,"method=%x bulk=%d snapshots=%u UV=(0,1),(2,1),(0,-1) %s\n",
                methods[k]+4*(k+1),bulk,dc.n_immediate,r1_outcome);
    }
    const u32 mixed[] = {0x1814,0x1824,0x1818};
    for (u32 j = 0; j < 3; ++j) {
        m(0x1808,6);
        for (u32 i = 0; i < 3; ++i) imm_run(0x1880,pos[i],2,1);
        m(mixed[j],0); m(0x1808,0);
        CHECK_IMM(!dc.fetch_ok && !dc.n_verts);
    }
    m(0x1808,6);
    for (u32 i = 0; i <= ENG_MAX_IMMEDIATE_VERTICES; ++i) m(0x1884,0);
    m(0x1808,0);
    CHECK_IMM(!dc.fetch_ok && !dc.n_verts);
    m(0x1740,0); m(0x1808,6); m(0x1814,2u<<24); m(0x1808,0);
    CHECK_IMM(!dc.n_immediate && dc.n_arr == 1 && dc.n_verts == 3 && !strncmp(r1_outcome,"OK",2));
    return 1;
}
