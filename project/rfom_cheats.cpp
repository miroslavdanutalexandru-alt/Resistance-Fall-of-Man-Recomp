/* Resistance: Fall of Man PC port: optional single-player cheats (God mode,
 * Infinite ammo, Infinite grenades). All off by default; they only touch the
 * local players (the heroes the pad / mouse-look code runs for), never enemies.
 *
 *   God mode           the damage function func_0029EEC0 (object r3, damage f1)
 *                      takes health at obj+0x2D10 (float, max obj+0x2D14) down by
 *                      the damage; the hook right after the write (0x0029EF10,
 *                      tools/hooks/game.json) puts a local hero's old health back.
 *                      Every frame the hero's health is also topped up to the max
 *                      (rfom_mouselook_pre, stubs.cpp), unless it is already 0.
 *   Infinite ammo      the fire functions func_00339A40 (primary, weapon r31, clip
 *                      int16 at weapon+0x3BC) and func_00339B84 (alt fire, weapon r3,
 *                      weapon+0x3C0) subtract the shot's cost; the hooks keep the old
 *                      count when the weapon's owner (weapon+0x24) belongs to a local
 *                      hero: the owner's handle at +0xD8 is the hero's at +0x8.
 *   Infinite grenades  the inventory add func_002A6EB8 (player r3, item type r4,
 *                      delta r5; count byte at player+0x679+type): a -1 for a local
 *                      hero (a thrown grenade) becomes 0.
 *
 * The hook points are the ones from GitHub R1 #24 / #6 (the Artemis codes credited
 * to bungholio / hyper2k: health 0x0029EF08, clip 0x00339B00, alt 0x00339BF0,
 * grenades 0x002A6F10), checked against the lifted code. BCUS98107 1.00.
 *
 * Turned on by the launcher / F9 menu rows (PORT_CHEAT_GODMODE, PORT_CHEAT_AMMO,
 * PORT_CHEAT_GRENADES = 1) or, with PORT_CHEAT_KEYS=1, Ctrl+F1 (God mode) and
 * Ctrl+F2 (ammo and grenades) (rfom_pcextra.cpp). Once any has been on, trophy
 * unlocks are not recorded until the game is restarted (g_trophy_unlocks_blocked,
 * sceNpTrophy.c). A benchmark run (RFOM_BENCH) never cheats. Every change is logged.
 *
 * Also here: "Unlock all extras" (PORT_CHEAT_UNLOCK), see below. */
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include "ppu_recomp.h"
#include <windows.h>

extern "C" volatile int g_trophy_unlocks_blocked;   /* sceNpTrophy.c */

extern "C" volatile int g_rfom_cheat_god = 0;
extern "C" volatile int g_rfom_cheat_ammo = 0;
extern "C" volatile int g_rfom_cheat_gren = 0;

static int env_on(const char* n) { const char* e = getenv(n); return e && *e && strcmp(e, "0") != 0; }
/* 1 = benchmark run (RFOM_BENCH): no cheats at all */
static int cheats_blocked(void)
{
    static int why = -1;
    if (why < 0) why = env_on("RFOM_BENCH") ? 1 : 0;
    return why;
}
static void block_trophies(void)
{
    if (g_trophy_unlocks_blocked) return;
    g_trophy_unlocks_blocked = 1;
    fprintf(stderr, "[cheat] trophies are off until the game is restarted\n");
}
static void cheats_init(void);
static const char* const s_name[3] = { "god mode", "infinite ammo", "infinite grenades" };
static volatile int& cheat_flag(int which) { return which == 0 ? g_rfom_cheat_god : which == 1 ? g_rfom_cheat_ammo : g_rfom_cheat_gren; }

/* 0 = God mode, 1 = Infinite ammo, 2 = Infinite grenades; on: 1 / 0, -1 = toggle.
 * Returns the new state, or -1 in a benchmark run. Any thread. */
