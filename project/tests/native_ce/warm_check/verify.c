/* Keep play-only entry points local so clang drops them and their game imports. */
#include <stdint.h>
static int rsx_vulkan_engine_init(uint32_t, uint32_t, const char*);
static void rsx_vulkan_engine_shutdown(void);
static int rsx_vulkan_engine_pump_messages(void);
/* Include the configured CE engine to exercise its private list and PSO paths. */
#include "rsx_vulkan_engine.c"

double g_rsx_frame_pso_ms, g_rsx_frame_gpu_wait_ms; /* Draw-thread telemetry only. */
static PFN_vkCreateGraphicsPipelines create_pipelines;
static unsigned created, rejected;

static VKAPI_ATTR VkResult VKAPI_CALL count_create(VkDevice device, VkPipelineCache cache,
    uint32_t count, const VkGraphicsPipelineCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkPipeline* out)
{
    VkResult result = create_pipelines(device, cache, count, info, allocator, out);
    for (uint32_t i = 0; i < count; ++i) {
        if (result == VK_SUCCESS && out[i]) ++created;
        else ++rejected;
    }
    return result;
}

static int compile_texts(void)
{
    unsigned ok[2] = {0}, failed = 0;
    for (u32 i = 0; i < s_list_ntx; ++i) {
        const EngListText* t = &s_list_tx[i];
        u32 stage;
        memcpy(&stage, t->text - 4, 4);
        char* source = malloc((size_t)t->len + 1);
        if (!source) return 1;
        memcpy(source, t->text, t->len);
        source[t->len] = 0;
        char log[1024] = {0};
        u32* words = NULL;
        if (stage <= 1 && eng_text_hash(source, stage) == t->hash &&
            rsx_hlsl_to_spirv(source, stage, &words, log, sizeof log) >= 5 &&
            words && words[0] == 0x07230203u) {
            ++ok[stage];
        } else {
            fprintf(stderr, "shader %016llx failed: %s\n", (unsigned long long)t->hash, log);
            ++failed;
        }
        free(words);
        free(source);
    }
    printf("CE SPIR-V: vertex=%u fragment=%u failed=%u\n", ok[0], ok[1], failed);
    return failed != 0;
}

int main(int argc, char** argv)
{
    if (argc != 2 || !rsx_hlsl_to_spirv_available()) return 2;
    _putenv_s("PS3RECOMP_VK_CACHE_DIR", "");
    _putenv_s("PS3RECOMP_SPIRV_CACHE", argv[1]);
    _putenv_s("PS3RECOMP_PSO_LIST", "1");
    _putenv_s("PS3RECOMP_PSO_PREWARM", "0");
    _putenv_s("PS3RECOMP_PSO_WAIT", "1");
    eng_list_start();
    if (!s_list_ntx || !s_list_npp) {
        fprintf(stderr, "CE found no usable pipeline list\n");
        eng_list_stop();
        return 2;
    }
    /* The list is staged in a fresh directory; no existing SPIR-V is loaded. */
    int failed = compile_texts();
    s_headless = 1;
    s_width = 1280;
    s_height = 720;
    eng_read_scale();
    if (eng_init_device() != 0) {
        fprintf(stderr, "Vulkan unavailable: no pipeline results\n");
        eng_list_stop();
        eng_release_device();
        return failed ? 1 : 3;
    }
    /* Exclude CE's helper pipelines from the driver count. */
    create_pipelines = vkCreateGraphicsPipelines;
    vkCreateGraphicsPipelines = count_create;
    unsigned unsupported = 0;
    for (u32 i = 0; i < s_list_npp; ++i) {
        const u32 flags = s_list_pp[i].w[ENG_LIST_PIPE_WORDS - 1];
        /* This headless configuration covers only single-sample SDR builds. */
        if (!flags || (flags & ~0x3fu)) ++unsupported;
        const LONG before = s_warm_made + s_warm_had;
        eng_warm_one(&s_list_pp[i]);
        if (before == s_warm_made + s_warm_had)
            fprintf(stderr, "warm failed at CE index %u\n", i);
    }
    printf("CE warm: entries=%u made=%ld had=%ld missing=%ld failed=%ld unsupported=%u\n",
        s_list_npp, s_warm_made, s_warm_had, s_warm_missing, s_warm_failed, unsupported);
    printf("Vulkan (%s): created=%u rejected=%u\n", s_props.deviceName, created, rejected);
    failed |= unsupported || !created || rejected || s_warm_made + s_warm_had != (LONG)s_list_npp;
    eng_shutdown(NULL);
    eng_release_device();
    return failed;
}
