/* V1 phase 2: OLD's FSR 3.1 native AA (rsx_fsr.inc) on CE's Vulkan engine -- the GPU half. Appended to the generated
 * rsx_vulkan_encode.inc (one translation unit with rsx_vulkan_engine.c), so it uses the engine's objects, layouts and
 * barriers. What rsx_dlss_run does on D3D12, in the same order:
 *   1. the scene target copied into s_in (FSR reads it while writing the result)
 *   2. the vector pass (rsx_dlss.cpp kCS): camera vectors from depth, the objects' own where drawn (s_mvo), and a
 *      linear copy of depth (s_dz) that FSR reads and the next frame's pass compares with (s_pdz)
 *   3. FSR 3.1 (amd_fidelityfx_vk.dll) into s_out, then s_out copied back over the scene target.
 * The CPU half (sizes, jitter, camera, history) is rsx_dlss_vk_begin / _end (r1_fsr_vk.inc). */

static struct {
    int init;                                     /* 0 not tried, 1 ready, -1 failed */
    PFN_vkCmdDispatch dispatch;
    PFN_vkCreateComputePipelines create_cp;
    VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkDescriptorPool pool; VkDescriptorSet set[ENG_SLOTS_MAX];
    VkShaderModule mod; VkPipeline pso;
    VkBuffer ubo; MemAlloc ubo_mem;
    u32 in, out, mv, dz, pdz, mvo;                /* engine objects (no guest size: eng_rescale leaves them) */
    u32 w, h, rw, rh; VkFormat fmt;
    u32 cw, ch, crw, crh; int cmode;              /* the sizes FSR's context was made for */
    u32 seq; int seq_valid;                       /* the list the vector pass's set was last written for */
    /* phase 4: the objects' motion draws (rsx_d3d12_engine.c eng_encode_mv_draw) into mvo */
    int mv_live;                                  /* drawn into since the last run (D3D12: s_mvo_frame == s_jidx) */
    int mv_init;                                  /* 0 not tried, 1 ready, -1 failed */
    VkShaderModule mv_fs;
    VkPipeline mv_pso[ENG_MAX_PIPES][3]; unsigned char mv_failed[ENG_MAX_PIPES][3];
} s_r1f;

#define R1F_IN_USE  (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)
#define R1F_OUT_USE (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
#define R1F_MV_USE  (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT)
#define R1F_DZ_USE  (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
#define R1F_PDZ_USE (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT)
#define R1F_MVO_USE (VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)
#define R1F_K_BYTES 176u                          /* kCS's cbuffer K: 11 float4 = the plan's k[44] */

static int r1_fsr_vk_storage_ok(VkFormat f)
{
    VkFormatProperties fp; vkGetPhysicalDeviceFormatProperties(s_phys, f, &fp);
    return (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) != 0;
}

