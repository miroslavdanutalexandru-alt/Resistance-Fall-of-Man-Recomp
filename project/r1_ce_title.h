#pragma once
#include "r1_ce_texpack.h"

#if __has_include("rsx_ce_title.h")
#include "rsx_ce_title.h"
static const rsx_ce_title r1_title = {
    .mode_map = {RSX_CE_OFF, RSX_CE_FSR3, RSX_CE_DLSS, RSX_CE_XESS, RSX_CE_OFF},
    .default_mode = RSX_CE_FSR3,
    .water_key = "RFOM_WATER_SHADER",
    .install_packs = r1_ce_texpack_install
};
#endif

static unsigned r1_ce_install_providers(int slot_free)
{
#ifdef RSX_CE_TITLE_H
    return rsx_ce_title_install(&r1_title, slot_free);
#else
    /* Prior reviewed snapshots only expose the texture stand-in slot. */
    return r1_ce_texpack_install(slot_free);
#endif
}
