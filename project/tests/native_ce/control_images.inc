// Only the isolated probe build requests CE's atomic PPM readback.
static void r1_control_image(uint32_t player, ULONGLONG now, ULONGLONG update)
{
    static uint32_t owner;
    static ULONGLONG last, since, tick;
    static unsigned streak, saved;
    static bool pending, failed;
    if (failed || saved == 3) return;

    char level[32];
    rfx_level_name(level, sizeof level);
    // PPU 0x2918A8: a positive script state OR the global value 1 returns true.
    const uint32_t base = vm_read32(0x006BD648u - 0x77E4u);
    const uint32_t flag = base >= 0x7F5Cu ? vm_read32(base - 0x7F5Cu) : 0;
    if (!player || !update || now - update > 200 || strcmp(level, "level40") ||
        vm_read32(player + 0x3F04u) != 0 || !flag || vm_read32(flag) == 1 ||
        owner != player || now - last > 200) {
        if (pending) failed = true;
        owner = player;
        last = now;
        streak = 0;
        return;
    }
    last = now;
    if (pending) {
        if (GetFileAttributesA("logs\\control.req") != INVALID_FILE_ATTRIBUTES) return;
        char path[64];
        snprintf(path, sizeof path, "logs\\control-%u.ppm", saved + 1);
        if (!MoveFileA("logs\\control.ppm", path)) { failed = true; return; }
        fprintf(stderr, "[control] saved %u player=%08x t=%llu\n", ++saved, player, now);
        pending = false;
        streak = 0;
        return;
    }
    if (tick == update) return;
    tick = update;
    if (!streak++) since = now;
    if (streak < 10 || now - since < 500) return;
    HANDLE file = CreateFileA("logs\\control.req", GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                              CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) { failed = true; return; }
    CloseHandle(file);
    pending = true;
    fprintf(stderr, "[control] request %u player=%08x ticks=%u t=%llu\n", saved + 1, player, streak, now);
}
