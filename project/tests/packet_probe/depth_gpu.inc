// Test the actual CE Vulkan resolve, not a CPU emulation of the HLSL.
static int cache_check(const char* shader, unsigned disk, unsigned compiled)
{
    u32* words = NULL;
    char log[1024] = {0};
    rsx_hlsl_to_spirv_cache_reset();
    const u32 count = rsx_hlsl_to_spirv(shader, RSX_SPV_STAGE_FRAGMENT, &words, log, sizeof log);
    free(words);
    RsxSpirvCacheStats stats;
    rsx_hlsl_to_spirv_cache_stats(&stats);
    printf("cache disk=%u translated=%u words=%u %s\n", stats.disk_hits, stats.translations, count, log);
    return count && stats.disk_hits == disk && stats.translations == compiled;
}

static int resolve_check(void)
{
    static const u32 codes[] = {0, 1, 2, 0x123456, 0x7ffffe, 0x7fffff, 0x800000,
                                0x800001, 0x800002, 0xfffffd, 0xfffffe, 0xffffff};
    enum { width = 16, height = 8 };
    const rsx_draw_backend* be = &s_engine_backend;
    const u32 depth = be->depth_target_create(NULL, width, height);
    const VkShaderModule old = eng_module(originalPackPS, RSX_SPV_STAGE_FRAGMENT, "original D24");
    const VkPipeline fixed = s_depth_pack_pso;
    if (!depth || !old || !fixed) return 0;
    const VkPipeline prior = eng_helper_pso(old, VK_FORMAT_R8G8B8A8_UNORM);
    if (!prior) return 0;
    int ok = 1;
    for (int pass = 0; pass < 2; ++pass) {
        s_depth_pack_pso = pass ? fixed : prior;
        be->clear_depth_stencil(NULL, depth, RSX_BE_CLEAR_DEPTH | RSX_BE_CLEAR_STENCIL, 0, 0);
        for (u32 x = 0; x < sizeof codes / sizeof *codes; ++x)
            be->clear_depth_stencil_rect(NULL, depth, RSX_BE_CLEAR_DEPTH,
                (float)codes[x] / 16777215.0f, 0, x, 0, 1, height);
        const u32 snapshot = be->depth_snapshot_rgba8(NULL, depth, width, height);
        be->submit_and_wait(NULL, RSX_BE_FLUSH_GUEST_REFERENCE);
        if (!snapshot) { ok = 0; break; }
        u8 pixels[height][width][4];
        memset(pixels, 0xcd, sizeof pixels);
        be->readback(NULL, snapshot, 0, 0, width, height, pixels, width * 4);
        for (u32 x = 0; x < sizeof codes / sizeof *codes; ++x) {
            for (u32 y = 0; y < height; ++y) {
                const u8* p = pixels[y][x];
                const u32 z = ((u32)p[3] << 16) | ((u32)p[0] << 8) | p[1];
                if (!y) printf("%s %06x -> %06x B=%u\n", pass ? "fixed" : "prior", codes[x], z, p[2]);
                if (p[2] || (pass && z != codes[x]) || (!pass && codes[x] == 0xffffff && z != 0))
                    ok = 0;
            }
        }
        be->texture_release(NULL, snapshot);
    }
    s_depth_pack_pso = fixed;
    vkDestroyPipeline(s_dev, prior, NULL);
    be->depth_target_release(NULL, depth);
    return ok;
}

#ifdef R1_TRACE_COMPILED
extern int fixture_memory(void);
extern void fixture_rejected_draw(void);
extern u32 fixture_rt(u32,u32);
extern int fixture_blit(u32,u32,u32,u32,u32,u32);

