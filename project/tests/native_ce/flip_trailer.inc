/* Included into the generated cellGcmSys.c (CMakeLists.txt, GCM_FLIP_TRAILER).
 *
 * A flip that stops the drain stops it before the title's end-of-kick
 * release: R1's kick (0x93624) is SEMAPHORE_OFFSET 0x400/RELEASE, the flip,
 * SEMAPHORE_OFFSET 0x410/RELEASE token, and its next flip (0x7F7A0 ->
 * 0x7F01C) polls label 0x41 for that token. The RSX writes it as soon as the
 * flip is queued; stopped at the flip, the label waited for the next drain
 * pass (a put change, a tick, after the present). Run the NV406E offset/release
 * pairs straight after the flip before stopping -- labels only, no draws --
 * exactly as the 0x6C case does. GCM_FLIP_TRAILER=0 stops at the flip as before. */
static void r1_flip_trailer_release(u32 put)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("GCM_FLIP_TRAILER"); on = !(e && e[0] == '0'); }
    if (!on) return;
    for (int n = 0; n < 4; n++) {
        if (s_fifo_getoff == put || gcm_fifo_backlog(put, s_fifo_getoff) < 16u) return;
        const u32 ea = gcm_io2ea(s_fifo_getoff);
        if (!ea || gcm_io2ea(s_fifo_getoff + 12u) != ea + 12u) return;
        if (vm_read32(ea) != 0x00040064u || vm_read32(ea + 8u) != 0x0004006Cu) return;
        const u32 off = vm_read32(ea + 4u), v = vm_read32(ea + 12u);
        const u32 la = GCM_LABEL_GUEST_BASE + (off & 0xFFFFu);
        s_sema_offset = off;
        gcm_report_copies_flush();
        s_fifo_getoff += 16u;
        if (!gcm_get_eq_put())
            vm_write32(GCM_CONTROL_GUEST_ADDR + 4, s_fifo_getoff);
        atomic_thread_fence(memory_order_release);
        vm_write32(la, v);
        ps3_label_stored(la);
        if (g_gcm_label_write_hook) g_gcm_label_write_hook();
    }
}

