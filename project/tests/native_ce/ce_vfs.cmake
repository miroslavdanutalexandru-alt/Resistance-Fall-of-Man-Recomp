string(PREPEND body "#include \"${sdk}/libs/system/lang_fallback.h\"\n")
if(rel STREQUAL "runtime/syscalls/sys_fs.c")
    r1_section(policy title_src "void (*volatile g_vfs_override_hook)" "static void ps3_vfs_ps3game_fallback_impl(char* path, size_t cap)\n{")
    r1_hook(body "void ps3_vfs_ps3game_fallback(char* path, size_t cap)"
        "static void ps3_vfs_ps3game_fallback_impl(char*, size_t);\n${policy}static void ps3_vfs_ps3game_fallback_impl(char* path, size_t cap)")
    r1_hook(body "    ps3_vfs_overlay(path, cap);" "")
    r1_hook(body "ps3_vfs_ps3game_fallback_impl(path, cap);" "ps3_vfs_ps3game_fallback_impl(path, cap);\n    if (reading && path && *path) ps3_vfs_overlay(path, cap);")
    set(signature "void sys_fs_translate_path(const char* ps3_path, char* host_path, int host_path_size)")
    r1_hook(body "${signature}" "static void r1_translate(const char* ps3_path, char* host_path, int host_path_size, int reading)")
    r1_hook(body "ps3_vfs_ps3game_fallback(host_path, (size_t)host_path_size);" "ps3_vfs_ps3game_fallback_ex(host_path, (size_t)host_path_size, reading);")
    r1_hook(body "int64_t sys_fs_open(ppu_context* ctx)" "${signature}
{ r1_translate(ps3_path, host_path, host_path_size, 0); }
void sys_fs_translate_path_read(const char* path, char* out, int cap)
{ r1_translate(path, out, cap, 1); }
static LfBinkPlan s_bink_plan[SYS_FS_FD_MAX];
static volatile int s_disc_lang[20];
int64_t sys_fs_open(ppu_context* ctx)")
    foreach(op IN ITEMS open stat opendir)
        set(mode 1)
        if(op STREQUAL "open")
            set(mode "ps3_vfs_open_is_read_only((uint32_t)flags)")
        endif()
        string(REGEX MATCH "int64_t sys_fs_${op}\\(ppu_context\\* ctx\\)[^}]+sys_fs_translate_path\\(ps3_path, host_path, sizeof\\(host_path\\)\\);" site "${body}")
        if(NOT site)
            message(FATAL_ERROR "Missing sys_fs_${op} translation")
        endif()
        string(REPLACE "sys_fs_translate_path(ps3_path, host_path, sizeof(host_path));" "r1_translate(ps3_path, host_path, sizeof(host_path), ${mode});" adapted "${site}")
        r1_hook(body "${site}" "${adapted}")
    endforeach()
    r1_section(voice title_src "/* PC port: speech the disc" "/* A DIRECTORY open")
    r1_hook(voice "if (!fp && access" "if (!fp && ps3_vfs_open_is_read_only(flags) && access")
    r1_hook(body "/* A DIRECTORY open" "${voice}/* A DIRECTORY open")
    r1_section(bink title_src "/* PC port: a Bink movie" "/* Claim a free slot")
    r1_hook(body "/* Claim a free fd slot" "${bink}/* Claim a free fd slot")
    r1_hook(body "f->fp     = fp;" "s_bink_plan[slot] = bplan;\n    f->fp     = fp;")
    r1_hook(body "size_t nread = fread(buf, 1, (size_t)size, fp);" "size_t nread = fread(buf, 1, (size_t)size, fp);
    if (f && f->active && nread && pos_before >= 0) {
        const LfBinkPlan* plan = &s_bink_plan[f - g_sys_fs_fds];
        if (plan->n) lf_bink_apply(plan, (uint64_t)pos_before, (uint8_t*)buf, nread);
    }")
else()
    r1_hook(body "extern \"C\" void ps3_vfs_ps3game_fallback(char* path, size_t cap);"
        "extern \"C\" void ps3_vfs_ps3game_fallback_ex(char*, size_t, int);\nextern \"C\" int ps3_vfs_open_is_read_only(uint32_t);")
    r1_hook(body "static void host_path(char* out, size_t cap, const char* guest)" "static void host_path(char* out, size_t cap, const char* guest, bool reading = false)")
    r1_hook(body "ps3_vfs_ps3game_fallback(out, cap);" "ps3_vfs_ps3game_fallback_ex(out, cap, reading);")
    foreach(op IN ITEMS Open SdataOpen Stat Opendir)
        set(mode true)
        if(op STREQUAL "Open")
            set(mode "ps3_vfs_open_is_read_only(flags)")
        endif()
        string(REGEX MATCH "static void cellFs${op}\\(ppu_context\\* ctx\\)[^}]+host_path\\(hpath, sizeof hpath, gpath\\);" site "${body}")
        if(NOT site)
            message(FATAL_ERROR "Missing cellFs${op} translation")
        endif()
        string(REPLACE "sizeof hpath, gpath);" "sizeof hpath, gpath, ${mode});" adapted "${site}")
        r1_hook(body "${site}" "${adapted}")
    endforeach()
    r1_section(voice title_src "/* PC port: speech the disc" "    if (hfd < 0) {")
    r1_hook(voice "if (hfd < 0 && acc" "if (hfd < 0 && ps3_vfs_open_is_read_only(flags) && acc")
    r1_hook(body "int hfd = open(hpath, oflags | O_BINARY, 0666);" "int hfd = open(hpath, oflags | O_BINARY, 0666);\n    ${voice}")
    r1_section(hitch title_src "/* PORT_HITCH_LOG: the slowest" "/* ---- handlers ---- */")
    r1_hook(body "static void cellFsRead(ppu_context* ctx)" "#include <chrono>\n${hitch}static void cellFsRead(ppu_context* ctx)")
    r1_hook(body "long fpos_before = ftell(f);" "long fpos_before = ftell(f);
    using Clock = std::chrono::steady_clock;
    const bool timing = fs_hitch_on();
    const auto start = timing ? Clock::now() : Clock::time_point{};")
    r1_hook(body "const int64_t pos64 = ps3_fs_read_hook ?" "const auto io = timing ? Clock::now() : Clock::time_point{};
    const int64_t pos64 = (timing || ps3_fs_read_hook) ?")
    r1_hook(body "fs_read_time_log(\"read\", fd," "if (timing) {
        const auto end = Clock::now();
        using Ms = std::chrono::duration<double, std::milli>;
        const double ms = Ms(end - start).count();
        if (ms > t_fs_slow.ms) {
            t_fs_slow = {ms, 0, Ms(io - start).count(), Ms(end - io).count(),
                         (uint64_t)pos64, nbytes, n, (uint32_t)ctx->lr, 0, {}};
            if (fd >= 0 && fd < FS_MAX)
                snprintf(t_fs_slow.path, sizeof t_fs_slow.path, \"%s\", g_fd_path[fd]);
        }
    }
    fs_read_time_log(\"read\", fd,")
endif()