static int replay_nv(u32 id)
{
    const rsx_draw_backend* be = &s_engine_backend;
    const u32 dst = id == 2 ? 0x3a0000 : 0;
    rsx_draw_engine_set_display_buffer(1,0,0,5120,1280,720);
    rsx_draw_engine_set_display_buffer(2,0,0x3a0000,5120,1280,720);
    if (id == 3) rsx_draw_engine_set_display_buffer(3,0,0x1200000,5120,1280,720);
    const u32 src_rt = fixture_rt(0x740000,10240), dst_rt = fixture_rt(dst,5120);
    if (!src_rt || !dst_rt || src_rt == dst_rt) return 0;
    const float red[] = {1,0,0,1}, blue[] = {0,0,1,1};
    r1_arm();
    be->clear_color(NULL,src_rt,red);
    be->clear_color(NULL,dst_rt,blue);
    eng_submit(0,0);
    fixture_rejected_draw();
    if (!fixture_blit(0x740000,dst,1280,720,0,3) ||
        !fixture_blit(0x740000,dst,32,4,64,3) ||
        !fixture_blit(0xe80000,0xf00000,16,1,0,3) ||
        !fixture_blit(0x740000,dst,8,1,0,0xff)) return 0;
    rsx_draw_engine_fifo_flip(id);
    u8 pixel[4] = {0};
    be->readback(NULL,src_rt,640,360,1,1,pixel,4);
    return !r1_active && !r1_failed && r1_blits == 4 && r1_handle == dst_rt &&
           pixel[0] == 255 && !pixel[1] && !pixel[2] && pixel[3] == 255;
}

static int ordinary_trace(const char* mode)
{
    const rsx_draw_backend* be = &s_engine_backend;
    const int unsupported = !strcmp(mode,"unsupported");
    const int loss = !strcmp(mode,"loss");
    const int mismatch = !strcmp(mode,"mismatch");
    const float blue[4] = {0,0,1,1}, black[4] = {0,0,0,1};
    const u32 src = be->color_target_create(NULL,RSX_BE_FMT_R8G8B8A8,16,8,NULL,0);
    const u32 dst = be->color_target_create(NULL,unsupported ? RSX_BE_FMT_R32F : RSX_BE_FMT_R8G8B8A8,16,8,NULL,0);
    if (!src || !dst) return 0;
    FILE* req = fopen("logs\\fixture.req","wx");
    if (!req) return 0;
    fclose(req);
    be->clear_color(NULL,src,blue);
    r1_selected(41,1,0,0,0,src);
    be->present(NULL,src);
    if (!r1_active || _access("logs\\fixture.ppm",0)) return 0;
    be->clear_color(NULL,dst,black);
    if (!strcmp(mode,"draw")) {
        const char* shaders[] = {
            "float4 main():SV_Target {return float4(1,0,0,1);}",
            "Texture2D<float4> t:register(t0); float4 main(float4 p:SV_Position):SV_Target {"
            "return t.Load(int3(p.xy,0)).grba;}"
        };
        const u32 view = be->surface_view(NULL,src,0xaae4,0x85);
        if (!view || view == src || eng_owner(view) != eng_owner(src)) return 0;
        const u32 textures[16] = {view};
        const rsx_be_sampler_desc samplers[16] = {0};
        const rsx_vertex_layout_plan layout = {0};
        const float vertices[12] = {0};
        rsx_be_render_state rs = {0};
        rs.color_mask = 0x01010101;
        for (int i = 0; i < 2; ++i) {
            const u32 pipeline = be->pipeline_create(NULL,kHelperVS,shaders[i],&rs,&layout,16,RSX_BE_FMT_R8G8B8A8,1);
            if (!pipeline) return 0;
            be->bind_targets(NULL,i ? &dst : &src,1,0);
            be->bind_pipeline(NULL,pipeline);
            be->bind_textures(NULL,textures,samplers,i);
            be->bind_vertex_textures(NULL,NULL,NULL,0);
            be->set_viewport(NULL,0,0,16,8);
            be->set_scissor(NULL,0,0,16,8);
            be->draw(NULL,RSX_TOPOLOGY_TRIANGLES,vertices,3,16,NULL,0);
        }
    }
    if (loss) for (u32 i = 0; i < R1_EVENTS; ++i) r1_note("overflow",i,0,0);
    r1_selection(1,0,0x3a0000);
    r1_selected(42,2,3,0,0x3a0000,mismatch ? src : dst);
    be->present(NULL,dst);
    be->color_target_release(NULL,src);
    be->color_target_release(NULL,dst);
    return !r1_active && r1_failed == (loss || unsupported || mismatch) && (!loss || r1_lost);
}

