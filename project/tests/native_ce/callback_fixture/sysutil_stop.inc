/* One-way shutdown only. The controller must stop external producers (disc,
 * OSK, NP, exit requests) first. No late work is rebound to a new guest. */
int r1_sysutil_close(void)
{
    return callback_close(&r1_sysutil, 1);
}

int r1_sysutil_drain(DWORD budget)
{
    callback_report report;
    if (callback_drain(&r1_sysutil, 1, budget, &report) != CB_DRAINED) return 0;
    GuestCompletion* item = s_completion_head;
    s_completion_head = s_completion_tail = NULL;
    while (item) {
        GuestCompletion* next = item->next;
        free(item);
        item = next;
    }
    s_event_head = s_event_tail = 0;
    memset(s_callbacks, 0, sizeof(s_callbacks));
    s_disc_change_cb = NULL;
    s_disc_change_arg = NULL;
    s_osk_pump = NULL;
    s_pump_seen = 0;
    return 1;
}
