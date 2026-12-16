// Launcher categories: which options each settings page lists, and under which heading (the same pages as the
// Resistance 2 / 3 launchers).
//
// Options are looked up by their settings.ini key; "prefix*" matches every key that starts with prefix and a
// key the launcher does not have is skipped. "@name" is a control that is not a g_set option (the FOV slider,
// the mouse rows, the use button), drawn by layout_special() in launcher.cpp. Where an option is shown does not
// change what it does or what the reset buttons reset. Any option no group lists appears on the Advanced page
// under OTHER, so nothing can go missing. P_HIDDEN groups (testing, logs, tools for testers) are not shown:
// cat_mark_hidden() marks their options hidden, so they keep their defaults whatever settings.ini says, and the
// logging ones (k_cat_nobat) write nothing to settings.bat.
#define P_HIDDEN (-1)
struct CatGroup { int page; const char* head; const char* keys; const char* note; };
static const CatGroup g_cat[] = {
    { P_DISPLAY,  "SCREEN",                       "display window monitor winremember resizable altenter altmenu accesskeys aspect hudfix seamless", nullptr },
    { P_DISPLAY,  "FRAME RATE",                   "fps menufps vsync present dsync", nullptr },
    { P_DISPLAY,  "HDR",                          "hdr*", nullptr },
    { P_DISPLAY,  "PICTURE",                      "gamma", nullptr },
    { P_GRAPHICS, "RESOLUTION",                   "res filter", nullptr },
    { P_GRAPHICS, "QUALITY",                      "aniso lodbias shadowscale ssao aoquality", nullptr },
    { P_GRAPHICS, "VIEW",                         "@fov gunfov", nullptr },
    { P_GRAPHICS, "ACCESSIBILITY",                "colorblind", nullptr },
    { P_GRAPHICS, "PC REMASTER (OFF = PS3 LOOK)", "mblur lut lutmix", nullptr },
    { P_UPSCALE,  "ANTI-ALIASING AND UPSCALING",  "fsr upscale dlsspreset sharpen fsr_sharp objmv", nullptr },
    { P_UPSCALE,  "FRAME GENERATION AND LATENCY", "dlss_fg fg_backend reflex latency", nullptr },
    { P_PERF,     "SHADER CACHE",                 "precompile shaderthreads psolibkeep", nullptr },
    // same-picture renderer micro-optimisations, all Off: no measurable gain in the 12-16 A/B (3x each, level20)
    { P_HIDDEN,   "EXPERIMENTAL (RENDERER)",      "barrierbatch gpuupload psomemo presentnoclear fsrfastmatch rtvtxfast", nullptr },
    { P_CONTROLS, "MOUSE",                        "@mouse msensy adssens aimhold aimassist grab_mouse crosshair xhair_color xhair_size", nullptr },
    { P_CONTROLS, "CONTROLLER",                   "@padint deadzone curve padbackend padglyphs nswap lightbar "
                                                  "pad_disconnect_pause pad_southpaw p1pad rumble enterbtn padbg outerdz antidz trigdz turnboost modernaim moderncurve moderndz crouchmode",
      "Controllers work automatically. Their buttons are set in the game's own Options \xE2\x80\xBA Controls screen." },
    { P_CONTROLS, "LOCAL CO-OP",                  "coop p2pad", nullptr },
    { P_CONTROLS, "GYRO",                         "gyro gyrosens gyroinvy gyrospace gyrocal", nullptr },
    { P_CONTROLS, "PC REMASTER (OFF = PS3 LOOK)", "sixaxis adtrig weaponkeys", nullptr },
    { P_CONTROLS, "CONTROLLER BUTTONS",           "padmap_*",
      "Also in game: F10 \xE2\x80\xBA More PC Options \xE2\x80\xBA Controller layout. Key bindings for keyboard and "
      "mouse are above." },
    { P_ONLINE,   "ONLINE PLAY",                  "online mp_pause_keys",
      "Off by default. On: the Online menu connects to the community server r1.rfom.online (run by a fan, not Sony). "
      "Single player is the same either way." },
    { P_AUDIO,    "SOUND",                        "speakers audio_channels audio_buffer volume audio_mono", nullptr },
    { P_AUDIO,    "IN THE BACKGROUND",            "background", nullptr },
    { P_AUDIO,    "PC REMASTER (OFF = PS3 LOOK)", "spatial fullrange hfcut", nullptr },
    { P_UI,       "NOTIFICATIONS",                "trophytoast trophystyle", nullptr },
    { P_UI,       "MOVIES",                       "cutscene_skip cutscene_skip_all skiphint", nullptr },
    { P_UI,       "OVERLAYS",                     "overlay overlay_pos ovgraph uiscale benchkey", nullptr },
    { P_UI,       "PHOTO MODE AND DISCORD",       "photo discord", nullptr },
    { P_HIDDEN,   "TESTING (NEW FIXES)",          "t_surfindex t_spinrelax t_keepawake t_wccopycb t_srvcache t_shadowtaps t_fpfinite t_fsrexp hudfix t_hudedges t_scriptwalk t_scriptturn t_aimassistrestore t_kbmdrivefix t_dualpistolrmb t_dualpistolslot t_audiospu t_pmstub t_fghudlost t_fgcamskin t_fgvmcam t_waitflipfree t_mblurvm t_audiolimit t_pacingtol "
                                                  "t_rtvtxskip t_evqdestroy t_locksleep t_sigpoll t_lwmutex t_ftexclude t_blitwait t_statspause t_fsprefetch t_icallcache t_icall2way t_fpprec t_vtxexact t_texexact t_texwatch t_rtreadstamp t_cubeface t_shadowborder t_alphafloat t_clipmask t_lodscene t_sampaddr t_fmadds_fused t_fmas_exact t_farith_exact t_vmx_nj t_vexplog t_spu_xfloat t_shaderrec cheat_unlock t_spu_fpmode t_spu_dpnear t_cathassist t_creamprobe t_airate30 t_rtblit2 t_rtblitsafe t_mirrorhw t_camfilldecay t_mvmrt t_spu_dpdenorm t_vblanklock t_limdeadline t_mmrender t_vtxreuse2 t_dispscanrev",
      "Untested fixes in this build, all On (Unlock all extras is a cheat and Record shaders is for building the shared "
      "shader list, both Off; Screen clock follows a 60 Hz monitor is opt-in, Off; Auger see-through shimmer is Off until fixed). If something breaks, set its row Off and report which." },
    { P_HIDDEN,   "TESTING (DIAGNOSTIC LOGS)",    "t_frametime t_statslog t_hitchlog t_hitchimports t_ppusample t_walkermeter t_fgdiag t_rtvtxdbg t_recprof t_mtreplayab t_spujobs t_pmstublog",
      "Logs for bug reports, all Off. Turn one on only for a test run; they are written to the logs folder." },
    { P_ADVANCED, "START-UP AND QUITTING",        "skipintro quit", nullptr },
    { P_ADVANCED, "GAMEPLAY",                     "gore dyndiff", nullptr },
    { P_ADVANCED, "CHEATS (SINGLE PLAYER)",       "cheat_god cheat_ammo cheat_grenades cheat_keys cheat_unlock", nullptr },
    { P_ADVANCED, "LANGUAGE",                     "language", nullptr },
    { P_ADVANCED, "MODS AND TEXTURES",            "mods texpack hdui", nullptr },
    { P_ADVANCED, "SAVES",                        "savedir savebackup", nullptr },
    { P_ADVANCED, "CPU THREADS",                  "pcores threadprio", nullptr },
    { P_ADVANCED, "UPDATES",                      "updates", nullptr },
    { P_HIDDEN,   "TOOLS FOR TESTERS",            "net_trace benchclock benchwarm", nullptr },   // bench rows: Saves & tools (LX_TOOLS_KEYS)
};
static const char* g_page_title[P_COUNT] = { "Display", "Graphics", "Upscaling & Frame Generation", "Performance",
                                             "Controls", "Multiplayer", "Audio", "Interface & Notifications",
                                             "Advanced", "Achievements", "Saves & tools", "About" };