static int trace_check(void)
{
    const rsx_draw_backend* be = &s_engine_backend;
    const u32 depth = be->depth_target_create(NULL, 16, 8);
    if (!depth) return 0;
    r1_arm();
    if (!r1_active) return 0;
    be->clear_depth_stencil(NULL, depth, RSX_BE_CLEAR_DEPTH | RSX_BE_CLEAR_STENCIL, 1, 0);
    be->clear_depth_stencil_rect(NULL, depth, RSX_BE_CLEAR_DEPTH, 0, 0, 0, 0, 6, 8);
    const u32 packed = be->depth_snapshot_rgba8(NULL, depth, 16, 8);
    if (!packed) return 0;
    r1_selection(1,0,0x3a0000);
    r1_selected(42, 2, 3, 0, 0x3a0000, packed);
    be->present(NULL, packed);
    r1_arm();
    be->texture_release(NULL, packed);
    be->depth_target_release(NULL, depth);
    if (r1_active || r1_failed || r1_used != 3 || r1_skipped || r1_lost ||
        _access("logs\\r1-pass.txt", 0)) return 0;
    const u8* data = mem_ptr(&r1_mem);
    for (u32 i = 0; i < 3 * R1_POINTS; ++i) {
        u32 pixel;
        memcpy(&pixel, data + i * R1_STRIDE, sizeof pixel);
        const u32 expected = i % 3 == 0 ? 0 : i < R1_POINTS ? 0x3f800000 : 0xff00ffff;
        if (pixel != expected) return 0;
    }
    return 1;
}
#endif

int main(int argc, char** argv)
{
    const char* headless = getenv("PS3RECOMP_VULKAN_HEADLESS");
    if (!headless || strcmp(headless, "1") || !getenv("PS3RECOMP_SPIRV_CACHE")) return 2;
    // Start with an empty private cache so both keys use the same translator build.
    const int warm = argc == 2 && !strcmp(argv[1], "--warm");
    if (!cache_check(originalPackPS, warm, !warm) || !cache_check(originalPackPS, 1, 0) ||
        !cache_check(kHelperPackPS, warm, !warm) || !cache_check(originalPackPS, 1, 0) ||
        !cache_check(kHelperPackPS, 1, 0)) return 3;
#ifdef R1_TRACE_COMPILED
    const int replay = argc == 3 && !strcmp(argv[1],"--trace") &&
                       (!strcmp(argv[2],"nv1") || !strcmp(argv[2],"nv2") || !strcmp(argv[2],"nv3"));
    if (replay && !fixture_memory()) return 4;
#endif
    if (rsx_vulkan_engine_init(1280, 720, "Offline D24") != 0) return 4;
    int ok = resolve_check();
#ifdef R1_TRACE_COMPILED
#ifdef R1_IMMEDIATE_FIXTURE
    extern int fixture_immediate(void);
    if (argc == 2 && !strcmp(argv[1],"--immediate")) {
        ok = ok && fixture_immediate();
        rsx_vulkan_engine_shutdown();
        return ok ? 0 : 6;
    }
#endif
    if (ok) ok = replay ? replay_nv(argv[2][2]-'0') :
        argc == 3 && !strcmp(argv[1],"--trace") ? ordinary_trace(argv[2]) : trace_check();
#endif
    rsx_vulkan_engine_shutdown();
    return ok ? 0 : 5;
}
