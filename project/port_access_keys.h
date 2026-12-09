/* port_access_keys.h -- WIN_ACCESS_HOTKEYS_FIX (default 1; 0 = old).
 *
 * Pressing Shift five times (sprint / crouch spam) opens the Windows Sticky Keys
 * dialog, holding right Shift for 8 s opens the Filter Keys one, and holding Num
 * Lock for 5 s toggles Toggle Keys: the dialog takes the focus mid-fight. The
 * Microsoft-documented fix for games ("Disabling Shortcut Keys in Games"):
 * while the game window has the focus, and only for a feature that is OFF, clear
 * its shortcut flags (SKF_/TKF_/FKF_ HOTKEYACTIVE + CONFIRMHOTKEY) with
 * SystemParametersInfoW(SPI_SET..., fWinIni 0: never written to the profile).
 * A feature the user has turned on is never touched.
 *
 * The values are read again each time the window gains the focus (so a change
 * made in Windows while the game was in the background is kept) and put back on
 * focus loss, at exit (atexit and a TLS callback, which also runs on
 * ExitProcess) and before a crash or hang report (port_crash.h). Only a
 * TerminateProcess from outside (Task Manager) skips that; the shortcuts then
 * stay off until the next sign-in, as the values are never saved.
 *
 * Plain C and C++. Include it in exactly ONE translation unit per program (it
 * defines port_access_keys_focus / port_access_keys_restore and the TLS hook). */
#pragma once
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#pragma comment(lib, "user32.lib")

#ifdef __cplusplus
#define PORT_AK_C extern "C"
#else
#define PORT_AK_C
#endif

static volatile LONG s_pak_lock;
static int s_pak_mode = -1;            /* -1 not read yet, 0 off (WIN_ACCESS_HOTKEYS_FIX=0), 1 on */
static int s_pak_in;                   /* the last focus state handed in was "focused" */
static volatile LONG s_pak_applied;    /* bits: 1 sticky, 2 toggle, 4 filter keys changed */
static volatile LONG s_pak_abort;      /* a restore ran without the lock (timeout): apply must undo itself */
static STICKYKEYS s_pak_sk;
static TOGGLEKEYS s_pak_tk;
static FILTERKEYS s_pak_fk;

static int pak_lock(long spins)
{
    while (InterlockedCompareExchange(&s_pak_lock, 1, 0)) {
        if (spins-- <= 0) return 0;
        YieldProcessor();
    }
    return 1;
}

/* the values read at focus gain, back; only the features this code changed */
static void pak_restore_now(void)
{
    const LONG m = InterlockedExchange(&s_pak_applied, 0);
    if (m & 1) SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof s_pak_sk, &s_pak_sk, 0);
    if (m & 2) SystemParametersInfoW(SPI_SETTOGGLEKEYS, sizeof s_pak_tk, &s_pak_tk, 0);
    if (m & 4) SystemParametersInfoW(SPI_SETFILTERKEYS, sizeof s_pak_fk, &s_pak_fk, 0);
}

