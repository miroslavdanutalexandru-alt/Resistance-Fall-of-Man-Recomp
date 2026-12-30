/* V17: OLD RSX_TEX_MIPS (rsx_d3d12_backend.c tex_mips_on, default 1). CE always uploads the
 * guest's mip chain; RSX_TEX_MIPS=0 keeps OLD's off path: 2D textures upload (and hash) level 0
 * only. Cubes keep their chain (it sets the face stride; OLD never cut it either), as do 3D. */
#ifndef R1_TEX_MIPS_H
#define R1_TEX_MIPS_H
#include <stdlib.h>

static int r1_tex_mips_parse(const char* e) { return e ? atoi(e) : 1; }

static int r1_tex_mips_on(void)
{
    static int en = -1;
    if (en < 0) en = r1_tex_mips_parse(getenv("RSX_TEX_MIPS"));
    return en;
}

static unsigned r1_tex_levels(unsigned levels, int cube, unsigned depth)
{
    return !r1_tex_mips_on() && !cube && depth <= 1u && levels > 1u ? 1u : levels;
}
#endif