/* The vector pass's pipeline, set layout, sets (one per command slot) and constants. Once per device. */
static int r1_fsr_vk_init(void)
{
    if (s_r1f.init) return s_r1f.init > 0;
    s_r1f.init = -1;
    if (!s_r1_fsr_dev) { rsx_dlss_vk_fail("FSR (the Vulkan device lacks FSR 3.1's features)", 0); return 0; }
    s_r1f.dispatch = (PFN_vkCmdDispatch)vkGetDeviceProcAddr(s_dev, "vkCmdDispatch");
    s_r1f.create_cp = (PFN_vkCreateComputePipelines)vkGetDeviceProcAddr(s_dev, "vkCreateComputePipelines");
    if (!s_r1f.dispatch || !s_r1f.create_cp) { rsx_dlss_vk_fail("FSR (vkCmdDispatch)", 0); return 0; }
    if (!r1_fsr_vk_storage_ok(VK_FORMAT_R16G16_SFLOAT) || !r1_fsr_vk_storage_ok(VK_FORMAT_R32_SFLOAT)) {
        rsx_dlss_vk_fail("FSR (RG16F / R32F storage images)", 0); return 0;
    }
    char log[1024];
    uint32_t* words = NULL;
    const uint32_t nw = rsx_dlss_vk_cs_spirv(rsx_dlss_vk_mv_hlsl(), &words, log, sizeof log);
    if (!nw) { fprintf(stderr, "[FSR] vector pass: %s\n", log); rsx_dlss_vk_fail("FSR vector pass compile", 0); return 0; }
    VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    mi.codeSize = (size_t)nw * 4u; mi.pCode = words;
    const VkResult mr = vkCreateShaderModule(s_dev, &mi, NULL, &s_r1f.mod);
    free(words);
    if (mr != VK_SUCCESS) { rsx_dlss_vk_fail("FSR vector pass module", mr); return 0; }

    VkDescriptorSetLayoutBinding b[6];
    const u32 bind[6] = { R1_FSR_VK_BIND_T + 0, R1_FSR_VK_BIND_T + 4, R1_FSR_VK_BIND_T + 5,
                          R1_FSR_VK_BIND_U + 0, R1_FSR_VK_BIND_U + 1, R1_FSR_VK_BIND_B };
    const VkDescriptorType type[6] = { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                       VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
                                       VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER };
    memset(b, 0, sizeof b);
    for (u32 i = 0; i < 6; i++) {
        b[i].binding = bind[i]; b[i].descriptorType = type[i]; b[i].descriptorCount = 1;
        b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    li.bindingCount = 6; li.pBindings = b;
    if (vkCreateDescriptorSetLayout(s_dev, &li, NULL, &s_r1f.dsl) != VK_SUCCESS) { rsx_dlss_vk_fail("FSR vector pass set layout", 0); return 0; }
    VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pli.setLayoutCount = 1; pli.pSetLayouts = &s_r1f.dsl;
    if (vkCreatePipelineLayout(s_dev, &pli, NULL, &s_r1f.pl) != VK_SUCCESS) { rsx_dlss_vk_fail("FSR vector pass layout", 0); return 0; }
    VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
    ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = s_r1f.mod; ci.stage.pName = "main";
    ci.layout = s_r1f.pl;
    const VkResult pr = s_r1f.create_cp(s_dev, VK_NULL_HANDLE, 1, &ci, NULL, &s_r1f.pso);
    if (pr != VK_SUCCESS) { rsx_dlss_vk_fail("FSR vector pass pipeline", pr); return 0; }

    VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3u * ENG_SLOTS_MAX },
                                   { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2u * ENG_SLOTS_MAX },
                                   { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, ENG_SLOTS_MAX } };
    VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    pi.maxSets = ENG_SLOTS_MAX; pi.poolSizeCount = 3; pi.pPoolSizes = ps;
    if (vkCreateDescriptorPool(s_dev, &pi, NULL, &s_r1f.pool) != VK_SUCCESS) { rsx_dlss_vk_fail("FSR vector pass pool", 0); return 0; }
    VkDescriptorSetLayout ls[ENG_SLOTS_MAX];
    for (u32 i = 0; i < ENG_SLOTS_MAX; i++) ls[i] = s_r1f.dsl;
    VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
    ai.descriptorPool = s_r1f.pool; ai.descriptorSetCount = ENG_SLOTS_MAX; ai.pSetLayouts = ls;
    if (vkAllocateDescriptorSets(s_dev, &ai, s_r1f.set) != VK_SUCCESS) { rsx_dlss_vk_fail("FSR vector pass sets", 0); return 0; }
    s_r1f.ubo = make_buffer((VkDeviceSize)ENG_SLOTS_MAX * 256u, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, HOST_MEM, &s_r1f.ubo_mem);
    if (!s_r1f.ubo || !mem_ptr(&s_r1f.ubo_mem)) { rsx_dlss_vk_fail("FSR vector pass constants", 0); return 0; }
    s_r1f.init = 1;
    fprintf(stderr, "[FSR] Vulkan vector pass ready (%u SPIR-V words)\n", nw);
    return 1;
}

static u32 r1_fsr_vk_image(u32* slot, VkFormat fmt, u32 w, u32 h, VkImageUsageFlags usage)
{
    if (*slot) eng_obj_release(NULL, *slot);
    *slot = eng_image(OBJ_COLOR, fmt, w, h, 1, 1, usage);
    EngObj* o = eng_obj(*slot);
    if (!o) { *slot = 0; return 0; }
    o->gw = o->gh = 0;
    o->view = make_view(o->img, fmt, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, k_identity);
    return o->view ? *slot : 0;
}

/* s_in / s_out at the scene target's size and format, the vectors and depth at the render size, the objects'
 * vectors at the target's (as rsx_dlss.cpp). Remade when those change: 1 = remade (history starts over),
 * 0 = as they were, -1 = failed. */
