#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rsx_draw_engine.h"

static FILE* output;

static u32 translated(void* user, const char* vs, const char* ps,
                      const rsx_be_render_state* rs, const rsx_vertex_layout_plan* layout,
                      u32 stride, rsx_be_format format, u32 targets)
{
    const u32 lengths[] = {(u32)strlen(vs), (u32)strlen(ps)};
    if (fwrite(lengths, sizeof lengths, 1, output) != 1 ||
        fwrite(vs, 1, lengths[0], output) != lengths[0] ||
        fwrite(ps, 1, lengths[1], output) != lengths[1]) exit(3);
    return 1;
}

int main(int argc, char** argv)
{
    if (argc != 2 || _putenv_s("PS3RECOMP_GUEST_DIR", argv[1]) ||
        _putenv_s("RSX_GUEST_REBUILD", "1") || _putenv_s("RSX_ASYNC_SHADERS", "0")) return 2;
    output = fopen("translated.bin", "wbx");
    if (!output) return 2;
    rsx_draw_backend backend = {0};
    backend.pipeline_create = translated;
    rsx_draw_engine_set_backend(&backend);
    rsx_draw_engine_init(1280, 720);
    return 4; /* CE terminates after the synchronous guest rebuild. */
}