extern "C" int rfom_cheat_set(int which, int on)
{
    if (which < 0 || which > 2) return 0;
    cheats_init();
    if (cheats_blocked()) {
        static int told = 0;
        if (on && !told++) fprintf(stderr, "[cheat] benchmark run: cheats are off\n");
        return -1;
    }
    volatile int& v = cheat_flag(which);
    if (on < 0) on = !v;
    on = on ? 1 : 0;
    if (on) block_trophies();
    if (v != on) fprintf(stderr, "[cheat] %s %s\n", s_name[which], on ? "on" : "off");
    v = on;
    return on;
}
static void cheats_init(void)
{
    static int done = 0;
    if (done) return;
    done = 1;
    if (env_on("PORT_CHEAT_GODMODE")) rfom_cheat_set(0, 1);
    if (env_on("PORT_CHEAT_AMMO")) rfom_cheat_set(1, 1);
    if (env_on("PORT_CHEAT_GRENADES")) rfom_cheat_set(2, 1);
}

/* ---- Unlock all extras (PORT_CHEAT_UNLOCK) ----
 * The profile's skill point check (bit n of the words at profile +0x2F80, see
 * rfom_achievements.h): func_003335C8 in the front end (EBOOT), func_002B2740 in the
 * level program (game.self). While on it answers "earned" for every bit, so the
 * game sees every skill point, Superhuman unlocked (bit 64), the Black Ops and Skull
 * skins (65, 66) and every reward bought with skill point points (Extras). This is
 * the RPCS3 patch.yml "Unlock All Extras" (digant73) for the updated v1.00 EBOOT /
 * game.self (0x00362F4C / 0x002B3BA4), found here in the disc v1.00 programs the port
 * uses (PPU-cb404d48... / PPU-0cc2ddc6...): the same function, same code.
 * The bits themselves are not written. The game only sets a bit it reads as not yet
 * earned, so no new skill points are recorded while this is on.
 * Trophies are off until restart once it has been on (the port's achievements read the save, which this does not change).
 * Never in a benchmark run or with online play on (PS3_NET_ONLINE: skins show online). */
extern "C" volatile int g_rfom_unlock = 0;
static int s_unlock_init = 0;
static int unlock_blocked(void)
{
    if (cheats_blocked()) return 1;
    return env_on("PS3_NET_ONLINE") ? 2 : 0;
}
static void unlock_init(void)
{
    if (s_unlock_init) return;
    s_unlock_init = 1;
    if (!env_on("PORT_CHEAT_UNLOCK")) return;
    if (const int why = unlock_blocked()) {
        fprintf(stderr, "[unlock] %s: unlock all extras is off\n", why == 1 ? "benchmark run" : "online (PS3_NET_ONLINE)");
        return;
    }
    g_rfom_unlock = 1;
    block_trophies();
    fprintf(stderr, "[unlock] all extras unlocked (PORT_CHEAT_UNLOCK)\n");
}
/* on: 1 / 0. Returns the new state, -1 in a benchmark run, -2 with online on (F9 row). */
extern "C" int rfom_unlock_set(int on)
{
    unlock_init();
    if (const int why = unlock_blocked()) return -why;
    on = on ? 1 : 0;
    if (on) block_trophies();
    if (g_rfom_unlock != on) fprintf(stderr, "[unlock] all extras %s\n", on ? "unlocked" : "back to the save's own");
    g_rfom_unlock = on;
    _putenv_s("PORT_CHEAT_UNLOCK", on ? "1" : "");   /* the other program (front end / levels) starts with it */
    return on;
}
/* skill point check hook (tools/hooks/eboot.json, game.json): 1 = report the bit earned */
extern "C" int rfom_unlock_skill(void)
{
    if (!s_unlock_init) unlock_init();
    if (!g_rfom_unlock) return 0;
    static int told = 0;
    if (!told) { told = 1; fprintf(stderr, "[unlock] skill points, Superhuman and skins report unlocked\n"); }
    return 1;
}

/* The local heroes: rfom_mouselook_pre runs once a frame for each (split screen:
 * both). An object counts as local while it was seen in the last 5 s. Main thread. */