static int r1_fsr_vk_resources(VkFormat fmt, u32 w, u32 h, u32 rw, u32 rh)
{
    if (s_r1f.in && s_r1f.fmt == fmt && s_r1f.w == w && s_r1f.h == h && s_r1f.rw == rw && s_r1f.rh == rh) return 0;
    if (!r1_fsr_vk_storage_ok(fmt)) { rsx_dlss_vk_fail("FSR (the scene format as a storage image)", (long long)fmt); return -1; }
    s_r1f.w = s_r1f.h = 0;
    if (!r1_fsr_vk_image(&s_r1f.in, fmt, w, h, R1F_IN_USE) || !r1_fsr_vk_image(&s_r1f.out, fmt, w, h, R1F_OUT_USE) ||
        !r1_fsr_vk_image(&s_r1f.mv, VK_FORMAT_R16G16_SFLOAT, rw, rh, R1F_MV_USE) ||
        !r1_fsr_vk_image(&s_r1f.dz, VK_FORMAT_R32_SFLOAT, rw, rh, R1F_DZ_USE) ||
        !r1_fsr_vk_image(&s_r1f.pdz, VK_FORMAT_R32_SFLOAT, rw, rh, R1F_PDZ_USE)) {
        rsx_dlss_vk_fail("FSR images", 0); return -1;
    }
    s_r1f.fmt = fmt; s_r1f.w = w; s_r1f.h = h; s_r1f.rw = rw; s_r1f.rh = rh;
    /* last frame's depth: none yet */
    EngObj* pdz = eng_obj(s_r1f.pdz);
    obj_layout(pdz, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    s_bar_global = 1; bar_flush();
    const VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    const VkClearColorValue zero = { { 0.0f, 0.0f, 0.0f, 0.0f } };
    vkCmdClearColorImage(s_cmd, pdz->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &rg);
    s_bar_global = 1;
    return 1;
}

/* The objects' motion target at the scene target's size w x h (rsx_dlss_mv_target): made or remade when that
 * changes; cleared to 'none drawn' (kMvPS / kCS: x >= 20000) when made and when fresh (the first motion draw since
 * the last run). NULL = failed. Outside a rendering instance. */
static EngObj* r1_fsr_vk_mvo(u32 w, u32 h, int fresh)
{
    EngObj* mvo = s_r1f.mvo ? eng_obj(s_r1f.mvo) : NULL;
    if (!mvo || mvo->w != w || mvo->h != h) {
        if (!r1_fsr_vk_image(&s_r1f.mvo, VK_FORMAT_R16G16_SFLOAT, w, h, R1F_MVO_USE)) { rsx_dlss_vk_fail("FSR images", 0); return NULL; }
        mvo = eng_obj(s_r1f.mvo);
        s_r1f.mv_live = 0;
        fresh = 1;
    }
    if (fresh) {
        obj_layout(mvo, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        s_bar_global = 1; bar_flush();
        const VkImageSubresourceRange rg = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        const VkClearColorValue none = { { 30000.0f, 0.0f, 0.0f, 0.0f } };
        vkCmdClearColorImage(s_cmd, mvo->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &none, 1, &rg);
        s_bar_global = 1;
    }
    return mvo;
}

/* The draw's pipeline again for its motion draw (eng_mv_pso): its vertex program, kMvPS, one RG16F target (R and G
 * written, no blend), depth EQUAL without writes, no stencil, one sample. Once per pipeline and primitive class. */
static VkPipeline r1_fsr_vk_mv_pso(u32 pipeline, int cls)
{
    if (!pipeline || pipeline > s_pipe_count || cls < 0 || cls > 2) return VK_NULL_HANDLE;
    const EngPipeline* p = &s_pipe[pipeline - 1];
    if (!p->vs || s_r1f.mv_failed[pipeline - 1][cls]) return VK_NULL_HANDLE;
    if (s_r1f.mv_pso[pipeline - 1][cls]) return s_r1f.mv_pso[pipeline - 1][cls];
    if (!s_r1f.mv_init) {
        s_r1f.mv_init = -1;
        char log[1024];
        uint32_t* words = NULL;
        const uint32_t nw = rsx_dlss_vk_ps_spirv(rsx_dlss_vk_objmv_hlsl(), &words, log, sizeof log);
        if (!nw) fprintf(stderr, "[FSR] object motion: %s\n", log);
        else {
            VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
            mi.codeSize = (size_t)nw * 4u; mi.pCode = words;
            if (vkCreateShaderModule(s_dev, &mi, NULL, &s_r1f.mv_fs) == VK_SUCCESS) s_r1f.mv_init = 1;
            free(words);
        }
        if (s_r1f.mv_init < 0) fprintf(stderr, "[FSR] object motion off: the camera's vectors only\n");
    }
    if (s_r1f.mv_init < 0) return VK_NULL_HANDLE;
    EngPipeline t = *p;
    t.rs.depth_test = 1; t.rs.depth_write = 0; t.rs.depth_func = 0x0202u;   /* EQUAL */
    t.rs.stencil_enable = 0; t.rs.blend_enable = 0;
    t.rs.color_mask = 0x00FFFF00u;                                         /* R (>> 16), G (>> 8) */
    t.rt_count = 1; t.rt_fmt = VK_FORMAT_R16G16_SFLOAT; t.no_depth = 0;
    const VkPipeline pso = eng_build_pso_ex(&t, cls, s_r1f.mv_fs, VK_SAMPLE_COUNT_1_BIT, 0);
    if (!pso) { s_r1f.mv_failed[pipeline - 1][cls] = 1; return VK_NULL_HANDLE; }
    s_r1f.mv_pso[pipeline - 1][cls] = pso;
    return pso;
}

/* After a scene draw with the object's matrices (r1_mv: rsx_dlss_take_mv's 160 bytes staged at r1_mv_off), the same
 * draw again into mvo (eng_encode_mv_draw): its own depth, tested EQUAL. Skipped as there: no colour or depth target,
 * MSAA, depth bias, or a target other than the scene's. */
static void r1_fsr_vk_mv_draw(const EngRecord* r)
{
    if (!r->r1_mv || !r->nrt || s_r1f.init < 0) return;
    EngObj* c0 = eng_owner(r->rt[0]);
    EngObj* z = eng_owner(r->depth);
    if (!c0 || !z || c0->kind == OBJ_DEPTH || z->kind != OBJ_DEPTH || !z->att) return;
    if (c0->ms_img || z->ms_img || r->depth_bias != 0.0f || r->depth_slope != 0.0f) return;
    if (c0 != eng_owner(rsx_dlss_scene_color())) return;
    const EngStage* mst = eng_stage_at(r->r1_mv_off);
    const EngStage* vs_st = r->vs_cb_bytes ? eng_stage_at(r->vs_cb_off) : NULL;
    if (!mst || !mst->buf || (r->vs_cb_bytes && !vs_st)) return;
    const VkPipeline pso = r1_fsr_vk_mv_pso(r->pipeline, topo_class(r->topology));
    if (!pso) return;
    VkBuffer vbuf, ibuf; VkDeviceSize voff, ioff;
    if (r->vbuf) { vbuf = ibuf = s_buf[r->vbuf - 1]; voff = r->vb_off; ioff = r->ib_off; }
    else {
        const EngStage* vst = eng_stage_at(r->vb_off);
        const EngStage* ist = r->index_count ? eng_stage_at(r->ib_off) : vst;
        if (!vst || !ist) return;
        vbuf = vst->buf; voff = r->vb_off - vst->base;
        ibuf = ist->buf; ioff = r->ib_off - ist->base;
    }
    if (!vbuf) return;
    u32 tw = c0->w, th = c0->h;
    if (z->w < tw) tw = z->w;
    if (z->h < th) th = z->h;

    /* the vertex program's textures as the draw had them (a unit naming its targets reads the null) */
    EngSetDesc d; memset(&d, 0, sizeof d);
    EngObj* vt[RSX_BE_MAX_VERTEX_TEXTURES] = {0};
    for (u32 u = 0; u < 16; u++) { d.fs_view[u] = null_view(0); d.fs_smp[u] = s_point_sampler; }
    for (u32 u = 0; u < RSX_BE_MAX_VERTEX_TEXTURES; u++) {
        EngObj* v = eng_obj(r->vtex[u]); EngObj* o = eng_owner(r->vtex[u]);
        const int ok = o && v && v->view && o != c0 && o != z;
        d.vs_view[u] = ok ? v->view : null_view(0);
        d.vs_smp[u] = r->vsamp[u] >= 0 ? s_samp[r->vsamp[u]].smp : s_point_sampler;
        if (ok) vt[u] = o;
    }
    d.vs_buf = vs_st ? vs_st->buf : s_zero_buf;
    d.fs_buf = mst->buf;

    render_end();
    EngObj* mvo = r1_fsr_vk_mvo(c0->w, c0->h, !s_r1f.mv_live);
    if (!mvo) return;
    s_r1f.mv_live = 1;
    obj_layout(mvo, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    obj_layout(z, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    for (u32 u = 0; u < RSX_BE_MAX_VERTEX_TEXTURES; u++) obj_layout(vt[u], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    const u32 rt = s_r1f.mvo;
    render_begin(&rt, 1, r->depth, tw, th, 0);
    vkCmdBindPipeline(s_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pso);
    vkCmdSetPrimitiveTopology(s_cmd, topo_vk(r->topology));
    VkViewport vp; VkRect2D sc;
    eng_vp_sc(r, eng_obj_scaled(r->rt[0]), tw, th, &vp, &sc);
    vkCmdSetViewport(s_cmd, 0, 1, &vp);
    vkCmdSetScissor(s_cmd, 0, 1, &sc);
    vkCmdSetStencilReference(s_cmd, VK_STENCIL_FACE_FRONT_AND_BACK, r->stencil_ref);
    vkCmdSetDepthBias(s_cmd, 0.0f, 0.0f, 0.0f);
    const VkDescriptorSet set = eng_set(&d);
    if (set) {
        const u32 dyn[2] = { vs_st ? r->vs_cb_off - vs_st->base : 0u, r->r1_mv_off - mst->base };
        vkCmdBindDescriptorSets(s_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, s_pl, 0, 1, &set, 2, dyn);
        vkCmdBindVertexBuffers(s_cmd, 0, 1, &vbuf, &voff);
        if (r->index_count) {
            vkCmdBindIndexBuffer(s_cmd, ibuf, ioff, VK_INDEX_TYPE_UINT32);
            vkCmdDrawIndexed(s_cmd, r->index_count, 1, 0, 0, 0);
        } else {
            vkCmdDraw(s_cmd, r->vertex_count, 1, 0, 0);
        }
    }
    /* the next draw begins its own pass and binds its own pipeline */
    s_cur_pso = VK_NULL_HANDLE; s_cur_topo = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
}

/* The run's question: were the objects' vectors drawn since the last run? Asked once per run (the frame). */
static int r1_fsr_vk_mv_take(void)
{
    const int d = s_r1f.mv_live;
    s_r1f.mv_live = 0;
    return d;
}

static void r1_fsr_vk_copy(EngObj* src, EngObj* dst, u32 w, u32 h)
{
    VkImageCopy c; memset(&c, 0, sizeof c);
    c.srcSubresource.aspectMask = c.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    c.srcSubresource.layerCount = c.dstSubresource.layerCount = 1;
    c.extent.width = w; c.extent.height = h; c.extent.depth = 1;
    vkCmdCopyImage(s_cmd, src->img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst->img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

static rsx_dlss_vk_image r1_fsr_vk_desc(const EngObj* o, VkImageUsageFlags usage)
{
    rsx_dlss_vk_image d; d.img = o->img; d.fmt = o->fmt; d.w = o->w; d.h = o->h; d.usage = usage;
    return d;
}

/* The merge (OLD rsx_fsr.inc fsr_merge, rsx_dlss_vk_merge_hlsl): FSR's colour with the scene's own alpha, and
 * PORT_MBLUR's blur, into mg (the scene's format and size), which step 4 copies over the scene. One pipeline per
 * scene format; a failure leaves step 4 copying FSR's output as it is (the V1 build). */
static struct {
    int init;                                     /* 0 not tried, 1 ready, -1 failed */
    VkDescriptorSetLayout dsl; VkPipelineLayout pl; VkDescriptorPool pool; VkDescriptorSet set[ENG_SLOTS_MAX];
    VkShaderModule mod[3]; VkPipeline pso[3]; unsigned char failed[3];
    VkBuffer ubo; MemAlloc ubo_mem;
    u32 mg;
} s_r1m;
#define R1M_MG_USE (VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)

static int r1_fsr_vk_merge_fi(VkFormat f)
{
    return f == VK_FORMAT_R8G8B8A8_UNORM ? 0 : f == VK_FORMAT_R16G16B16A16_SFLOAT ? 1 : f == VK_FORMAT_R32G32B32A32_SFLOAT ? 2 : -1;
}

static VkPipeline r1_fsr_vk_merge_pso(VkFormat fmt)
{
    const int fi = r1_fsr_vk_merge_fi(fmt);
    if (fi < 0) {
        static int said = 0;
        if (!said++) fprintf(stderr, "[FSR] merge pass: scene format %d has no storage spelling, FSR's RGBA copied back\n", (int)fmt);
        return VK_NULL_HANDLE;
    }
    if (s_r1m.init < 0 || s_r1m.failed[fi]) return VK_NULL_HANDLE;
    if (s_r1m.pso[fi]) return s_r1m.pso[fi];
    if (!s_r1m.init) {
        s_r1m.init = -1;
        VkDescriptorSetLayoutBinding b[5];
        const u32 bind[5] = { R1_FSR_VK_BIND_T + 0, R1_FSR_VK_BIND_T + 1, R1_FSR_VK_BIND_T + 2, R1_FSR_VK_BIND_U + 0, R1_FSR_VK_BIND_B };
        memset(b, 0, sizeof b);
        for (u32 i = 0; i < 5; i++) {
            b[i].binding = bind[i]; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
            b[i].descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : i < 4 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                                    : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        }
        VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        li.bindingCount = 5; li.pBindings = b;
        VkPipelineLayoutCreateInfo pli = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        VkDescriptorPoolSize ps[3] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3u * ENG_SLOTS_MAX },
                                       { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, ENG_SLOTS_MAX },
                                       { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, ENG_SLOTS_MAX } };
        VkDescriptorPoolCreateInfo pi = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        pi.maxSets = ENG_SLOTS_MAX; pi.poolSizeCount = 3; pi.pPoolSizes = ps;
        if (vkCreateDescriptorSetLayout(s_dev, &li, NULL, &s_r1m.dsl) != VK_SUCCESS) goto fail;
        pli.setLayoutCount = 1; pli.pSetLayouts = &s_r1m.dsl;
        if (vkCreatePipelineLayout(s_dev, &pli, NULL, &s_r1m.pl) != VK_SUCCESS) goto fail;
        if (vkCreateDescriptorPool(s_dev, &pi, NULL, &s_r1m.pool) != VK_SUCCESS) goto fail;
        {
            VkDescriptorSetLayout ls[ENG_SLOTS_MAX];
            for (u32 i = 0; i < ENG_SLOTS_MAX; i++) ls[i] = s_r1m.dsl;
            VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            ai.descriptorPool = s_r1m.pool; ai.descriptorSetCount = ENG_SLOTS_MAX; ai.pSetLayouts = ls;
            if (vkAllocateDescriptorSets(s_dev, &ai, s_r1m.set) != VK_SUCCESS) goto fail;
        }
        s_r1m.ubo = make_buffer((VkDeviceSize)ENG_SLOTS_MAX * 256u, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, HOST_MEM, &s_r1m.ubo_mem);
        if (!s_r1m.ubo || !mem_ptr(&s_r1m.ubo_mem)) goto fail;
        s_r1m.init = 1;
    }
    s_r1m.failed[fi] = 1;
    {
        char log[1024];
        uint32_t* words = NULL;
        const uint32_t nw = rsx_dlss_vk_cs_spirv(rsx_dlss_vk_merge_hlsl(fmt), &words, log, sizeof log);
        if (!nw) { fprintf(stderr, "[FSR] merge pass: %s; FSR's RGBA copied back\n", log); return VK_NULL_HANDLE; }
        VkShaderModuleCreateInfo mi = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
        mi.codeSize = (size_t)nw * 4u; mi.pCode = words;
        const VkResult mr = vkCreateShaderModule(s_dev, &mi, NULL, &s_r1m.mod[fi]);
        free(words);
        if (mr != VK_SUCCESS) { fprintf(stderr, "[FSR] merge pass module failed (%d); FSR's RGBA copied back\n", (int)mr); return VK_NULL_HANDLE; }
        VkComputePipelineCreateInfo ci = { VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO };
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT; ci.stage.module = s_r1m.mod[fi]; ci.stage.pName = "main";
        ci.layout = s_r1m.pl;
        const VkResult pr = s_r1f.create_cp(s_dev, VK_NULL_HANDLE, 1, &ci, NULL, &s_r1m.pso[fi]);
        if (pr != VK_SUCCESS) { s_r1m.pso[fi] = VK_NULL_HANDLE; fprintf(stderr, "[FSR] merge pipeline failed (%d); FSR's RGBA copied back\n", (int)pr); return VK_NULL_HANDLE; }
        fprintf(stderr, "[FSR] Vulkan merge pass ready (scene alpha kept%s)\n", rsx_dlss_vk_mblur() ? ", motion blur" : "");
    }
    s_r1m.failed[fi] = 0;
    return s_r1m.pso[fi];
fail:
    fprintf(stderr, "[FSR] merge pass setup failed; FSR's RGBA copied back\n");
    return VK_NULL_HANDLE;
}

/* After FSR (out GENERAL, in / mv shader-readable): the merge into mg. NULL = not run (step 4 copies out as it is). */
static EngObj* r1_fsr_vk_merge(EngObj* out, EngObj* in, EngObj* mv, const rsx_dlss_vk_plan* p)
{
    const int keep = rsx_dlss_vk_keep_alpha();
    const int mbl = p->reset ? 0 : rsx_dlss_vk_mblur();   /* cuts / no history: last frame's motion is not valid */
    if (!keep && !mbl) return NULL;
    const VkPipeline pso = r1_fsr_vk_merge_pso(out->fmt);
    if (!pso) return NULL;
    EngObj* mg = s_r1m.mg ? eng_obj(s_r1m.mg) : NULL;
    if (!mg || mg->fmt != out->fmt || mg->w != p->w || mg->h != p->h) {
        if (!r1_fsr_vk_image(&s_r1m.mg, out->fmt, p->w, p->h, R1M_MG_USE)) { s_r1m.failed[r1_fsr_vk_merge_fi(out->fmt)] = 1; return NULL; }
        mg = eng_obj(s_r1m.mg);
    }
    obj_layout(out, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); obj_layout(in, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    obj_layout(mv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); obj_layout(mg, VK_IMAGE_LAYOUT_GENERAL);
    s_bar_global = 1; bar_flush();
    const float k[8] = { (float)p->w, (float)p->h, p->w ? (float)p->rw / (float)p->w : 1.0f, (float)mbl * 0.01f,
                         (float)p->rw, (float)p->rh, 0.0f, 0.0f };
    memcpy(mem_ptr(&s_r1m.ubo_mem) + (size_t)s_slot * 256u, k, R1_FSR_VK_MERGE_K);
    const VkDescriptorSet set = s_r1m.set[s_slot];
    VkDescriptorImageInfo ii[4] = {
        { VK_NULL_HANDLE, out->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { VK_NULL_HANDLE, in->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { VK_NULL_HANDLE, mv->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { VK_NULL_HANDLE, mg->view, VK_IMAGE_LAYOUT_GENERAL } };
    const VkDescriptorBufferInfo bi = { s_r1m.ubo, (VkDeviceSize)s_slot * 256u, R1_FSR_VK_MERGE_K };
    const u32 bind[5] = { R1_FSR_VK_BIND_T + 0, R1_FSR_VK_BIND_T + 1, R1_FSR_VK_BIND_T + 2, R1_FSR_VK_BIND_U + 0, R1_FSR_VK_BIND_B };
    VkWriteDescriptorSet wr[5];
    memset(wr, 0, sizeof wr);
    for (u32 i = 0; i < 5; i++) {
        wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr[i].dstSet = set; wr[i].dstBinding = bind[i];
        wr[i].descriptorCount = 1;
        wr[i].descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : i < 4 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                                : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        if (i < 4) wr[i].pImageInfo = &ii[i]; else wr[i].pBufferInfo = &bi;
    }
    vkUpdateDescriptorSets(s_dev, 5, wr, 0, NULL);
    vkCmdBindPipeline(s_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pso);
    vkCmdBindDescriptorSets(s_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s_r1m.pl, 0, 1, &set, 0, NULL);
    s_r1f.dispatch(s_cmd, (p->w + 7u) / 8u, (p->h + 7u) / 8u, 1u);
    return mg;
}

/* FSR over the scene target `color` (depth `depth`), recorded into the list being encoded. 1 = the target now holds
 * FSR's frame; 0 = left as drawn (nothing to do, or a failure: the next run starts a new history). */
int r1_fsr_vk_run(u32 color, u32 depth, int objmv_drawn)
{
    EngObj* c = eng_owner(color); EngObj* z = eng_owner(depth);
    if (!c || !z || !s_cmd || c->kind == OBJ_DEPTH || z->kind != OBJ_DEPTH) return 0;
    if (s_r1f.seq_valid && s_r1f.seq == s_submit_seq) return 0;   /* once per list: the slot's set is in use */
    {   /* the objects' vectors count only at this target's size (D3D12: s_mvo_w == w && s_mvo_h == h) */
        EngObj* m = s_r1f.mvo ? eng_obj(s_r1f.mvo) : NULL;
        if (!m || m->w != c->w || m->h != c->h) objmv_drawn = 0;
    }
    rsx_dlss_vk_plan p;
    if (!rsx_dlss_vk_begin(c->w, c->h, objmv_drawn, &p)) return 0;
    if (z->w < p.rw || z->h < p.rh) {
        static int n = 0;
        if (n++ < 4) fprintf(stderr, "[FSR] depth %ux%u smaller than the render size %ux%u: frame left as drawn\n", z->w, z->h, p.rw, p.rh);
        rsx_dlss_vk_end(&p, 0); return 0;
    }
    render_end();
    if (!r1_fsr_vk_init()) { rsx_dlss_vk_end(&p, 0); return 0; }
    const int made = r1_fsr_vk_resources(c->fmt, p.w, p.h, p.rw, p.rh);
    if (made < 0) { rsx_dlss_vk_end(&p, 0); return 0; }
    if (made) { p.reset = 1; p.k[36] = 0.0f; }   /* new images: no history, no last-frame depth */
    if (!r1_fsr_vk_mvo(p.w, p.h, 0)) { rsx_dlss_vk_end(&p, 0); return 0; }
    /* FSR's context for these sizes; one made for others may still be in flight */
    if (s_r1f.cmode >= 0 && s_r1f.cw && (s_r1f.cw != p.w || s_r1f.ch != p.h || s_r1f.crw != p.rw || s_r1f.crh != p.rh || s_r1f.cmode != p.mode))
        fence_wait(s_fence_value);
    if (!rsx_dlss_vk_ffx_create(s_dev, s_phys, vkGetDeviceProcAddr, &p)) { rsx_dlss_vk_end(&p, 0); return 0; }
    s_r1f.cw = p.w; s_r1f.ch = p.h; s_r1f.crw = p.rw; s_r1f.crh = p.rh; s_r1f.cmode = p.mode;
    s_r1f.seq = s_submit_seq; s_r1f.seq_valid = 1;

    EngObj* in = eng_obj(s_r1f.in); EngObj* out = eng_obj(s_r1f.out); EngObj* mv = eng_obj(s_r1f.mv);
    EngObj* dz = eng_obj(s_r1f.dz); EngObj* pdz = eng_obj(s_r1f.pdz); EngObj* mvo = eng_obj(s_r1f.mvo);
    /* 1. the scene as drawn */
    obj_layout(c, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); obj_layout(in, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    s_bar_global = 1; bar_flush();
    r1_fsr_vk_copy(c, in, p.w, p.h);
    /* 2. the vector pass (compute: the broad barrier, bar_flush's per-layout scopes are the graphics stages') */
    obj_layout(z, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); obj_layout(pdz, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    obj_layout(mvo, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    obj_layout(mv, VK_IMAGE_LAYOUT_GENERAL); obj_layout(dz, VK_IMAGE_LAYOUT_GENERAL);
    s_bar_global = 1; bar_flush();
    memcpy(mem_ptr(&s_r1f.ubo_mem) + (size_t)s_slot * 256u, p.k, R1F_K_BYTES);
    const VkDescriptorSet set = s_r1f.set[s_slot];
    VkDescriptorImageInfo ii[5] = {
        { VK_NULL_HANDLE, z->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { VK_NULL_HANDLE, pdz->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { VK_NULL_HANDLE, mvo->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL },
        { VK_NULL_HANDLE, mv->view, VK_IMAGE_LAYOUT_GENERAL },
        { VK_NULL_HANDLE, dz->view, VK_IMAGE_LAYOUT_GENERAL } };
    const VkDescriptorBufferInfo bi = { s_r1f.ubo, (VkDeviceSize)s_slot * 256u, R1F_K_BYTES };
    const u32 bind[6] = { R1_FSR_VK_BIND_T + 0, R1_FSR_VK_BIND_T + 4, R1_FSR_VK_BIND_T + 5,
                          R1_FSR_VK_BIND_U + 0, R1_FSR_VK_BIND_U + 1, R1_FSR_VK_BIND_B };
    VkWriteDescriptorSet wr[6];
    memset(wr, 0, sizeof wr);
    for (u32 i = 0; i < 6; i++) {
        wr[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; wr[i].dstSet = set; wr[i].dstBinding = bind[i];
        wr[i].descriptorCount = 1;
        wr[i].descriptorType = i < 3 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE : i < 5 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                                                                : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        if (i < 5) wr[i].pImageInfo = &ii[i]; else wr[i].pBufferInfo = &bi;
    }
    vkUpdateDescriptorSets(s_dev, 6, wr, 0, NULL);
    vkCmdBindPipeline(s_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s_r1f.pso);
    vkCmdBindDescriptorSets(s_cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s_r1f.pl, 0, 1, &set, 0, NULL);
    s_r1f.dispatch(s_cmd, (p.rw + 7u) / 8u, (p.rh + 7u) / 8u, 1u);
    /* 3. FSR: inputs readable by compute, the output writable (its backend puts them back as it found them) */
    obj_layout(mv, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); obj_layout(dz, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    obj_layout(in, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL); obj_layout(out, VK_IMAGE_LAYOUT_GENERAL);
    s_bar_global = 1; bar_flush();
    const rsx_dlss_vk_image di_in = r1_fsr_vk_desc(in, R1F_IN_USE), di_z = r1_fsr_vk_desc(dz, R1F_DZ_USE),
                            di_mv = r1_fsr_vk_desc(mv, R1F_MV_USE), di_out = r1_fsr_vk_desc(out, R1F_OUT_USE);
    const int ok = rsx_dlss_vk_ffx_dispatch(s_cmd, &di_in, &di_z, &di_mv, &di_out, &p);
    /* 4. the result over the scene target (through the merge: the scene's alpha, PORT_MBLUR); this frame's depth
     *    for the next frame's pass */
    EngObj* back = ok ? r1_fsr_vk_merge(out, in, mv, &p) : NULL;
    if (!back) back = out;
    obj_layout(dz, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); obj_layout(pdz, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    if (ok) { obj_layout(back, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL); obj_layout(c, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL); }
    s_bar_global = 1; bar_flush();
    if (ok) {
        r1_fsr_vk_copy(back, c, p.w, p.h);
        if (c->ms_img) c->ms_stale = 1;
    }
    r1_fsr_vk_copy(dz, pdz, p.rw, p.rh);
    s_bar_global = 1;
    s_cur_pso = VK_NULL_HANDLE; s_cur_set = VK_NULL_HANDLE; s_cur_set_key = 0;
    s_cur_topo = VK_PRIMITIVE_TOPOLOGY_MAX_ENUM;
    rsx_dlss_vk_end(&p, ok);
    return ok;
}

/* eng_shutdown, the GPU idle: what the engine does not own. Its objects (s_in ... s_mvo) go with the engine's. */
static void r1_fsr_vk_shutdown(void)
{
    rsx_dlss_vk_ffx_destroy();
    if (s_dev) {
        if (s_r1f.pso) vkDestroyPipeline(s_dev, s_r1f.pso, NULL);
        for (u32 i = 0; i < ENG_MAX_PIPES; i++)
            for (u32 k = 0; k < 3; k++) if (s_r1f.mv_pso[i][k]) vkDestroyPipeline(s_dev, s_r1f.mv_pso[i][k], NULL);
        if (s_r1f.mv_fs) vkDestroyShaderModule(s_dev, s_r1f.mv_fs, NULL);
        if (s_r1f.mod) vkDestroyShaderModule(s_dev, s_r1f.mod, NULL);
        if (s_r1f.pl) vkDestroyPipelineLayout(s_dev, s_r1f.pl, NULL);
        if (s_r1f.pool) vkDestroyDescriptorPool(s_dev, s_r1f.pool, NULL);
        if (s_r1f.dsl) vkDestroyDescriptorSetLayout(s_dev, s_r1f.dsl, NULL);
        if (s_r1f.ubo) vkDestroyBuffer(s_dev, s_r1f.ubo, NULL);
        mem_free(&s_r1f.ubo_mem);
        for (u32 i = 0; i < 3; i++) {
            if (s_r1m.pso[i]) vkDestroyPipeline(s_dev, s_r1m.pso[i], NULL);
            if (s_r1m.mod[i]) vkDestroyShaderModule(s_dev, s_r1m.mod[i], NULL);
        }
        if (s_r1m.pl) vkDestroyPipelineLayout(s_dev, s_r1m.pl, NULL);
        if (s_r1m.pool) vkDestroyDescriptorPool(s_dev, s_r1m.pool, NULL);
        if (s_r1m.dsl) vkDestroyDescriptorSetLayout(s_dev, s_r1m.dsl, NULL);
        if (s_r1m.ubo) vkDestroyBuffer(s_dev, s_r1m.ubo, NULL);
        mem_free(&s_r1m.ubo_mem);
    }
    memset(&s_r1f, 0, sizeof s_r1f);
    memset(&s_r1m, 0, sizeof s_r1m);
}