static void pak_apply_now(void)
{
    STICKYKEYS sk; TOGGLEKEYS tk; FILTERKEYS fk;
    ZeroMemory(&sk, sizeof sk); sk.cbSize = sizeof sk;
    ZeroMemory(&tk, sizeof tk); tk.cbSize = sizeof tk;
    ZeroMemory(&fk, sizeof fk); fk.cbSize = sizeof fk;
    const DWORD skm = SKF_HOTKEYACTIVE | SKF_CONFIRMHOTKEY, tkm = TKF_HOTKEYACTIVE | TKF_CONFIRMHOTKEY,
                fkm = FKF_HOTKEYACTIVE | FKF_CONFIRMHOTKEY;
    LONG m = 0;
    if (SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof sk, &sk, 0) && !(sk.dwFlags & SKF_STICKYKEYSON) && (sk.dwFlags & skm)) {
        s_pak_sk = sk; m |= 1; }
    if (SystemParametersInfoW(SPI_GETTOGGLEKEYS, sizeof tk, &tk, 0) && !(tk.dwFlags & TKF_TOGGLEKEYSON) && (tk.dwFlags & tkm)) {
        s_pak_tk = tk; m |= 2; }
    if (SystemParametersInfoW(SPI_GETFILTERKEYS, sizeof fk, &fk, 0) && !(fk.dwFlags & FKF_FILTERKEYSON) && (fk.dwFlags & fkm)) {
        s_pak_fk = fk; m |= 4; }
    if (!m) return;
    /* Published before the change so a restore that comes after it sees what to put back. A restore that
     * timed out on the lock can still run anywhere in this window (before, between or after the SPI_SET
     * calls below) and the SET calls would then win; it raises s_pak_abort first, so the check after the
     * SET calls writes the saved values again. */
    InterlockedExchange(&s_pak_applied, m);
    if (m & 1) { sk.dwFlags &= ~skm; SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof sk, &sk, 0); }
    if (m & 2) { tk.dwFlags &= ~tkm; SystemParametersInfoW(SPI_SETTOGGLEKEYS, sizeof tk, &tk, 0); }
    if (m & 4) { fk.dwFlags &= ~fkm; SystemParametersInfoW(SPI_SETFILTERKEYS, sizeof fk, &fk, 0); }
    if (InterlockedExchange(&s_pak_abort, 0)) {
        InterlockedExchange(&s_pak_applied, 0);
        if (m & 1) SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof s_pak_sk, &s_pak_sk, 0);
        if (m & 2) SystemParametersInfoW(SPI_SETTOGGLEKEYS, sizeof s_pak_tk, &s_pak_tk, 0);
        if (m & 4) SystemParametersInfoW(SPI_SETFILTERKEYS, sizeof s_pak_fk, &s_pak_fk, 0);
        return;
    }
    { static int logged = 0;
      if (!logged) { logged = 1;
          fprintf(stderr, "[window] Windows accessibility shortcuts off while the game has the focus:%s%s%s (WIN_ACCESS_HOTKEYS_FIX=0: old)%c",
                  (m & 1) ? " Sticky Keys" : "", (m & 2) ? " Toggle Keys" : "", (m & 4) ? " Filter Keys" : "", 10); } }
}

/* Exit, crash and hang reports. Never blocks for long: a thread that died while
 * holding the lock must not stop the report, and putting the saved values back
 * twice is harmless. On a lock timeout an apply may be in flight: s_pak_abort is
 * raised BEFORE the restore so that apply puts the values back after its own
 * SPI_SET calls (see pak_apply_now). */
PORT_AK_C void port_access_keys_restore(void)
{
    const int got = pak_lock(1L << 20);
    if (!got) InterlockedExchange(&s_pak_abort, 1);
    pak_restore_now();
    if (got) InterlockedExchange(&s_pak_lock, 0);
}

static void pak_atexit(void) { port_access_keys_restore(); }

/* The game window gained (1) or lost (0) the focus. Cheap when nothing changed. */
PORT_AK_C void port_access_keys_focus(int focused)
{
    focused = focused != 0;
    if (s_pak_mode < 0) {
        if (!pak_lock(1L << 30)) return;
        if (s_pak_mode < 0) {
            const char* e = getenv("WIN_ACCESS_HOTKEYS_FIX");
            const int on = !(e && *e == '0');
            if (on) atexit(pak_atexit);
            s_pak_mode = on;
        }
        InterlockedExchange(&s_pak_lock, 0);
    }
    if (!s_pak_mode || focused == s_pak_in) return;
    if (!pak_lock(1L << 30)) return;
    if (focused != s_pak_in) {
        s_pak_in = focused;
        if (focused) pak_apply_now(); else pak_restore_now();
    }
    InterlockedExchange(&s_pak_lock, 0);
}

/* ExitProcess skips atexit: a TLS callback still runs at DLL_PROCESS_DETACH. */
static void NTAPI pak_tls(PVOID h, DWORD reason, PVOID r)
{
    (void)h; (void)r;
    if (reason == DLL_PROCESS_DETACH) port_access_keys_restore();
}
#pragma comment(linker, "/INCLUDE:_tls_used")
#pragma comment(linker, "/INCLUDE:port_ak_tls_cb")
#pragma const_seg(".CRT$XLF")
PORT_AK_C const PIMAGE_TLS_CALLBACK port_ak_tls_cb = pak_tls;
#pragma const_seg()