static struct { uint32_t ea; ULONGLONG at; } s_local[4];
static int is_local(uint32_t obj)
{
    if (!obj) return 0;
    const ULONGLONG now = GetTickCount64();
    for (auto& l : s_local) if (l.ea == obj && now - l.at < 5000) return 1;
    return 0;
}
static float rdf(uint32_t ea) { const uint32_t u = vm_read32(ea); float f; memcpy(&f, &u, 4); return f; }
static void wrf(uint32_t ea, float f) { uint32_t u; memcpy(&u, &f, 4); vm_write32(ea, u); }

/* stubs.cpp rfom_mouselook_pre: every frame, per local hero */
extern "C" void rfom_cheats_player(uint32_t player)
{
    if (!player) return;
    cheats_init();
    const ULONGLONG now = GetTickCount64();
    int k = -1, old = 0;
    for (int i = 0; i < 4; i++) {
        if (s_local[i].ea == player) { k = i; break; }
        if (s_local[i].at < s_local[old].at) old = i;
    }
    if (k < 0) {
        k = old; s_local[k].ea = player;
        if (g_rfom_cheat_god || g_rfom_cheat_ammo || g_rfom_cheat_gren)
            fprintf(stderr, "[cheat] local hero 0x%08X\n", player);
    }
    s_local[k].at = now;
    if (g_rfom_cheat_god) {
        const float h = rdf(player + 0x2D10), mx = rdf(player + 0x2D14);
        if (h > 0.0f && mx > 0.0f && mx < 100000.0f && h < mx) wrf(player + 0x2D10, mx);
    }
}
/* hook in func_0029EEC0 at 0x0029EF10: the damage has been written; old = the health before */
extern "C" void rfom_cheat_hurt(uint32_t obj, double old)
{
    if (!g_rfom_cheat_god || !is_local(obj)) return;
    const float cur = rdf(obj + 0x2D10);
    if (cur < (float)old) {
        wrf(obj + 0x2D10, (float)old);
        static int n = 0;
        if (n++ < 5) fprintf(stderr, "[cheat] god mode: hero 0x%08X kept %.1f (hit to %.1f)\n", obj, old, (double)cur);
    }
}
/* The weapon's owner (weapon+0x24) is not the hero object itself: it holds the hero's
 * 64-bit handle at +0xD8, which func_00293ED4 resolves (func_0014CCB0: the object found
 * is the one whose +0x8 equals that handle). So the owner is local when a local hero's
 * +0x8 matches its +0xD8. Returns the hero, 0 = not a local hero's weapon. */
static uint32_t weapon_hero(uint32_t owner)
{
    if (!owner) return 0;
    if (is_local(owner)) return owner;
    const uint64_t h = vm_read64(owner + 0xD8);
    if (!h) return 0;
    const ULONGLONG now = GetTickCount64();
    for (auto& l : s_local)
        if (l.ea && now - l.at < 5000 && vm_read64(l.ea + 0x8) == h) return l.ea;
    return 0;
}
/* hooks in func_00339A40 (0x00339B00) / func_00339B84 (0x00339BF0): 1 = keep the clip */
extern "C" int rfom_cheat_ammo(uint32_t weapon)
{
    if (!g_rfom_cheat_ammo || !weapon) return 0;
    const uint32_t owner = vm_read32(weapon + 0x24), hero = weapon_hero(owner);
    if (!hero) return 0;
    static int n = 0;
    if (!n++) fprintf(stderr, "[cheat] infinite ammo: weapon 0x%08X (owner 0x%08X, hero 0x%08X)\n", weapon, owner, hero);
    return 1;
}
/* hook in func_002A6EB8 before the add (0x002A6EF8): 1 = drop this -1 */
extern "C" int rfom_cheat_item(uint32_t player, uint32_t type, int32_t delta)
{
    if (!g_rfom_cheat_gren || delta != -1 || !is_local(player)) return 0;
    static int n = 0;
    if (n++ < 5) fprintf(stderr, "[cheat] infinite grenades: hero 0x%08X item %u kept\n", player, type);
    return 1;
}