static const char* g_page_intro[P_COUNT] = {
    "How the game window looks and how fast it runs.",
    "Image quality. Higher settings look better and cost more GPU time.",
    "Anti-aliasing, DLSS / FSR / XeSS upscaling, sharpening and frame generation.",
    "How the game builds its shaders.",
    "",
    "Online custom games on a community server (default r1.rfom.online).",
    "Sound output, and what the game does while it is in the background.",
    "Notifications, hints and overlays the game shows while you play.",
    "Start-up, gameplay, mods, saves and updates.",
    "", "", "" };

enum { CAT_FOV = -1, CAT_MOUSE = -2, CAT_PADINT = -3 };
static void layout_special(int id, float x, float& y, float w);   // launcher.cpp

// calls f(index into g_set, or a CAT_ id for "@name") for every entry of the space-separated key list, in order
template <class F> static void cat_each(const char* keys, F f)
{
    for (const char* p = keys; *p;) {
        while (*p == ' ') p++;
        const char* e = p; while (*e && *e != ' ') e++;
        if (e > p && *p == '@') {
            const std::string n(p + 1, e);
            f(n == "fov" ? CAT_FOV : n == "mouse" ? CAT_MOUSE : CAT_PADINT);
        } else if (e > p) {
            const bool pre = e[-1] == '*';
            const size_t n = (size_t)(e - p) - (pre ? 1 : 0);
            for (size_t i = 0; i < g_set.size(); i++) {
                const char* k = g_set[i].key;
                if (pre ? strncmp(k, p, n) == 0 : (strlen(k) == n && strncmp(k, p, n) == 0)) {
                    f((int)i);
                    if (!pre) break;
                }
            }
        }
        p = e;
    }
}
static bool cat_placed(int si)
{
    bool found = false;
    for (auto& g : g_cat) cat_each(g.keys, [&](int i) { if (i == si) found = true; });
    return found;
}
static void cat_group(float x, float& y, float w, const char* head, const char* note, const std::vector<int>& rows,
                      bool& first)
{
    if (rows.empty()) return;
    if (!first) y += SF(18);
    first = false;
    deco(D_H2, RectF(x, y, w, SF(22)), head); y += SF(26);
    if (note) { deco(D_NOTE, RectF(x, y, w, SF(40)), note); y += SF(44); }
    for (int si : rows) {
        if (si >= 0) layout_setting_row(x, y, w, si);
        else layout_special(si, x, y, w);
    }
}
// the groups of one page; the Advanced page also lists every option no group places (OTHER)
static void layout_cat_groups(float x, float& y, float w, int page, bool first = true)
{
    for (auto& g : g_cat) {
        if (g.page != page) continue;
        std::vector<int> rows;
        cat_each(g.keys, [&](int i) { rows.push_back(i); });
        cat_group(x, y, w, g.head, g.note, rows, first);
    }
    if (page == P_ADVANCED) {
        std::vector<int> rows;
        for (int i = 0; i < (int)g_set.size(); i++) if (!cat_placed(i)) rows.push_back(i);
        cat_group(x, y, w, "OTHER", nullptr, rows, first);
    }
}

// logs, traces and tester tools: never written to settings.bat by the launcher
static const char* const k_cat_nobat = "t_frametime t_statslog t_hitchlog t_hitchimports t_ppusample t_walkermeter "
                                       "t_fgdiag t_rtvtxdbg t_recprof t_mtreplayab t_spujobs t_pmstublog t_shaderrec "
                                       "net_trace";
// Setting::hidden for the options of the P_HIDDEN groups that no visible group also lists. Call once, after every
// option is registered and before settings.ini is read.
static void cat_mark_hidden()
{
    for (auto& g : g_cat)
        if (g.page == P_HIDDEN) cat_each(g.keys, [&](int i) { if (i >= 0) g_set[i].hidden = true; });
    for (auto& g : g_cat)
        if (g.page != P_HIDDEN) cat_each(g.keys, [&](int i) { if (i >= 0) g_set[i].hidden = false; });
    cat_each(LX_TOOLS_KEYS, [&](int i) { if (i >= 0) g_set[i].hidden = false; });   // rows on the Saves & tools page
    cat_each(k_cat_nobat, [&](int i) { if (i >= 0 && g_set[i].hidden) g_set[i].nobat = true; });
}
