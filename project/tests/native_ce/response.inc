// Serialize the complete guest report write against the next player observation.
static SRWLOCK response_lock = SRWLOCK_INIT;
static unsigned interval, reports, rx, ly;
static bool scripted_input, short_report;

extern "C" void response_begin(unsigned short* buttons, int len)
{
    AcquireSRWLockExclusive(&response_lock);
    if (!interval) return;
    if (len < 8) { short_report = true; return; }
    rx = scripted_input && interval >= 31 && interval <= 60 ? 224 :
         scripted_input && interval >= 91 && interval <= 120 ? 32 : 128;
    ly = scripted_input && interval >= 151 && interval <= 210 ? 16 : 128;
    memset(buttons + 2, 0, 18 * sizeof(*buttons));
    buttons[4] = (unsigned short)rx;
    buttons[5] = buttons[6] = 128;
    buttons[7] = (unsigned short)ly;
}

extern "C" void response_end()
{
    if (interval) ++reports;
    ReleaseSRWLockExclusive(&response_lock);
}

static void response_tick(uint32_t player, ULONGLONG now, ULONGLONG update)
{
    static uint32_t owner;
    static ULONGLONG previous, since;
    static bool done;
    static FILE* out;
    if (done || update == previous) return;
    char level[32];
    rfx_level_name(level, sizeof level);
    const uint32_t base = vm_read32(0x006BD648u - 0x77E4u);
    const uint32_t flag = base >= 0x7F5Cu ? vm_read32(base - 0x7F5Cu) : 0;
    const bool valid = player && player == owner && update > previous && update - previous <= 200 &&
        now - update <= 200 && !strcmp(level, "level40") && !vm_read32(player + 0x3F04u) &&
        flag && vm_read32(flag) != 1;
    previous = update;
    owner = player;
    if (!out && !valid) { since = update; return; }
    if (!out && update - since < 750) return;
    AcquireSRWLockExclusive(&response_lock);
    if (!out) {
        const char* mode = getenv("R1_RESPONSE");
        if (mode && (!strcmp(mode, "neutral") || !strcmp(mode, "script"))) {
            scripted_input = !strcmp(mode, "script");
            out = fopen("logs\\response.csv", "wbx");
            if (out) fprintf(out, "%s\n", mode);
        }
    }
    if (!out || !valid || short_report) done = true;
    if (!done) {
        fprintf(out, "%u,%llu,%u,%u,%u,%u,%.9g,%.9g,%.9g,%.9g\n", interval, update, player,
                reports, rx, ly, ml_rdf(player + 0x364), ml_rdf(player + 0x3E80),
                ml_rdf(player + 0x3E84), ml_rdf(player + 0x3E88));
        done = interval == 240;
        ++interval;
        reports = rx = ly = 0;
    }
    if (done) {
        interval = 0;
        if (out) fclose(out);
    }
    ReleaseSRWLockExclusive(&response_lock);
}
