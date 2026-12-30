volatile u32 g_pad_data_ea0;
void r1_pad_sweep_end(void);    /* r1_ce_window.c */
void r1_install_window(void);   /* r1_ce_window.c */
int osk_native_win32_input_active(void) { return g_rfom_input_block; }

static void r1_report(void* user, u32 port, u32 ea, u32 setting, CellPadData* data)
{
    if (!port) {
        update_device();
        if (g_rfom_prompt_tick) g_rfom_prompt_tick();
    }
    CellPadHostOverride input = {0};
#ifdef R1_CE_YORK_AUTOSTART
    /* The level text loads before the card accepts Start. Retry only until
       the first scene, never in a subsequent pause or document screen. */
    static int done;
    static ULONGLONG first;
    if (g_rfom_play_ms || g_rfom_pause_ui || g_rsx_frame_draws > 100) done = 1;
    if (!port && !done && g_rfom_space_start && !g_rfom_input_block && !g_pad_inj_until) {
        const ULONGLONG now = GetTickCount64();
        if (!first) first = now;
        if (now - first >= 30000) done = 1;
        else if ((now - first) % 2000 < 120) {
            input.set_buttons = CELL_PAD_CTRL_START;
            cellPad_apply_host_override(data, setting, &input);
        }
    }
#endif
    if (g_rfom_input_block) {
        input.neutral = 1;
        cellPad_apply_host_override(data, setting, &input);
    } else if (!port && g_pad_inj_until) {
        extern unsigned long long ps3_ms_now(void);
        input.until_ms = g_pad_inj_until;
        input.now_ms = ps3_ms_now();
        input.clear_buttons = (u16)g_pad_inj_clear;
        input.set_buttons = (u16)g_pad_inj_btn;
        input.override_sticks = 1;
        input.sticks = g_pad_inj_sticks;
        cellPad_apply_host_override(data, setting, &input);
    }
    if (port) return;
    g_pad_data_ea0 = ea;
    if (!data->len) return;
    ++s_pad0_deliv;
    u16* b = data->button;
    g_rfom_pad0_btns = b[2] | (b[3] << 8);
    g_rfom_pad_btns0 = cellPad_host_kind(0) == CELL_PAD_HOST_NONE ? 0 : (u16)g_rfom_pad0_btns;
    if (!input.neutral) pad_aim_center(&b[2], &b[4], &b[5]);
    static int menu;
    int pressed = (b[2] & (CELL_PAD_CTRL_START | CELL_PAD_CTRL_SELECT)) != 0;
    if (pressed && !menu && g_rfom_play_ms && GetTickCount64() - g_rfom_play_ms < 100)
        g_rfom_menu_press_ms = GetTickCount64();
    menu = pressed;
}

static int r1_host_input(void* user, int focused, CellPadHostInput* out)
{
    static int loaded;
    r1_pad_sweep_end();
    if (!loaded) { ctl_extra_load(); loaded = 1; }
    PadHostState* hs = &s_host_state[0];
    memset(hs, 0, sizeof *hs);
    hs->analog_lx = hs->analog_ly = hs->analog_rx = hs->analog_ry = 128;
    if (!focused || g_rfom_input_block || !pad_host_window_focused()) {
        ce_mouse_poll(0, 0);
        InterlockedExchange(&g_kbm_ml_dx, 0);
        InterlockedExchange(&g_kbm_ml_dy, 0);
        g_rfom_use_kbm = g_rfom_input_kbm = 0;
        g_ml_kbm_ms = 0;
        return 0;
    }
    const unsigned long long travel = g_kbm_mouse_abs, last = g_ml_kbm_ms;
    pad_poll_keyboard();
    out->buttons = hs->buttons;
    out->lx = hs->analog_lx; out->ly = hs->analog_ly;
    out->rx = hs->analog_rx; out->ry = hs->analog_ry;
    out->l2 = hs->trigger_l2; out->r2 = hs->trigger_r2;
    int used = travel != g_kbm_mouse_abs || out->buttons || out->lx != 128 ||
               out->ly != 128 || out->rx != 128 || out->ry != 128;
    if (!used) g_ml_kbm_ms = last;
    g_rfom_input_kbm = used || cellPad_host_kind(0) == CELL_PAD_HOST_NONE;
    return used;
}

void r1_install_input(void)
{
    rsx_host_window_escape_closes(0);
    r1_install_window();
    cellPad_set_host_input(r1_host_input, NULL);
    cellPad_set_output_filter(r1_report, NULL);
    cellpad_set_glyph_pref(getenv("RFOM_PAD_GLYPHS"));
    cellpad_set_pad_opt("nswap", getenv("PAD_NINTENDO_SWAP"));
    cellpad_set_pad_opt("gyrosens", getenv("PAD_GYRO_SENS"));
    cellpad_set_pad_opt("gyroinvy", getenv("PAD_GYRO_INVERT_Y"));
    cellpad_set_pad_opt("gyro", getenv("PAD_GYRO"));
    cellpad_set_pad_opt("PAD_SIXAXIS", getenv("PAD_SIXAXIS"));
}
