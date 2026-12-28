// launcher_extra_r1.inc -- PC extras for the launcher (included by launcher.cpp):
//   * the options behind the game's "More PC Options" menu (rfom_pcextra.cpp): both write the same
//     settings.ini keys and settings.bat variables,
//   * controller button layout (PAD_MAP_*, PAD_SOUTHPAW; libs/input/cellPad.c XInput hook),
//   * the "Saves & tools" page: save list, back up / restore / open, automatic backup before Play
//     (keeps the newest N), import from RPCS3, the mods list (mods\order.txt) and the built-in benchmark
//     (RFOM_BENCH=1).
// Extra settings are appended to g_set after launcher_dist.inc's "updates" (so S_UPDATES stays S_COUNT);
// lx_write_bat() adds their settings.bat lines.
// Needs from launcher.cpp: g_set, Setting, Choice, path_of, toast, add, deco, SF, layout_setting_row, g_hw, g_dir.

static void play();
static std::string saves_folder(bool* exists);
#include "../ps3recomp/include/ps3emu/port_pc_extras.h"   // RPCS3 import (PARAM.SFO, title IDs)
#pragma comment(lib, "uuid.lib")                           // CLSID_FileOpenDialog (folder picker)
#define LX_TITLE_IDS "BCUS98107", "BCES00001", "BCJS30003", "BCAS20003", "BCKS10004", "BCAS20037", "BCJS70001", \
                     "BCJS70010", "BCKS10038", "NPEA00430"   // every disc / region of Fall of Man; first = fallback

struct LxOpt { int si; const char* env; int page; };     // page: where the option was first added (0 Display, 1 Graphics,
                                                         // 2 Controls, 3 shader cache, 4 upscaling, 5 audio, 6 gameplay,
                                                         // 7 mouse); the pages it is shown on come from launcher_cats.inc
static std::vector<LxOpt> g_lx;
static void lx_add(int page, const char* key, const char* title, const char* help, const char* env,
                   std::vector<Choice> ch, int def = 0)
{
    g_set.push_back({ key, title, help, std::move(ch), def, def });
    g_lx.push_back({ (int)g_set.size() - 1, env, page });
}

// A launcher started from a build subfolder (build_feat\Launcher.exe) works on the port folder above it and
// starts the programs next to it: run.bat uses RFOM_BUILD_DIR instead of build\.
static void lx_init_dirs()
{
    if (GetFileAttributesA(path_of("run.bat").c_str()) != INVALID_FILE_ATTRIBUTES) return;
    std::string here = g_dir, up = here.substr(0, here.find_last_of('\\'));
    if (up.empty() || GetFileAttributesA((up + "\\run.bat").c_str()) == INVALID_FILE_ATTRIBUTES) return;
    if (GetFileAttributesA((here + "\\ResistanceFoM.exe").c_str()) != INVALID_FILE_ATTRIBUTES)
        SetEnvironmentVariableA("RFOM_BUILD_DIR", here.c_str());
    snprintf(g_dir, MAX_PATH, "%s", up.c_str());
}

static void lx_register()
{
    const std::vector<Choice> on_def = { {"On", ""}, {"Off", "0"} };
    // "WINDOW, HDR AND EXTRAS" options
    lx_add(0, "resizable", "Resizable window",
           "Windowed mode: drag the window edges (or maximize) to resize it; the picture follows the new size.",
           "RSX_RESIZABLE", on_def);
    lx_add(0, "altenter", "Alt+Enter",
           "Alt+Enter switches between windowed and borderless fullscreen in game.", "RSX_ALT_ENTER", on_def);
    // rsx_d3d12_backend.c wndproc: WM_SYSCOMMAND SC_KEYMENU swallowed in the game window (WIN_ALT_MENU_FIX)
    lx_add(0, "altmenu", "Alt key does not open the window menu",
           "On: tapping Alt (it can be bound to a game action) or Alt+Space no longer opens the hidden window menu, "
           "which froze the window until the next key and swallowed that key. Alt+F4 and Alt+Enter still work. "
           "Off: Windows default (old).", "WIN_ALT_MENU_FIX", on_def);
    // port_access_keys.h (rsx_d3d12_backend.c WM_ACTIVATEAPP): Windows accessibility shortcuts paused while focused
    lx_add(0, "accesskeys", "No Sticky Keys pop-up",
           "On: while the game has the focus, pressing Shift five times or holding Shift for 8 seconds no longer opens the Windows "
           "Sticky Keys / Filter Keys question that takes the focus away (the same for holding Num Lock: Toggle Keys). Only the "
           "shortcuts of features that are off are paused; a feature you use is left alone, and everything is put back when the "
           "game loses the focus or closes. Off: Windows default (old).", "WIN_ACCESS_HOTKEYS_FIX", on_def);
    // stubs.cpp rfom_gun_fov_adjust: the first-person weapon camera's FOV (game 50)
    lx_add(1, "gunfov", "Weapon field of view",
           "How wide the gun in your hands is drawn, in degrees. Higher draws it smaller and further away, which suits "
           "a wide Field of view; aiming keeps its zoom. 50 is the PS3. Also in game: F9 > PC Options.",
           "RFOM_GUN_FOV", { {"50  (PS3)", ""}, {"55", "55"}, {"60", "60"}, {"65", "65"}, {"70", "70"}, {"75", "75"}, {"80", "80"} });
    lx_add(0, "skipintro", "Skip intro movies",
           "Skips the opening intro movie if the game plays one when it starts (the same as pressing Start through it). "
           "The game has no logo videos to skip.", "RFOM_SKIP_INTRO", on_def);
    lx_add(0, "cutscene_skip", "Hold to skip movies",
           "Hold Space / Enter / A / Menu for a second to skip a story movie (the game's own skip).",
           "RFOM_CUTSCENE_SKIP", on_def);
    lx_add(0, "cutscene_skip_all", "Skip unwatched movies",
           "Hold to skip movies also skips a story movie you have not watched yet (the game itself only lets you "
           "skip movies you have seen). Needs Hold to skip movies on.", "RFOM_CUTSCENE_SKIP_ALL", on_def);
    // rfom_pcextra.cpp: the "Hold Space / A to skip" notification when a movie starts (skipping is cutscene_skip)
    lx_add(0, "skiphint", "Show cutscene skip hint",
           "A short \"Hold Space / A to skip\" notification in the corner when a movie            starts. Auto (default): "
                      "shown when Skip unwatched movies is on, since every story movie can then be skipped. "
                      "Holding the button skips either way (Hold to skip movies).",
                      "PORT_SKIP_HINT", { {"Auto", ""}, {"On", "1"}, {"Off", "0"} });
    // rfom_trophies.cpp
    lx_add(0, "trophytoast", "Achievement notifications",
           "A notification in the corner of the game window when you earn an achievement (unofficial trophy), "
           "checked from your profile save every few seconds. Off hides it; achievements are still recorded (see "
           "the Achievements page).",
           "RFOM_TROPHY_TOAST", on_def);
    lx_add(0, "trophystyle", "Achievement pop-up style",
           "PS3: a PS3 trophy-style pop-up at the top corner (\"You have earned an achievement.\", a cup in the "
           "grade's colour and the name) that slides in for about 6 seconds. Classic: the port's older notification "
           "with the grade badge and the description.",
           "PORT_TROPHY_STYLE", { {"PS3", ""}, {"Classic", "old"} });
    lx_add(0, "hdr", "HDR output",
           "Experimental. Needs Windows HDR on (Settings > Display > Use HDR). Draws the final image into an HDR10 (PQ) "
           "or scRGB swap chain: the game's SDR picture stays at the paper-white brightness below and only highlights "
           "are expanded towards the peak. Auto turns HDR on only when Windows HDR is on for the game's display. Falls "
           "back to SDR otherwise. Screenshots are saved as normal SDR PNGs. Pros: brighter highlights and deeper "
           "contrast. Cons: needs a real HDR display; wrong brightness settings look washed out or clip highlights.",
           "RFOM_HDR", { {"Off", ""}, {"Auto", "auto"}, {"On  (HDR10)", "1"}, {"On  (scRGB)", "scrgb"} });
    lx_add(0, "hdr_paper", "HDR paper white",
           "How bright the HUD, menus and the game's normal image are in HDR, in nits (203 is the HDR reference white). "
           "Lower for a dark room, higher for a bright one.", "RFOM_HDR_PAPER",
           { {"203 nits", ""}, {"100 nits", "100"}, {"160 nits", "160"}, {"250 nits", "250"}, {"300 nits", "300"},
             {"400 nits", "400"} });
    lx_add(0, "hdr_peak", "HDR peak brightness",
           "How bright the brightest highlights get, in nits (also sent to the display as HDR metadata). Display = the "
           "peak Windows reports for the monitor. Set it equal to paper white to turn highlight expansion off.",
           "RFOM_HDR_PEAK",
           { {"Display", ""}, {"400 nits", "400"}, {"600 nits", "600"}, {"800 nits", "800"}, {"1000 nits", "1000"},
             {"1500 nits", "1500"}, {"2000 nits", "2000"} });
    lx_add(0, "hdr_sat", "HDR saturation",
           "Colour saturation of the HDR picture (1.0 = as the game).", "RFOM_HDR_SAT",
           { {"1.0", ""}, {"0.9", "0.9"}, {"1.1", "1.1"}, {"1.2", "1.2"} });
    lx_add(0, "reflex", "NVIDIA Reflex / low latency",
           "Cuts input lag when the GPU is the limit. On an NVIDIA GPU this is NVIDIA Reflex Low Latency (On + Boost "
           "also keeps the GPU clocks up); on other GPUs it keeps at most one frame queued (a waitable swap chain). "
           "It is not a frame limiter - the Frame rate setting still decides the cap.", "RFOM_REFLEX",
           { {"Off", ""}, {"On", "1"}, {"On + Boost", "2"} });
    lx_add(0, "latency", "Latency reduction",
           "Which low-latency technology to use. NVIDIA Reflex needs a GeForce GPU; AMD Anti-Lag 2 needs a Radeon RX 5000 or newer "
           "with a recent driver. Auto picks Reflex on NVIDIA and Anti-Lag 2 on AMD. Default leaves it to the row above. "
           "Not used while frame generation is on (that has its own). Experimental.", "PORT_LATENCY",
           { {"Default  (Low latency row)", ""}, {"Off", "off"}, {"NVIDIA Reflex", "reflex"}, {"AMD Anti-Lag 2", "antilag"}, {"Auto", "auto"} });
    // rsx_fsr.inc fsr_merge: remaster motion blur along the upscaler's motion vectors (before the HUD)
    lx_add(0, "mblur", "Motion blur (remaster)",
           "PC remaster option, Off = the PS3 look. Blurs moving parts of the picture along their motion, before the "
           "HUD is drawn (the HUD, weapon and arms stay sharp). Needs Anti-aliasing / upscaling set to FSR 3.1, DLSS or "
           "XeSS (it uses their motion data); with anything else it does nothing. Strength is how much of one frame's "
           "motion is blurred.",
           "PORT_MBLUR", { {"Off  (PS3 original)", ""}, {"Low  (25%)", "25"}, {"Medium  (50%)", "50"},
                           {"High  (75%)", "75"}, {"Full  (100%)", "100"} });
    lx_add(0, "hudfix", "Ultrawide HUD",
           "With an ultrawide Aspect ratio the picture is stretched from 16:9. Centred keeps the HUD and menus (ammo, "
           "health, text) undistorted in a centred 16:9 area, while full-screen fades, damage tints and the scope's "
           "surround still cover the whole screen. Markers attached to the world can sit off their targets; "
           "Stretched stretches the HUD with the picture.", "RSX_HUD_FIX",
           { {"Centred 16:9", ""}, {"Stretched", "0"} });
    lx_add(0, "photo", "Photo mode  (F7)",
           "F7 in game pauses, hides the port's overlays and lets you take clean F12 screenshots. Free camera below "
           "makes it a fly-around camera.", "RFOM_PHOTO", on_def);
    lx_add(0, "freecam", "Photo mode free camera",
           "Photo mode (F7) freezes the world and lets you fly the camera: WASD move, Q / E down / up, right mouse "
           "or arrow keys look, Shift faster, Ctrl slower. F7 again returns to the player.", "RFOM_FREECAM",
           { {"Off", ""}, {"On", "1"} });
    lx_add(0, "discord", "Discord Rich Presence",
           "Shows \"Playing Resistance: Fall of Man\" in your Discord status. Needs the Discord app running and an "
           "application id in discord_appid.txt (or the RFOM_DISCORD_APPID variable); does nothing otherwise.",
           "RFOM_DISCORD", { {"Off", ""}, {"On", "1"} });
    lx_add(0, "savebackup", "Back up saves before playing",
           "Play copies your saved games to save_backups (next to the saves) first, only when they changed, keeping "
           "the newest ones. See the Saves & tools page.", "RFOM_SAVE_BACKUP",
           { {"On  (keep 10)", ""}, {"On  (keep 5)", "5"}, {"On  (keep 30)", "30"}, {"Off", "0"} });
    // hybrid CPUs (port_cpu_sets.h): Advanced > CPU THREADS
    lx_add(0, "pcores", "Prefer P-cores",
           "Intel 12th gen and newer (P-cores + E-cores): the game's main, SPU, RSX and audio threads prefer the fast "
           "P-cores and are never power-throttled; other threads use any core. Does nothing on CPUs without E-cores "
           "(AMD, older Intel). Off leaves every thread to Windows.",
           "PORT_CPU_PCORES", { {"Auto  (hybrid CPUs only)", ""}, {"Off", "0"} });
    lx_add(0, "threadprio", "Raise game thread priority",
           "Runs the main and RSX threads at above-normal priority, so background programs interrupt them less. "
           "Can make other programs sluggish on CPUs with 4 cores or fewer. Off is the Windows default.",
           "PORT_THREAD_PRIORITY", { {"Off", ""}, {"On", "1"} });
    lx_add(0, "overlay_pos", "Overlay corner",
           "Which corner of the game window the F3 performance overlay sits in. Notifications (screenshot saved, "
           "movie skip hint) appear in the opposite top corner. Both are drawn into the game's own image, so they "
           "show in every display mode and in recordings, but never in F12 screenshots.", "RFOM_OVERLAY_POS",
           { {"Top left", ""}, {"Top right", "tr"}, {"Bottom left", "bl"}, {"Bottom right", "br"} });
    lx_add(0, "seamless", "Seamless level loads",
           "The game swaps to another program at some level loads; On holds a black cover over the window meanwhile, "
           "so the game window does not close and reopen. Pros: no flashing window or desktop between levels. "
           "Cons: none known; Off is the old behaviour if the window ever stays black.",
           "RFOM_SEAMLESS", { {"On", ""}, {"Off", "0"} });
    // "AUDIO" options (stubs.cpp rfom_speakers, cellAudio.c audio_buffer_ms)
    lx_add(5, "speakers", "Speaker layout",
           "The channel layout the game mixes for. Auto is 7.1 when Audio output is 7.1, 5.1 when it is 5.1, "
           "and the game's own stereo mix on stereo (as a PS3 on a stereo TV). "
           "Pros of 5.1 / 7.1: proper surround on a surround system. Cons: on plain stereo, 5.1 / 7.1 is quieter "
           "and sounds from the centre and behind get lost.", "RFOM_SPEAKERS",
           { {"Auto", ""}, {"7.1 surround", "8"}, {"Stereo", "2"}, {"5.1 surround", "6"} });
    lx_add(5, "audio_channels", "Audio output",
           "The channels the port sends to Windows. Auto follows the default playback device's speaker setup "
           "(Windows Sound settings > your device > Speaker setup / Configure): 5.1 or 7.1 there gives every "
           "surround speaker its own channel; stereo devices get the surround mix folded down as before. "
           "Force 5.1 / 7.1 if Windows reports fewer channels than your receiver has; Windows down-mixes "
           "a forced layout on a device that has fewer.", "PORT_AUDIO_CHANNELS",
           { {"Auto", ""}, {"Stereo", "2"}, {"5.1", "6"}, {"7.1", "8"} });
    lx_add(5, "audio_buffer", "Audio buffer",
           "How much sound is buffered ahead. Auto is 100 ms (150 ms on CPUs with fewer than 12 threads). "
           "Pros of a larger buffer: no crackles or stretching when the CPU is busy. Cons: sound lags the picture a "
           "little more. Smaller: tighter sound, but may crackle on a busy CPU.", "PORT_AUDIO_BUFFER_MS",
           { {"Auto", ""}, {"80 ms", "80"}, {"100 ms", "100"}, {"150 ms", "150"}, {"200 ms", "200"} });
    lx_add(5, "spatial", "Headphone 3D audio",
           "Remaster option, off by default. Sends the game's 7.1 mix to Windows Spatial Sound (eight static bed "
           "channels), so Windows Sonic for Headphones, Dolby Atmos or DTS Headphone:X turn it into 3D sound on "
           "headphones. Turn a spatial format on first: Windows Sound settings > your headphones > Spatial "
           "sound. Without one the port logs it and plays the normal output. Off = the normal stereo/surround "
           "output.", "PORT_SPATIAL_AUDIO", { {"Off", ""}, {"On", "1"} });
    lx_add(5, "fullrange", "Full dynamic range",
           "Remaster option, off by default. The games have no compressor of their own; the port's safety "
           "limiter pulls the volume down whenever the mix would clip and lets it come back over about 0.3 s, so "
           "big explosions pump. On gives the whole mix 6 dB of headroom first, so loud and quiet parts keep "
           "their original distance and the limiter only catches rare peaks. Sound is quieter overall: turn "
           "Windows or your amplifier up to match.", "PORT_AUDIO_FULL_RANGE", { {"Off", ""}, {"On", "1"} });
    lx_add(5, "hfcut", "Soften high sounds",
           "Accessibility, off by default. Softens high sounds (hiss, whistles, glass, gunfire crack) for tinnitus or "
           "sensitive hearing: everything above the chosen pitch fades out gradually. Applies at the next start.", "PORT_AUDIO_HFCUT", { {"Off", ""}, {"Gentle (8 kHz)", "8000"}, {"Strong (5 kHz)", "5000"} });
    // "GAMEPLAY" options (stubs.cpp)
    lx_add(0, "gamma", "Brightness",
           "Picture gamma on the final image: lower is brighter, higher is darker (1.0 = as the game). SDR only; in HDR "
           "use HDR paper white. Also in game: F9 (changes at once).", "PS3_DISPLAY_GAMMA",
           { {"1.0  (as the game)", ""}, {"0.8  (brighter)", "0.8"}, {"0.9  (brighter)", "0.9"}, {"1.1  (darker)", "1.1"},
             {"1.2  (darker)", "1.2"} });
    lx_add(0, "lut", "Colour grading (LUT)",
           "Remaster option. Off (default) = the PS3 look. Grades the final picture with a 3D colour LUT from the "
           "luts folder (.cube files from Resolve, Photoshop, OBS packs...): original.cube is an identity LUT (the "
           "original look, the template to make your own), custom.cube is yours. Applied before Brightness, the "
           "colour-blind filter and HDR; the HUD is graded too. No cost when Off.", "RFOM_LUT",
           { {"Off  (PS3 look)", ""}, {"Original (identity)", "original"}, {"Custom (luts\\custom.cube)", "custom"} });
    lx_add(0, "lutmix", "Colour grading strength",
           "How much of the LUT is used: 100% = the LUT as made, lower blends it with the original picture. Only "
           "with Colour grading on.", "RFOM_LUT_MIX",
           { {"100%", ""}, {"75%", "75"}, {"50%", "50"}, {"25%", "25"} });
    lx_add(6, "language", "Game language",
           "The language the game is told the console uses: its text and speech, for the languages your copy of the "
           "game has (others fall back to English). Windows language = the language of Windows. Also in game: F9 "
           "(takes effect at the next start).", "PS3_LANG",
           { {"Windows language", ""}, {"English", "en"}, {"English (UK)", "en-gb"}, {"French", "fr"}, {"German", "de"},
             {"Italian", "it"}, {"Spanish", "es"}, {"Dutch", "nl"}, {"Portuguese", "pt"}, {"Russian", "ru"},
             {"Polish", "pl"}, {"Finnish", "fi"}, {"Swedish", "sv"}, {"Danish", "da"}, {"Norwegian", "no"},
             {"Japanese", "ja"}, {"Korean", "ko"} });
    lx_add(6, "gore", "Blood and gore",
           "Full keeps the game's full-gore setting (blood), whatever region the console settings say. Console "
           "region leaves it to the game, which may pick reduced gore.", "RFOM_GORE",
           { {"Full", ""}, {"As the console region", "0"} });
    lx_add(6, "dyndiff", "Adaptive difficulty",
           "The PS3 game quietly makes enemies a little less deadly the longer you are stuck in a section and the "
           "more you die there. Pros of On: the original experience, hard spots ease up. Cons: the difficulty you "
           "picked is not what you get; Off keeps it fixed.", "RFOM_DYNDIFF",
           { {"On  (PS3 original)", ""}, {"Off  (fixed difficulty)", "0"} });
    // rfom_cheats.cpp: optional single-player cheats (also F9 rows; never in a benchmark run)
    lx_add(6, "cheat_god", "God mode",
           "Single-player cheat: your health stays full and enemy hits do no damage. Only you (and the other local "
           "split-screen player); enemies are not affected. Trophies are off until the game is restarted.",
           "PORT_CHEAT_GODMODE", { {"Off", ""}, {"On", "1"} });
    lx_add(6, "cheat_ammo", "Infinite ammo",
           "Single-player cheat: your weapons' magazines never run down. Trophies are off until the game is restarted.",
           "PORT_CHEAT_AMMO", { {"Off", ""}, {"On", "1"} });
    lx_add(6, "cheat_grenades", "Infinite grenades",
           "Single-player cheat: throwing a grenade does not use it up. Trophies are off until the game is restarted.",
           "PORT_CHEAT_GRENADES", { {"Off", ""}, {"On", "1"} });
    lx_add(6, "cheat_keys", "Cheat hotkeys",
           "In the game, Ctrl+F1 toggles God mode and Ctrl+F2 Infinite ammo and grenades. Off: only this page and "
           "the F9 menu change them.",
           "PORT_CHEAT_KEYS", { {"Off", ""}, {"On", "1"} });
    lx_add(6, "cheat_unlock", "Unlock all extras",
           "Every skill point counts as earned, so Superhuman difficulty, the extra skins and every "
           "Extras reward are open (the RPCS3 \"Unlock All Extras\" patch). The skill points are not written to your "
           "save, but new ones are not recorded while this is on, and anything the game saves while it is on (for "
           "example a Superhuman run) stays in that save. Not online or in a benchmark run. Trophies are off until "
           "the game is restarted.",
           "PORT_CHEAT_UNLOCK", { {"Off", ""}, {"On", "1"} });
    // Advanced > TESTING (NEW FIXES) / TESTING (LOGS): the not-yet-tested fixes, each with an explicit value so a
    // test .bat run earlier cannot leave an old value behind (settings.bat runs after it)
    lx_add(6, "t_surfindex", "Faster render-target lookups",
           "Performance fix. The renderer finds its render targets through a small index instead of checking all 256 "
           "slots several times per draw; less work in effect-heavy scenes, same picture. Off: the old full search. "
           "On + self-check also runs the old search and writes any difference to logs\\run.log (slower; testing only).",
           "RSX_SURF_INDEX", { {"On", "1"}, {"Off", "0"}, {"On + self-check (log)", "2"} });
    lx_add(6, "t_spinrelax", "Gentler waits for the SPUs",
           "Performance fix. While the main game thread waits for an SPU job it pauses the CPU briefly on each check "
           "instead of spinning flat out, leaving room for the threads that do the work. Off: the old flat-out wait.",
           "PORT_SPIN_RELAX", { {"On", "4"}, {"Off", "0"} });
    lx_add(6, "t_keepawake", "Keep the PC awake while playing",
           "Windows is told the game is in use, so the PC does not go to sleep and the screen does not turn off during cutscenes or while playing with a controller only. Cleared when the game closes. Off: Windows' own sleep and screen timers apply while the game runs.",
           "PORT_KEEP_AWAKE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_shadowtaps", "Shadow flicker fix",
           "Shadow edges read only inside their own shadow map, with the game's own edge rule. Fixes shadows that "
           "flickered or flashed at their edges from frame to frame. Off: the old behaviour (flicker can come back).",
           "RFOM_SHADOW_TAPS", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_fpfinite", "Bad-pixel guard (NaN)",
           "Every game shader replaces a broken (NaN) output with 0. The check now tests the value's bits, so the graphics "
           "driver can no longer remove it; the result is the same as before, and infinite values are left alone as on "
           "the PS3. All shaders compile once more after the "
           "update. Off: the old check.",
           "RSX_FP_FINITE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_fsrexp", "FSR: fixed exposure (sky ghosting fix)",
           "AMD FSR gets the picture's brightness as it is (exposure 1), like DLSS and the Resistance 2 / 3 ports. "
           "Before, FSR's automatic exposure re-weighted its history as a bright sky changed from frame to frame, "
           "which can leave ghosts on the sky. Only affects FSR. Off: the old automatic exposure.",
           "RSX_FSR_AUTOEXP", { {"On", "0"}, {"Off", "1"} });
    lx_add(6, "t_camfilldecay", "DLSS/FSR: sky keeps turning when the camera is lost",
           "When the port cannot work out the camera for a few frames in a row, the sky and other uncovered pixels "
           "used to get no motion at all after 3 frames, so a turning camera could smear the sky in the upscaler. "
           "Now they keep the last camera motion and let it fade out over 4 frames. Upscaler only; frame generation is unchanged. "
           "Off: no motion after the 3 held frames.",
           "RFOM_CAM_FILL_DECAY", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_cathassist", "Cathedral wave safety net (softlock)",
           "Softlock safety net, not a PS3 fix: in Grimsby Cathedral the Steelheads only break through the boards "
           "once nearly all Leapers are dead. A Leaper stuck for over 20 s out of reach (over 25 m away, or up in the rafters) and out of view "
           "now counts as dead for that wave, so the game can go on. Nothing else changes. Off: the original rule.",
           "RFOM_CATHEDRAL_ASSIST", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_creamprobe", "Cream screen self-check (#46)",
           "Diagnostic only, changes nothing on screen: if the 3D view stays one flat cream / white colour for 2 s, "
           "one [cream-probe] report is written to logs\\run.log to find the cause. Nothing is logged otherwise. "
           "Off: no check.",
           "R1_CREAM_PROBE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_airate30", "Enemy AI thinks at the PS3 pace",
           "PS3 accuracy: enemies take turns to re-plan (paths, targets, what they can see) on a 16-frame rota counted at "
           "30 fps on the PS3, so each one re-plans about twice a second. At 60 fps the rota ran twice as fast. Now it counts "
           "the game clock's 30 fps steps, so every enemy keeps the PS3 pace at any frame rate. At 30 fps nothing changes. "
           "Off: the old frame count.",
           "RFOM_AI_RATE30", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_mmthread", "Motion matching on its own thread",
           "Speed (on by default; level 50 with DLSS about +7-10%): the per-draw motion matching for DLSS / FSR / frame generation "
           "(about 5 ms a frame in busy scenes) runs on its own thread while the game's draws are still being recorded, "
           "instead of on the command walker the game waits on. Motion vectors can differ very slightly. "
           "Only matters with an upscaler or frame generation on. Off: matched on the command walker as before.",
           "R1_MM_THREAD", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_vtxreuse2", "Reuse unchanged vertex data",   // key renamed when the default became On (old saved Off ignored)
           "Speed (on by default; level20 +7%): large vertex ranges the game has not rewritten (checked exactly with the memory write watch) "
           "are copied to the GPU once and reused in later frames instead of being copied every frame. Uses 64 MB "
           "more GPU-visible memory. Off: copied every frame as before.",
           "R1_VTX_REUSE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_dispscanrev", "Faster end-of-frame display check",
           "Speed: on every flip the renderer asks whether the frame drew to the screen yet. It looked through the "
           "~3000 scene draws first; it now starts from the last draw, where the HUD and composite are. Same answer. "
           "Off: the old forward search.",
           "RSX_DISP_SCAN_REV", { {"On", ""}, {"Off", "0"} });
    lx_add(6, "t_rtblit2", "Auger see-through shimmer (GPU screen copy)",
           "The Auger's through-wall shimmer bends a copy of the screen. That copy is now made on the GPU from the "
           "picture just drawn, as on the PS3, so the shimmer draws instead of being left out. Only plain 32-bit "
           "colour copies are handled, and the copy is dropped as soon as something is drawn over that memory again. "
           "Off: the shimmer is left out, as before.",
           "R1_RT_BLIT", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_rtblitsafe", "Steady GPU screen copy (stops flicker)",
           "With the GPU screen copy on, the whole screen could flicker: each frame it was decided anew, while the next "
           "frame was already being prepared, whether to use the GPU copy or the old memory, and that memory had not "
           "been written. Now the old copy is still made as well, and the decision only looks at writes from this frame. "
           "Only matters with the Auger see-through shimmer On. Off: the flickering behaviour.",
           "R1_RT_BLIT_SAFE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_rtvtxskip", "Water stray-triangle fix (experimental)",
           "Skips draws that would read geometry the PS3 GPU had rendered but the PC never copied back; these cause the "
           "stray triangles on far-off water. Experimental: if it is the cause, the triangles vanish, but a real object "
           "could go missing too. Off (default): drawn as before.",
           "RFOM_RTVTX_SKIP", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_hudedges", "Ultrawide HUD: full-screen layers",
           "With Ultrawide HUD = Centred 16:9: fades, the damage tint, the scope surround and letterbox bars still "
           "cover the whole wide screen. Off: every HUD piece is squeezed into the centre (the old experiment; edges "
           "of those layers stop short).",
           "RFOM_HUD_EDGES", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_evqdestroy", "Safer event queues (engine fix)",
           "Engine fix from upstream ps3recomp: event queues are closed safely while other threads still wait on "
           "them, against rare hangs or crashes at level changes and loading. Off: the old immediate close.",
           "PS3_EVQ_DESTROY_LEGACY", { {"On", "0"}, {"Off", "1"} });
    lx_add(6, "t_locksleep", "SPU lock waits sleep (engine fix)",
           "Engine fix from upstream ps3recomp: a thread that waits longer than about 1 ms for an SPU memory lock "
           "sleeps instead of spinning, so the thread holding the lock gets a CPU core. Off: always spin.",
           "SPU_LOCKLINE_SLEEP", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_sigpoll", "Missed SPU wake-up recovery (engine fix)",
           "Engine fix from upstream ps3recomp: an SPU task whose wake-up signal was missed checks again after 2 ms "
           "instead of 1 second, against short freezes. Off: the old 1 second.",
           "PS3RECOMP_SPU_SIGNAL_POLL_MS", { {"On  (2 ms)", "2"}, {"Off  (1 s)", "1000"} });
    lx_add(6, "t_lwmutex", "Faster game locks (engine fix)",
           "Engine fix from upstream ps3recomp (#577, #822): the small locks the game takes many times a frame no longer "
           "call into Windows when no other thread holds them, and a freed lock goes to the thread that has waited "
           "longest. Off: the old Windows semaphore for every lock.",
           "PS3_LWMUTEX_ATOMIC", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_wccopycb", "Faster per-draw constant writes",
           "Performance fix. The per-draw shader constants are copied to the GPU with the same fast streaming copy as "
           "the vertex data. Same bytes, same picture. Off: the old copy.",
           "RSX_NATIVE_WCCOPY_CB", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_scriptwalk", "Scripted walk fix (mouse)",
           "When the game walks Hale for you (level openings, after cutscenes) the mouse no longer turns him, and the "
           "mouse direction auto-detect no longer flips the mouse axes at level starts. Controllers are unchanged. "
           "Off: as before.",
           "RFOM_SCRIPT_WALK_FIX", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_scriptturn", "Scripted walk fix (turns)",
           "Level-opening walks (worst in Bracknell) no longer steer Hale into walls: the recording expects aim assist on, "
           "which also sets how fast Hale turns, so it is held on while the recording plays and put back afterwards. "
           "Off: as before.",
           "RFOM_SCRIPT_TURN_FIX", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_aimassistrestore", "Aim assist comes back",
           "Aim assist turns back on with a controller (or with Aim assist set to On). Before, the keyboard & mouse "
           "\"off\" could end up in the save and then stayed off for good. Off: as before.",
           "RFOM_AIM_ASSIST_RESTORE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_kbmdrivefix", "Jeep keyboard fix",
           "Lynx driver seat with the keyboard: W = gas, S = brake / reverse, A / D steer (Space and C still work: "
           "they are the game's own gas and brake buttons). With crouch set to toggle, reverse can't stick. On foot, "
           "turrets, gunner seats and controllers are unchanged. Off: the old mapping (W pressed R2, which is not gas).",
           "RFOM_KBM_DRIVE_FIX", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_dualpistolrmb", "Reapers: right mouse = left gun",
           "While you hold the Reapers (the two pistols), left click fires the right gun and right click fires the "
           "left gun (right click does what the middle button is set to in controls.txt, alternate fire by default; "
           "the middle button still works too). Every other weapon keeps right click as it is (zoom). Controllers are "
           "unchanged. Off: right click zooms with the Reapers too, the left gun is on the middle button.",
           "RFOM_KBM_DUAL_PISTOL_RMB", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_dualpistolslot", "Reapers right click: equipped-weapon check fix",
           "Makes the Reapers right-click option above actually work: it now checks the weapon you are holding (before it "
           "looked at a temporary weapon slot that is normally empty, so right click never switched to the left gun). "
           "Off: the old check.", "RFOM_KBM_DUAL_PISTOL_SLOT", { {"On", ""}, {"Off", "0"} });
    // rsx_d3d12_backend.c psor_record: shadercache\pso_recorded_r1.txt for tools\shader_seed.py (maintainers' runs)
    lx_add(6, "t_shaderrec", "Record shaders built during play (for the shared list)",
           "For building the shared shader list. On: every shader pipeline the game has to build while you play (one "
           "that was not built at start-up, the kind that can hitch) is added once to shadercache\\pso_recorded_r1.txt "
           "with the level it was met in, and logs\\run.log gets one [shaderrec] line per level. Only shader IDs and "
           "pipeline settings are written, no game code. Play the start of each chapter, then merge the file with "
           "tools\\shader_seed.py. Off: nothing recorded.",
           "PORT_SHADER_RECORD", { {"Off", "0"}, {"On", "1"} });
    // port_display_sync.h pds_below_min_real: refresh / k within 2% of the 30 fps minimum (PORT_PACING_REFRESH_TOL)
    lx_add(6, "t_pacingtol", "Steady 30 fps step-down on 60 Hz screens",
           "On a screen without working G-Sync / FreeSync, a PC that can't hold 60 fps is stepped down to a steady "
           "30 (each frame two refreshes). The screen's measured refresh rate wanders a little (59.9 instead of 60), "
           "so 30 came out a hair under 30 and was refused: the game flipped back to 60 after each step-down, "
           "switching between 60 and 30 every few seconds (uneven movement). On: a refresh within 2% counts. "
           "Off: the old check.",
           "PORT_PACING_REFRESH_TOL", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_audiospu", "Sound cut-outs at low fps fix",
           "Fixes the sound breaking up when the frame rate is low (around 30 fps), mostly on 4-core CPUs. The game's "
           "sound is made partly on an SPU; that SPU's thread now gets a higher Windows priority while it makes sound, "
           "so busy game threads can no longer hold it back until the sound runs out. Stronger: highest priority. "
           "Off: as before.",
           "PORT_AUDIO_SPU_BOOST", { {"On", "1"}, {"Off", "0"}, {"Stronger", "2"} });
    lx_add(6, "t_pmstub", "Stalker stutter fix (physics worker repair)",
           "Fixes the heavy stutter at the first Stalker (about one frame every 2 seconds): a broken helper in the SPU "
           "job manager stopped a physics worker for good, so every physics batch waited 2 seconds. The helper is "
           "repaired before it can run. Off: as before (the stutter can come back).",
           "SPU_PM_STUB_REPAIR", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_fgcamskin", "Frame generation: camera from the world, not from characters",
           "Ghosting / judder fix for Frame Generation in turns. The camera motion that generated frames use is no "
           "longer worked out from animated characters and the arms (their bones move on their own, so they "
           "outvoted the level and many turning frames had no camera at all). Off: as before.",
           "RSX_DLSS_CAM_NOSKIN", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_fgvmcam", "Frame generation: find the gun by the game's weapon camera",
           "Ghosting fix for the gun and arms with Frame Generation. The game draws the first-person weapon with its "
           "own camera; the port now uses that to recognise every gun and arm piece (before: a guess by distance "
           "from the eye, which missed parts). Off: as before (the distance guess only).",
           "RSX_DLSS_VIEWMODEL_NEAR", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_waitflipfree", "Smoother frame rate at 60 fps and below",
           "With the frame rate set to 60 or lower, the game's processor waited for each picture to reach the "
           "screen before it started the next frame, so the frame rate dropped in steps (72 to 60, 51, 45). On: it "
           "queues the picture and goes on, as it already does above 60 fps; the frame-rate limit still paces the "
           "game. Original pacing (the game's own) keeps the wait. Off: as before.",
           "RFOM_WAITFLIP_FREE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_vblanklock", "Screen clock follows a 60 Hz monitor",
           "The port's console screen clock ran at 59.94 Hz (like a TV) except during movies. A frame that waits for "
           "it (the title screen and menus when they run faster than 30 fps, or with Smoother frame rate at 60 fps "
           "and below Off) then stayed on a 60.00 Hz monitor one refresh longer every 17 seconds. On: the clock "
           "follows the monitor's refresh on 60/120/240 Hz screens (others keep 59.94), as it already did for movies. "
           "Game speed doesn't use this clock. Opt-in (default Off): in game the frame limiter sets the pace, so it "
           "gains nothing there. Off: as before.",
           "RFOM_VBLANK_LOCK", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_limdeadline", "Frame limiter holds an exact 60",
           "The frame-rate limit counted each frame from when the previous one was shown, so the time the game spent "
           "handing the picture over was lost every frame and a 60 fps limit gave about 59 to 59.8. On: frames are "
           "timed on a fixed 60 per second beat (or the set limit), small delays are made up over the next frames "
           "and a long stall starts a fresh beat; game speed stays real time. Not used with NVIDIA Reflex's limit or "
           "fixed-refresh display sync, which pace frames themselves. Off: as before.",
           "RFOM_LIMITER_DEADLINE", { {"On", ""}, {"Off", "0"} });
    lx_add(6, "t_mblurvm", "Motion blur: keep the gun and arms sharp",
           "Only with Motion blur (remaster) on. The gun and arms are found by the game's weapon camera / distance "
           "from the eye, checked again on every draw, and left out of the blur. Off: the whole picture is blurred, "
           "gun included (the first motion-blur version). No effect while Motion blur is Off.",
           "PORT_MBLUR_WEAPON_MASK", { {"On", "1"}, {"Off", "0"} });
    // cellAudio.c / audio_limit.h: the output limiter's gain stays continuous (AUDIO_LIMIT_SMOOTH)
    lx_add(6, "t_audiolimit", "Audio crackle fix: smooth loudness limiter",
           "In loud scenes (explosions, a movie's bass, surround sound folded into stereo) the volume limiter "
           "turned the sound down in a jump at the start of each 5 ms block, again and again while it was "
           "working: a train of clicks that sounds like crackle. On: the volume glides down and up smoothly "
           "(one short step only where a loud sound starts suddenly) and nothing clips. Off: the old jumps.",
           "AUDIO_LIMIT_SMOOTH", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_fghudlost", "Frame generation: pause when the HUD vanishes",
           "Ghosting fix for DLSS Frame Generation. When the HUD disappears during a level (scripted moments, death "
           "camera, overlays) and the camera stands completely still, generated frames are paused until the HUD comes "
           "back or the view moves, so the picture can't ghost there. Stronger: also pause whenever the HUD has been "
           "gone for 2 seconds, even while the camera moves. Off: generated anyway (the ghosting can come back).",
           "RFOM_FG_HUD_LOST_PAUSE", { {"On", "1"}, {"Off", "0"}, {"Stronger", "2"} });
    lx_add(6, "t_srvcache", "Texture-view cache",
           "Speed-up: texture views are reused instead of made again for every draw. Off: no cache.",
           "RSX_SRV_CACHE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_frametime", "Frame-time report",
           "Log. Writes logs\\frametimes_<date>.txt when the game closes: average fps, 1% lows, the worst spikes and "
           "hitches (Scroll Lock marks a moment). Useful for the York / Grimsby performance test. Off: nothing written.",
           "PORT_FRAMETIME", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_ftexclude", "Frame-time report: skip loading and menus",
           "Fix for the report above: shader preload, loading screens and menus are left out of the numbers and "
           "listed on their own, so they no longer drag the 1% low down. Off: every frame counts (the old report).",
           "PORT_FT_EXCLUDE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_statslog", "Statistics log",
           "Log. Every few seconds writes fps, present timing and renderer counters to logs\\run.log. Makes the log "
           "big; only for a test run. Off: no statistics.",
           "PORT_STATS_LOG", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_fgdiag", "Frame generation log",
           "Log. Records every real frame (timing, Reflex, DLSS-G / FSR 3 state) to logs\\fgdiag.txt until the game "
           "closes (up to 512 MB). Pause marks a moment. Only for frame generation problems. Off: nothing written.",
           "RFOM_FG_DIAG", { {"Off", "0"}, {"On  (every frame)", "3"} });
    lx_add(6, "t_rtvtxdbg", "Water stray-triangle log",
           "Log. Names the draws that read geometry the GPU had rendered (the suspected cause of the stray triangles "
           "on far-off water) in logs\\run.log. Off: nothing written.",
           "RFOM_RTVTX_DBG", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_blitwait", "Shorter present waits",
           "Hitch fix. When the picture is handed to the screen the game checks every 50 ms whether the graphics card "
           "has finished, instead of waiting for one signal that could be missed and hold a frame for 2 seconds. Off: "
           "the old single wait.",
           "RSX_BLIT_WAIT_SLICE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_statspause", "Statistics: leave out pauses",
           "Fix for the statistics log and the title-bar frame times: time with the game paused (window in the "
           "background, PC menu) is no longer counted as a 10-40 second \"worst frame\". Off: pauses count.",
           "RSX_STATS_SKIP_PAUSE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_fsprefetch", "Read game files ahead",
           "Stutter fix. When the game opens one of a level's sound or speech files (up to 128 MB) the port reads it "
           "once in the background, so the game's own reads later come from memory instead of the disk; bigger files "
           "are read a few MB ahead while the game reads through them. Fixes 50-70 ms hitches every few seconds in some "
           "levels. Off: every read goes to the disk when the game asks.",
           "PORT_FS_PREFETCH", { {"On", "1"}, {"Off", "0"} });
    // ppu_loader.cpp ps3_indirect_call: per-thread hit cache on the fast indirect-call path (PPU_ICALL_CACHE)
    lx_add(6, "t_icallcache", "Faster game function calls",
           "Performance fix. The game code calls many of its functions through tables. On: each game thread "
           "remembers the functions it called recently instead of searching the whole function list every time. "
           "The same functions are called; only the search is skipped. Off: search every time (old).",
           "PPU_ICALL_CACHE", { {"On", "1"}, {"Off", "0"} });
    // ppu_loader.cpp ppu_lookup_icall: 2-way per-thread indirect-call hit cache (PPU_ICALL_2WAY)
    lx_add(6, "t_icall2way", "Game function call cache with two slots",
           "Performance fix. Each game thread remembers the functions it called recently. On: every cache slot "
           "holds two functions, so two often-used functions no longer push each other out and the long search "
           "runs less often. The same functions are called. Off: one function per slot (old).",
           "PPU_ICALL_2WAY", { {"On", "1"}, {"Off", "0"} });
    // Accuracy pass (ACCURACY_GFX_R1.md): RSX behaviour as RPCS3's most accurate settings
    lx_add(6, "t_fpprec", "Accurate shader precision",
           "Accuracy fix. The game's pixel shaders keep half their working values at the PS3 GPU's 16-bit "
           "precision, as the real console and RPCS3 do, and apply the shader's own range limits. Colours and "
           "lighting follow the PS3 more closely. Costs a little GPU time; every shader is built again once "
           "(a few seconds of extra stutter the first time). Off: full 32-bit precision everywhere (old).",
           "RSX_FP_PRECISION", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_vtxexact", "Accurate model data",
           "Accuracy fix. Packed vertex data (normals and similar) is converted with the PS3 GPU's exact "
           "scaling, as RPCS3 does. The difference is a fraction of a percent. Off: the old scaling.",
           "RSX_VTX_EXACT", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_texexact", "Notice every texture change",
           "Accuracy fix. To decide whether a texture the game changed must be sent to the graphics card again, "
           "every byte the port reads for it is compared instead of a sample -- all six faces of a cube, the "
           "smaller mip levels and the padding at the end of each row -- so a small change is never missed. "
           "Costs some CPU time per frame. Off: sample the first image only (old, faster).",
           "RSX_TEXCSUM_EXACT", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_texwatch", "Notice texture changes (fast exact check)",
           "Speed-up, same result. Windows tells the port which parts of the game's memory were written, so a "
           "texture (every face, mip level and padded row the port reads) is sent to the graphics card again exactly "
           "when the game changed it, without reading it every frame. Off: compare the texture's bytes (slower).",
           "RSX_TEX_WRITEWATCH", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_rtreadstamp", "Keep render targets that are still being read",
           "Accuracy fix. On the PS3 an image the game drew into stays in graphics memory until something draws over "
           "it. When the port's pool of such images is full it drops the oldest one; before, an image drawn once and "
           "then read every frame counted as old and could be dropped, and the next read got the game's memory "
           "instead (usually blank). Now an image read in the last frame is kept. Off: old behaviour.",
           "R1_RT_READSTAMP", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_mirrorhw", "Mirrored textures sampled like the PS3",
           "Accuracy fix. Textures the game sets to repeat mirrored (or mirror once) are sampled with the GPU's own "
           "mirror mode, as on the PS3 and in RPCS3. Before, the port also folded the texture position in the shader, "
           "which picked too sharp a detail level along each fold line (a thin shimmering seam on distant mirrored "
           "surfaces). Off: old behaviour.",
           "RSX_MIRROR_HW", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_mvmrt", "Motion vectors from the scene pass (MRT)",
           "Speed-up for FSR / DLSS / XeSS, off by default until tested. The upscalers need to know how each pixel "
           "moved. The port works that out by drawing the 3D scene a second time; with this on, most objects write "
           "it while they are drawn the first time, and only the rest are drawn again (10-25% of the scene's "
           "graphics time at 4K). Objects that cannot be handled exactly this way still use the second pass. "
           "Off: always draw the scene a second time (old). Compare: both, and log how many pixels differ.",
           "R1_MV_MRT", { {"Off", "0"}, {"On", "1"}, {"Compare", "2"} });
    lx_add(6, "t_cubeface", "Accurate cube map faces",
           "Accuracy fix. The six faces of a cube map (reflections, sky boxes) are read from where the PS3 GPU "
           "stores them, as in RPCS3. Before, faces 2 to 6 of the larger compressed kind were read from the wrong "
           "place. Off: the old face positions.",
           "RSX_CUBE_FACE_EXACT", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_lodscene", "Sharper textures only in the upscaled scene",
           "Accuracy fix for DLSS / FSR / XeSS below native. The upscaler's texture sharpening (negative LOD bias) "
           "is only applied to the 3D scene drawn at the lower render resolution. The HUD, menus, post-processing "
           "and shadows are drawn at full resolution and now use the game's own texture detail, as in Resistance 2 "
           "and 3. A texture sharpness you set by hand still applies everywhere. Off: every texture gets the bias (old).",
           "RSX_LOD_BIAS_SCENE", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_shadowborder", "Exact shadow-map edges",
           "Accuracy fix. Where a shadow lookup falls on or past the edge of a shadow map, the result follows the "
           "map's border colour and edge mode as on the PS3 and in RPCS3, instead of always counting as lit. "
           "Off: outside the map is always lit (old).",
           "RSX_SHADOW_BORDER", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_alphafloat", "Exact alpha test on HDR targets",
           "Accuracy fix. On high-precision (HDR) render targets the alpha test compares the full-precision "
           "alpha with the game's reference value, as on the PS3 and in RPCS3, instead of rounding both to 8 bits. "
           "Off: rounded to 8 bits on every target (old).",
           "RSX_ALPHA_FLOAT_RT", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_clipmask", "Clip planes only when the shader writes them",
           "Accuracy fix. A user clip plane cuts geometry only when the vertex shader actually outputs its "
           "distance, as on the PS3 and in RPCS3. Off: every enabled clip plane is applied (old).",
           "RSX_CLIP_OUTMASK", { {"On", "1"}, {"Off", "0"} });
    lx_add(6, "t_sampaddr", "Game's texture edge modes",
           "Accuracy fix. Textures repeat, mirror or stop at their edges the way the game asks, as on the PS3 "
           "and in RPCS3. Off: textures repeat unless the port's own edge fixes apply (old).",
           "RSX_GUEST_SAMPLER_ADDR", { {"On", "1"}, {"Off", "0"} });
    // ppu_recomp.h ppu_fmadds / ppu_loader.cpp ppu_fp_fmadds_interp (ACCURACY_CPU.md)
    lx_add(6, "t_fmadds_fused", "CPU maths: PS3-exact fused rounding (fmadds)",
           "How one PS3 multiply-add instruction (fmadds) rounds. On: fused, the exact result rounded "
           "once, as on a PS3 (with \"multiply-adds round once\" on). Off: the product is rounded first, "
           "then added, as RPCS3's slower interpreter does. The results differ only in rare last-bit "
           "cases.",
           "PS3_PPU_FMADDS_INTERP", { {"On  (like a PS3)", "0"}, {"Off  (RPCS3 interpreter rounding)", "1"} });
    // ppu_lifter.py preamble ppu_fmas / ppu_loader.cpp ppu_fp_fmas_exact (ACCURACY_CPU.md)
    lx_add(6, "t_fmas_exact", "CPU maths: multiply-adds round once (as on a PS3)",
           "Accuracy fix. The PS3's single-precision multiply-adds (fmadds, fmsubs, fnmadds, fnmsubs) round "
           "the exact result once. The PC version rounded twice (to double, then to single), which is one "
           "step off in rare halfway cases; RPCS3 does the same. On: rounds once, like a PS3. Off: twice, "
           "as before.",
           "PS3_PPU_FMAS_EXACT", { {"On  (like a PS3)", "1"}, {"Off  (old)", "0"} });
    // ppu_lifter.py preamble ppu_fadds.. / ppu_loader.cpp ppu_fp_farith_exact (ACCURACY_CPU.md)
    lx_add(6, "t_farith_exact", "CPU maths: add, multiply, divide round once (as on a PS3)",
           "Accuracy fix. The PS3's single-precision add, subtract, multiply and divide (fadds, fsubs, fmuls, "
           "fdivs) round the exact result once. The PC version rounded twice (to double, then to single), "
           "which is one step off in rare halfway cases when an input is a full double. On: rounds once, "
           "like a PS3. Off: twice, as before.",
           "PS3_PPU_FARITH_EXACT", { {"On  (like a PS3)", "1"}, {"Off  (old)", "0"} });
    // ppu_context.h ppu_vscr_reset_value / ppu_loader.cpp ppu_vmx_nj
    lx_add(6, "t_vmx_nj", "CPU maths: tiny vector values become zero (as on a PS3)",
           "Accuracy fix. A PS3 starts every thread with its vector unit turning extremely small numbers into zero, and "
           "the game's code expects that. The PC version kept them, so some physics, animation and AI maths could "
           "come out slightly different. On: like a PS3 (and RPCS3). Off: keep them, as before.",
           "PS3_PPU_VMX_NJ", { {"On", "1"}, {"Off", "0"} });
    // ppu_vmx.h vmx_vexptefp / vmx_vlogefp (RPCS3 Common.h ppu_vexptefp / ppu_vlogefp)
    lx_add(6, "t_vexplog", "CPU maths: PS3 vector 2^x / log2 estimates",
           "Accuracy fix. Two PS3 vector instructions (vexptefp, vlogefp) only estimate 2^x and log2(x); the PS3 "
           "returns fixed values that RPCS3 reproduces bit for bit. The PC version computed the exact result instead. "
           "On: the PS3's values. Off: exact, as before.",
           "PS3_PPU_ACCURATE_VEXPLOG", { {"On", "1"}, {"Off", "0"} });
    // spu_helpers.h spu__xf_rare / spu__xf_fix2/3
    lx_add(6, "t_spu_xfloat", "CPU maths: SPU extended-range floats (as on a PS3)",
           "Accuracy fix. The PS3's SPU co-processors have no infinity or NaN: numbers above the PC's largest float are "
           "still ordinary numbers there. The PC version clamped them to the largest PC float. Now those rare values are "
           "computed exactly as on a PS3 (RPCS3's Accurate xfloat); ordinary maths is unchanged. On: like a PS3. Off: clamp, as before.",
           "PS3_SPU_ACCURATE_XFLOAT", { {"On", "1"}, {"Off", "0"} });
    // lv2_register.c lv2_spu_run_fb_sync / spu_fallback_thread_proc (ACCURACY_CPU.md)
    lx_add(6, "t_spu_fpmode", "CPU maths: SPU float mode for SPU code on game threads (as on a PS3)",
           "Accuracy fix. SPU co-processor maths rounds toward zero and turns extremely small numbers into zero. "
           "Most SPU threads were set up that way, but SPU programs started through the port's fallback path, and "
           "SPU code re-run on a game (PowerPC) thread after the game messages a worker that had already finished, "
           "used the PC's rounding instead. On: SPU rounding there too. "
           "Off: PC rounding, as before.",
           "PS3_SPU_FP_MODE_SYNC", { {"On  (like a PS3)", "1"}, {"Off  (old)", "0"} });
    // spu_helpers.h spu__dp_enter (ACCURACY_CPU.md)
    lx_add(6, "t_spu_dpnear", "CPU maths: SPU double precision rounds to nearest (as on a PS3)",
           "Accuracy fix. The SPU co-processors round their rare double-precision maths to nearest, like a PC. "
           "The port runs SPU code with round-toward-zero (correct for their single-precision maths), which also "
           "truncated the double-precision results by one last bit. On: round to nearest, as on a PS3 (RPCS3 truncates here). "
           "Off: truncate, as before.",
           "PS3_SPU_DP_NEAREST", { {"On  (like a PS3)", "1"}, {"Off  (old)", "0"} });
    lx_add(6, "t_spu_dpdenorm", "CPU maths: SPU double precision keeps tiny results (as on a PS3)",
           "Accuracy fix. The SPU co-processors produce very small (denormal) double-precision results, and only treat such "
           "tiny numbers as zero when they are inputs. The port flushed the results to zero as well. "
           "On: keep tiny results, as on a PS3 (RPCS3 flushes them to zero). Off: flush them to zero, as before.",
           "PS3_SPU_DP_DENORM", { {"On  (like a PS3)", "1"}, {"Off  (old)", "0"} });
    lx_add(6, "t_hitchlog", "Hitch breakdown log",
           "Log. Every 5 s during a level writes where the frame time went (game, waiting for the SPUs / graphics, "
           "frame limiter) and one line for each frame of 50 ms or more, with the time since the start, to "
           "logs\\run.log, naming the slowest file read and the longest wait of each such frame; cutscene movies are marked, not counted. For stutter reports. Off: nothing written.",
           "PORT_HITCH_LOG", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_hitchimports", "Hitch log: imports per 5 s",
           "Log, needs Hitch breakdown log. Adds to each 5 s line the six firmware calls / system calls the game "
           "thread waited in longest (ms and calls per frame), so the everyday \"blocked in imports\" time can be "
           "attributed, not only that of 50 ms frames. Off: nothing added.",
           "PORT_HITCH_IMPORTS", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_ppusample", "Game thread CPU profile",
           "Log. About every 1 ms notes which function the game's main thread is running, and at exit writes the 50 "
           "busiest (game code and port code, with the share spent waiting) to logs\\run.log, plus a short line every "
           "30 s and logs\\ppu_sample_*.txt. For 60 fps reports; costs the game thread about 3%. Off: nothing written.",
           "PORT_PPU_SAMPLE", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_walkermeter", "Renderer walker time log",
           "Log. Every 5 s writes where the renderer's command walker spends each frame (command decode, texture binds, "
           "draw recording, constants, motion matching, vertex copies, end-of-frame waits for the render thread and the GPU) "
           "to logs\\run.log as [walker] lines. Also on with the hitch log. Off: nothing written.",
           "R1_WALKER_METER", { {"Off", ""}, {"On", "1"} });
    lx_add(6, "t_recprof", "Renderer draw-cost log",
           "Log. Every 5 s writes how long the renderer thread spends recording each draw, step by step, to "
           "logs\\run.log. For performance reports. Off: nothing written.",
           "RSX_RECPROF", { {"Off", "0"}, {"On", "1"} });
    lx_add(6, "t_mtreplayab", "Multi-threaded recording A/B log",
           "Log, needs RSX_MT_REPLAY=1. Large batches alternate one command list and multi-threaded recording "
           "(blocks of 30), and every 5 s the renderer thread's time for each is written to logs\\run.log. "
           "The picture is the same either way. Off: nothing written.",
           "RSX_MT_REPLAY_AB", { {"Off", ""}, {"On", "30"} });
    lx_add(6, "t_spujobs", "SPU job timing log",
           "Log. Every 5 s writes each SPU job's runs per second, time per run and CPU share to logs\\run.log. For "
           "performance reports. Off: nothing written.",
           "SPU_JOB_TIMING", { {"Off", "0"}, {"On", "1"} });
    // SPU_PM_STUB_LOG is on whenever the variable is set (even to 0), so Off writes no line
    lx_add(6, "t_pmstublog", "Physics worker repair log",
           "Log. Writes a [pm-stub] line to logs\\run.log each time the Stalker stutter fix repairs the physics "
           "worker. Off: nothing written.",
           "SPU_PM_STUB_LOG", { {"Off", ""}, {"On", "1"} });
    // "MORE MOUSE OPTIONS" options
    lx_add(7, "aimassist", "Aim assist",
           "The game's aim assist: your aim slows down when it passes over an enemy and is pulled toward it. Auto turns "
           "it off while you play with keyboard & mouse and keeps it with a controller (in split-screen only the "
           "keyboard & mouse player loses it). On: always, as on PS3. Off: never, also with a controller. "
           "Also in game: F10 > More PC Options, or F9 (changes at once).", "PORT_AIM_ASSIST",
           { {"Auto (off with mouse, on with controller)", ""}, {"On", "on"}, {"Off", "off"} });
    lx_add(7, "grab_mouse", "Shake off grabs with the mouse",
           "When an enemy grabs you, shaking the mouse breaks free (scaled so vigorous shaking matches shaking both "
           "sticks). Pros: works with keyboard & mouse, where the movement keys barely counted. Cons: none; Off uses "
           "the game's own stick meter. A controller is not affected.", "RFOM_GRAB_MOUSE",
           { {"On", ""}, {"Off", "0"} });
    // "ACCESSIBILITY" options
    lx_add(1, "colorblind", "Colour-blind filter",
           "Shifts colours so they are easier to tell apart (daltonization of the final image). Also in game: "
           "F10 > More PC Options, or F9.", "RFOM_COLORBLIND",
           { {"Off", ""}, {"Protanopia  (red)", "1"}, {"Deuteranopia  (green)", "2"}, {"Tritanopia  (blue)", "3"} });
    lx_add(1, "crosshair", "Extra crosshair",
           "A small dot or cross at the screen centre while on foot, for when the game's reticle is hard to see.",
           "RFOM_CROSSHAIR", { {"Off", ""}, {"Dot", "dot"}, {"Cross", "cross"} });
    lx_add(1, "xhair_color", "Crosshair colour",
           "Colour of the extra crosshair. High-contrast choices; a dark outline is always drawn around it.",
           "RFOM_CROSSHAIR_COLOR", { {"White", ""}, {"Green", "green"}, {"Yellow", "yellow"}, {"Cyan", "cyan"}, {"Red", "red"},
                                     {"Pink", "pink"}, {"Orange", "orange"} });
    lx_add(1, "xhair_size", "Crosshair size", "Size of the extra crosshair (Small is the original 24 px marker).",
           "RFOM_CROSSHAIR_SIZE", { {"Small", ""}, {"Medium", "medium"}, {"Large", "large"}, {"Huge", "huge"} });
    // "UPSCALING" options (rsx_fsr.inc)
    lx_add(4, "objmv", "Object motion vectors",
           "DLSS / FSR: On gives moving characters and objects their own motion. Pros: sharper moving objects, less "
           "ghosting and smearing. Cons: a small GPU cost. Off uses camera motion only: try it if moving objects "
           "smear, shuffle or stutter.",
           "RSX_DLSS_OBJMV", { {"On", "1"}, {"Off", "0"} });
    lx_add(4, "dlsspreset", "DLSS preset",
           "Which DLSS model NVIDIA DLSS uses (only with Anti-aliasing = NVIDIA DLSS / DLAA on an RTX GPU). Auto lets "
           "NVIDIA choose per quality mode (K for DLAA / Quality / Balanced, M for Performance, L for Ultra "
           "Performance). Transformer presets (J, K, L, M): sharper, more stable detail and less ghosting, a little "
           "more GPU time; K is the all-round pick, J trades slightly less ghosting for more flicker, M and L are "
           "tuned for Performance / Ultra Performance. CNN presets (E, F, older models NVIDIA has deprecated): "
           "cheaper but softer in motion; F suits Ultra Performance. A preset the driver's DLSS no longer accepts "
           "falls back to Auto (see the log).",
           "RSX_DLSS_PRESET", { {"Auto (NVIDIA default)", ""}, {"K  (transformer)", "11"}, {"J  (transformer)", "10"},
                                {"M  (transformer, Performance)", "13"}, {"L  (transformer, Ultra Performance)", "12"},
                                {"E  (CNN)", "5"}, {"F  (CNN, Ultra Performance)", "6"} });
    lx_add(4, "dynres", "Dynamic resolution",
           "Remaster option. Only with an upscaler (Anti-aliasing = FSR 3.1 / NVIDIA DLSS / XeSS) and a render share "
           "below 100%. On: when the GPU can't hold the frame rate, the render share steps down (in 1/8 steps of the "
           "configured share) and back up when there is room again. No reloads or hitches: the upscaler keeps its "
           "history. Most PCs never need it in this game; it helps on slower GPUs at 4K.",
           "RSX_DYN_RES", { {"Off", ""}, {"On", "1"} });
    lx_add(4, "dynres_floor", "Dynamic resolution floor",
           "How far Dynamic resolution may go below the configured render share. 75% keeps textures at full "
           "sharpness; lower keeps the frame rate under heavier load at the cost of a softer picture.",
           "RSX_DYN_RES_FLOOR", { {"75% of the render share", ""}, {"62.5%", "0.625"}, {"50%", "0.5"} });
    lx_add(4, "dlss_fg", "Frame Generation",
           "Frame generation: raises smoothness when the CPU is the limit, adds a little input latency, needs an "
           "RTX 40/50; 4x is for high-refresh displays. DLSS choices need Anti-aliasing = NVIDIA DLSS (turns Reflex on; "
           "3x / 4x need an RTX 50, an RTX 40 uses 2x); without DLSS Frame Generation they fall back to FSR 3 2x. "
           "FSR 3 2x (AMD, open source) works on other GPUs too, with any temporal anti-aliasing (FSR 3.1, DLSS or "
           "XeSS). The HUD is kept out of the generated frames. Set the Frame rate to the rendered rate you "
           "want (144 Hz: about 69 for 2x, 46 for 3x, 34 for 4x).",
           "RFOM_DLSS_FG", { {"Off", ""}, {"DLSS 2x", "2"}, {"DLSS 3x", "3"}, {"DLSS 4x", "4"}, {"FSR 3 2x", "fsr3"} });
    lx_add(4, "fg_backend", "Frame generation backend",
           "Which frame generation runs when Frame Generation is a DLSS choice. Auto: DLSS Frame Generation, or "
           "AMD FSR 3 2x when DLSS Frame Generation can't start (no RTX 40/50, old driver). DLSS only: no fallback - "
           "frame generation stays off if DLSS Frame Generation can't start. FSR 3: always AMD FSR 3 2x (any GPU). "
           "Takes effect at the next start.",
           "RFOM_FG_BACKEND", { {"Auto", ""}, {"DLSS Frame Generation only", "dlss"}, {"AMD FSR 3", "fsr3"} });
    lx_add(4, "fsr_sharp", "FSR 3.1 sharpening",
           "FSR 3.1's own sharpening (RCAS), only when FSR 3.1 is the anti-aliasing / upscaler. Separate from the "
           "Sharpening setting above, which works on the final picture. Pros: crisper textures from a lower render "
           "share. Cons: high values give halos and grain.", "RSX_FSR_SHARP",
           { {"Low  (0.25)", ""}, {"Off", "0"}, {"Medium  (0.5)", "0.5"}, {"High  (0.75)", "0.75"},
             {"Max  (1.0)", "1"} });
    lx_add(4, "lodbias", "Texture detail (LOD bias)",
           "Auto sharpens texture mip selection to match the upscaler's output resolution, capped at your monitor's "
           "resolution (for example -1 at Performance; -0.6 for Ultra Performance at 4K shown on a 1080p screen) and "
           "leaves it alone without upscaling. Negative = sharper textures. Pros: crisper distant "
           "textures. Cons: too negative shimmers and aliases in motion; positive is blurrier.", "RSX_LOD_BIAS",
           { {"Auto", ""}, {"0  (as the game)", "0"}, {"-0.5", "-0.5"}, {"-1", "-1"}, {"-1.5", "-1.5"},
             {"+0.5  (softer)", "0.5"} });
    lx_add(4, "shadowscale", "Shadow map resolution",
           "Render scale of the shadow maps, separate from the main resolution (never above it). Auto = the main "
           "resolution up to 2x. Pros of lower: much less GPU time and VRAM in shadowed scenes at 3x/4x, where the "
           "shadow passes were drawn at the full supersampling factor. Cons: slightly softer, more stepped shadow "
           "edges. Same as resolution = the old behaviour (sharpest, slowest).", "RFOM_SHADOW_SCALE",
           { {"Auto  (up to 2x)", ""}, {"1x  (PS3)", "1"}, {"1.5x", "1.5"}, {"2x", "2"}, {"3x", "3"},
             {"Same as resolution", "8"} });
    // rsx_ssao.inc / rsx_cacao.inc: ambient occlusion passes of the D3D12 renderer (same option as Resistance 2 / 3)
    lx_add(1, "ssao", "Ambient occlusion",
           "Game: as the game (Fall of Man has no ambient occlusion of its own; the default). Port SSAO adds the "
           "port's own screen-space AO. CACAO (AMD FidelityFX CACAO) draws higher-quality soft contact shadows in "
           "corners and creases from the scene depth. Off draws no AO. Works with every Anti-aliasing setting; with "
           "DLSS, FSR or XeSS it is computed at the internal resolution, before upscaling. Costs GPU time. Experimental.",
           "RFOM_AO_MODE", { {"Game  (none of its own)", ""}, {"Port SSAO  (extra, experimental)", "1"},
                             {"CACAO  (experimental)", "cacao"}, {"Off  (no AO)", "off"} });
    lx_add(1, "aoquality", "Ambient occlusion quality",
           "Quality of the CACAO ambient occlusion: Low (3 samples), Medium (5 samples, sharper edges and detail) or High (12 samples, normal-aware edges). Costs GPU time; only used with Ambient occlusion: CACAO.",
           "RFOM_AO_QUALITY", { {"Medium", ""}, {"Low", "low"}, {"High", "high"} });
    // "SHADER CACHE" options (rsx_d3d12_backend.c rsx_pso_precompile_boot)
    lx_add(3, "precompile", "Compile shaders before playing",
           "On: at start-up the game builds every shader pipeline it has already used on this PC before play begins "
           "(a \"Compiling shaders N / M\" panel shows the progress), so effects seen before never stutter. Usually a few "
           "seconds; about a minute after a driver update or Rebuild shader cache. Off: most of them are built in the "
           "background while you play instead (can hitch briefly). Pros of On: no stutter from shaders already seen. "
           "Cons: longer start-up.",
           "PORT_SHADER_PRELOAD", { {"On", "1"}, {"Off", "0"} });
    lx_add(3, "shaderthreads", "Shader compile threads",
           "CPU threads used by Compile shaders before playing. Auto uses every logical core but one.",
           "RSX_PSO_PRECOMPILE_THREADS",
           { {"Auto  (all cores but one)", ""}, {"2", "2"}, {"4", "4"}, {"6", "6"}, {"8", "8"}, {"12", "12"}, {"16", "16"} });
    // D3D12 renderer experiments (wip/r1-d3d12opt; rsx_pso_cache.c, rsx_d3d12_backend.c)
    lx_add(3, "psolibkeep", "Keep compiled shaders after updates",
           "Experimental. The pipeline library (shadercache\\pso_library_*.bin) normally starts empty whenever the "
           "game is rebuilt or updated, so the first play after an update compiles shaders again (start-up wait or "
           "hitches). On keeps it: a pipeline is reused only if its shaders, settings and root signature are "
           "byte-for-byte the same, so the picture cannot change. Cons: the file keeps old entries and grows; use "
           "Rebuild shader cache to trim it. Off: the old behaviour.",
           "RSX_PSO_LIB_ANY_BUILD", { {"Off", ""}, {"On", "1"} });
    lx_add(3, "barrierbatch", "Batch render-target barriers",
           "Experimental. When the game switches render target, the renderer tells the graphics driver about all "
           "the targets at once instead of one by one, as NVIDIA and Microsoft recommend. The same work in the same "
           "order, so the picture cannot change; the saving is small (well under 0.1 ms a frame). Off: one by one.",
           "RSX_BARRIER_BATCH", { {"Off", ""}, {"On", "1"} });
    lx_add(3, "rtvtxfast", "Cheaper water stray-triangle checks",
           "Experimental. Only does something while the Water stray-triangle log (or RFOM_RTVTX_SKIP) is on: that "
           "check costs the renderer's draw-recording thread several ms a frame. On: draws that cannot touch a "
           "rendered surface skip the index scan and the surface checks, and unchanged targets are not marked "
           "again. Same results and the same log, so the picture cannot change. Off: the full check on every draw.",
           "RSX_RTVTX_FAST", { {"Off", ""}, {"On", "1"} });
    lx_add(3, "gpuupload", "Use Resizable BAR for per-frame data",
           "Experimental. Needs Resizable BAR (on most recent laptops and desktops). Puts the data the game sends "
           "the graphics card every frame in the card's own memory instead of in system memory, so the GPU reads "
           "it locally rather than over the PCIe bus. The same bytes, so the picture cannot change. Constants: the "
           "per-draw shader constants (about 300 MB of video memory). All: also indices and raw vertex data "
           "(about 970 MB). It checks free video memory at start-up and keeps 1.5 GB (or a quarter) spare for the game: "
           "if All does not fit it uses Constants, if that does not fit it stays Off. Without Resizable BAR it stays Off. "
           "Off: system memory.",
           "RSX_GPU_UPLOAD", { {"Off", ""}, {"Constants", "1"}, {"All", "2"} });
    lx_add(3, "psomemo", "Reuse the last pipeline lookup",
           "Experimental. Most draws use the same shader pipeline as the draw before them; On remembers the last "
           "lookup and skips the search when every setting matches. The same pipeline is picked, so the picture "
           "cannot change; the saving is small (about 0.1-0.3 ms of render-thread time a frame). Off: search every draw.",
           "RSX_PSO_MEMO", { {"Off", ""}, {"On", "1"} });
    lx_add(3, "presentnoclear", "Skip the clear before showing a frame",
           "Experimental. Before each frame is shown, the window is painted black (for the bars when the picture "
           "does not fill it). On skips that when the picture fills the whole window, because the frame covers every "
           "pixel anyway; with bars it still clears. The picture cannot change; the saving is very small. Off: always clear.",
           "RSX_PRESENT_NOCLEAR", { {"Off", ""}, {"On", "1"} });
    lx_add(3, "fsrfastmatch", "Faster DLSS / FSR motion matching",
           "Experimental. With DLSS or FSR the renderer pairs every draw with the same object in the previous frame "
           "to compute motion (about 1-2 ms a frame). On reuses the result of the draw before when the constants are "
           "the same and fetches the candidates ahead of time; the motion vectors are exactly the same, so the picture "
           "cannot change. Check runs the old code next to the new one and writes any difference and the time of each "
           "to logs\\run.log. First test: identical, but only about 1% faster. Off: as before.",
           "RSX_FSR_FASTMATCH", { {"Off", ""}, {"On", "1"}, {"Check", "2"} });
    // PC extras (ps3emu/port_pc_extras.h; cellPad.c, cellAudio.c, rfom_pcfeat.cpp); also F10 > More PC Options
    lx_add(2, "rumble", "Vibration", "Controller rumble strength (also in game: F10 \xE2\x80\xBA More PC Options).",
           "PAD_RUMBLE", { {"100%", ""}, {"75%", "75"}, {"50%", "50"}, {"25%", "25"}, {"Off", "0"} });
    lx_add(2, "enterbtn", "Confirm button",
           "Which face button the console settings say confirms: Cross (Western consoles) or Circle (Japanese "
           "consoles; Cross then goes back). Experimental: the game may keep its own layout.",
           "PS3_ENTER_BUTTON", { {"Cross", ""}, {"Circle", "circle"} });
    lx_add(2, "padbg", "Controller in the background",
           "Whether the controller still works while another window has focus. Auto: only when Audio \xE2\x80\xBA "
           "In the background is Keep running or Mute only. On: always (handy with a second screen). Off: never.",
           "PAD_BACKGROUND_INPUT", { {"Auto", ""}, {"On", "1"}, {"Off", "0"} });
    lx_add(2, "outerdz", "Stick outer deadzone",
           "The last part of the stick's travel already counts as full deflection. Pros: full speed even with worn "
           "sticks that never reach the edge (slow maximum turn speed).",
           "PAD_OUTER_DEADZONE", { {"Off", ""}, {"5%", "5"}, {"10%", "10"}, {"15%", "15"} });
    lx_add(2, "antidz", "Stick anti-deadzone",
           "Skips the game's own dead zone, so the smallest stick movement already moves. Pros: finer aiming "
           "near the centre. Cons: too much makes the view creep with stick drift.",
           "PAD_ANTI_DEADZONE", { {"Off", ""}, {"10%", "10"}, {"20%", "20"}, {"30%", "30"} });
    lx_add(2, "trigdz", "Trigger deadzone",
           "How far a trigger must be pulled before it counts (a light touch on L2 / R2 does nothing).",
           "PAD_TRIGGER_DEADZONE", { {"Off", ""}, {"10%", "10"}, {"20%", "20"}, {"30%", "30"} });
    lx_add(2, "turnboost", "Turn boost",
           "Look acceleration: holding the right stick at the edge adds extra turn speed after a short "
           "moment, for quick 180s. Not while aiming down the sights.",
           "PAD_TURN_BOOST", { {"Off", ""}, {"90 deg/s", "90"}, {"180 deg/s", "180"}, {"270 deg/s", "270"} });
    lx_add(2, "modernaim", "Modern aiming",
           "Round (radial) right stick aiming, like Halo MCC. The game turns left/right and up/down separately, "
           "so pushing diagonally is slow and drifts toward straight lines. On: the view turns in the exact "
           "direction you push, as fast diagonally as straight. Off: the game's own aiming.",
           "PORT_PAD_MODERN_AIM", { {"Off", ""}, {"On", "1"} });
    lx_add(2, "moderncurve", "Modern aiming curve",
           "How turn speed grows with stick travel when Modern aiming is on. Classic: the game's own feel "
           "(slow near the centre, fine aiming). Linear: speed grows evenly with travel. 1.5 and 3: in between, "
           "and even finer near the centre.",
           "PORT_PAD_MODERN_CURVE", { {"Classic", ""}, {"Linear", "linear"}, {"1.5", "1.5"}, {"3", "3"} });
    lx_add(2, "moderndz", "Modern aiming deadzone",
           "Round dead zone of the right stick when Modern aiming is on. Smaller: aim responds sooner. "
           "Cons: a worn stick may make the view drift.",
           "PORT_PAD_MODERN_DZ", { {"24% (default)", ""}, {"5%", "5"}, {"10%", "10"}, {"15%", "15"} });
    lx_add(2, "crouchmode", "Crouch button  (experimental)",
           "L2 (C on the keyboard) as the game has it, Toggle: press to crouch, press again to stand, or Hold: "
           "crouch only while the button is held. L2 is also sprint in some layouts, so this affects it too.",
           "PAD_CROUCH_MODE", { {"As the game", ""}, {"Toggle", "toggle"}, {"Hold", "hold"} });
    lx_add(5, "volume", "Master volume",
           "All game sound, on top of the game's own volume options (also in game: F10 \xE2\x80\xBA More PC Options).",
           "PORT_VOLUME", { {"100%", ""}, {"90%", "90"}, {"80%", "80"}, {"70%", "70"}, {"60%", "60"}, {"50%", "50"},
                            {"40%", "40"}, {"30%", "30"}, {"20%", "20"}, {"10%", "10"}, {"Muted", "0"} });
    lx_add(5, "audio_mono", "Mono audio",
           "Accessibility: mixes every channel to both ears, so nothing is lost when you hear with one ear or "
           "use a single speaker.", "PORT_AUDIO_MONO", { {"Off", ""}, {"On", "1"} });
    lx_add(7, "sixaxis", "Sixaxis motion (tilt / shake prompts)",
           "Remaster option, off by default. Sends the controller's real motion sensors to the game as a PS3 "
           "Sixaxis (tilt, shake, turn), so the game's own motion prompts work on a DualShock 4, DualSense, "
           "Switch Pro, Joy-Con or Steam Deck (SDL3 controller support). Off = the controller reports lying "
           "still, as before. Separate from Gyro aiming.", "PAD_SIXAXIS", { {"Off", ""}, {"On", "1"} });
    lx_add(7, "adtrig", "DualSense adaptive triggers",
           "Remaster option, off by default, DualSense (PS5 controller) only, SDL3 controller support. During "
           "play R2 (fire) gets a resistance wall halfway down and L2 (zoom / alt-fire) a light resistance. "
           "Menus, pause, photo mode, loading and leaving the game clear it within a quarter second; other "
           "controllers are not touched. Off = normal triggers.", "PAD_ADAPTIVE_TRIGGERS", { {"Off", ""}, {"On", "1"} });
    lx_add(7, "weaponkeys", "Number keys pick weapons",
           "Remaster option, off by default. The keys 1-9 pick the 1st to 9th weapon you carry, in the order the "
           "weapon wheel cycles through them, the way PC shooters do. The game does the switch itself, so it waits "
           "for a reload or throw to finish like a wheel pick. Replaces what controls.txt puts on 1-9 (by default "
           "1 = Find partner: give that another key in Controls). The wheel keeps working.",
           "RFOM_WEAPON_KEYS", { {"Off", ""}, {"On", "1"} });
    lx_add(0, "ovgraph", "Frame-time graph",
           "Adds a graph of the last 120 frame times under the F3 performance overlay's numbers. Tall yellow or red "
           "bars are slow frames (stutter).", "PORT_OVERLAY_GRAPH", { {"On", ""}, {"Off", "0"} });
    lx_add(0, "uiscale", "UI scale",
           "Size of the PC menus (F9 / F10), the F3 overlay and notifications. Auto makes the overlay and "
           "notifications larger on 1440p and 4K screens (the menus already follow the window size).",
           "PORT_UI_SCALE", { {"Auto", ""}, {"75%", "75"}, {"100%", "100"}, {"125%", "125"}, {"150%", "150"},
                              {"175%", "175"}, {"200%", "200"} });
    lx_add(0, "benchkey", "Benchmark capture key",
           "Press it in game to start recording frame times, press again to stop: logs\\bench\\ gets a summary (average "
           "fps, 1% / 0.1% low, stutters) and a CSV with every frame time, and the summary shows on the Saves & tools "
           "page. F11 is free unless you bound it in controls.txt.", "RFOM_BENCH_KEY",
           { {"F11", ""}, {"F6", "F6"}, {"F5", "F5"}, {"Off", "off"} });
    lx_add(0, "benchclock", "Benchmark fixed clock",
           "Starts the game clock at the same date and time in every benchmark run, so runs compare better. Only affects Run benchmark.", "PORT_BENCH_FIXED_CLOCK",
           { {"Off", ""}, {"On", "1"} });
    lx_add(0, "benchwarm", "Benchmark warm-up",
           "Leaves the first seconds of a benchmark out of the results while the level settles after loading.", "RFOM_BENCH_WARMUP",
           { {"Off  (0 s)", ""}, {"5 s", "5"}, {"10 s", "10"}, {"20 s", "20"} });
    lx_add(0, "winremember", "Remember window position",
           "Windowed mode: the game reopens where you last left its window (and at that size), while the window "
           "size and monitor settings stay the same and the spot is still on a screen (window_pos.txt). Off: centred.",
           "RSX_WINDOW_REMEMBER", { {"On", ""}, {"Off  (always centred)", "0"} });
    // "CONTROLLER BUTTONS" options
    lx_add(2, "pad_disconnect_pause", "Pause when the controller disconnects",
           "Pauses the game and shows a message when the controller you play with is unplugged or runs out of battery. "
           "Reconnect it, or press Enter, to continue.", "RFOM_PAD_DISCONNECT_PAUSE", on_def);
    lx_add(2, "pad_southpaw", "Swap sticks  (southpaw)", "Left stick looks, right stick moves.", "PAD_SOUTHPAW",
           { {"Off", ""}, {"On", "1"} });
    lx_add(2, "p1pad", "Controller to play with",
           "With several controllers connected, which one is player 1 (in the order Windows connected them). "
           "Automatic: the controller you used last (in local co-op: the first one connected). Needs "
           "Controller support = SDL3 (the default); with XInput the first one is used. Pros: "
           "pick your pad without unplugging the others. Cons: the number can change when controllers reconnect.",
           "PAD_P1_CONTROLLER",
           { {"Automatic", ""}, {"Controller 1", "1"}, {"Controller 2", "2"}, {"Controller 3", "3"},
             {"Controller 4", "4"} });
    // Local co-op (cellPad.c pad_coop_init): the game's own split-screen; ports 1-3 are the extra controllers
    lx_add(2, "coop", "Local co-op  (split-screen)",
           "On: a second controller can be player 2: press START on it to join (see the README, \"Local "
           "co-op\"). Off: one player, however many controllers are connected (also when DSX, DS4Windows or "
           "Steam Input adds a virtual copy of your controller); player 1 is the controller you used last.",
           "PAD_COOP", { {"Off", "0"}, {"On", "1"} });
    lx_add(2, "p2pad", "Player 2 controller",
           "Which controller is player 2 when Local co-op is On. Automatic takes the next one found. Needs "
           "Controller support = SDL3 (the default).",
           "PAD_P2_CONTROLLER", { {"Automatic", ""}, {"Controller 1", "1"}, {"Controller 2", "2"},
                                  {"Controller 3", "3"}, {"Controller 4", "4"}, {"Controller 5", "5"},
                                  {"Controller 6", "6"}, {"Controller 7", "7"}, {"Controller 8", "8"} });
    static const char* keys[] = { "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS", "BACK", "START" };
    static const char* names[] = { "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Left stick click", "Right stick click",
                                   "View", "Menu" };
    for (int i = 0; i < 12; i++) {
        std::vector<Choice> ch = { { "Default", "" } };
        for (int j = 0; j < 12; j++) {
            if (j == i) continue;
            char* l = (char*)malloc(48); snprintf(l, 48, "Acts as %s", names[j]);
            ch.push_back({ l, keys[j] });
        }
        char* key = (char*)malloc(24); snprintf(key, 24, "padmap_%s", keys[i]);
        for (char* c = key; *c; c++) *c = (char)tolower((unsigned char)*c);
        char* env = (char*)malloc(24); snprintf(env, 24, "PAD_MAP_%s", keys[i]);
        char* title = (char*)malloc(48); snprintf(title, 48, "Button %s", names[i]);
        lx_add(2, key, title,
               "What this controller button does in game (Xbox names; a PlayStation pad through Steam Input / DS4Windows "
               "maps the same way). Swapping two buttons needs both rows. Also in game: F10 > More PC Options > "
               "Controller layout.", env, std::move(ch));
    }
    lx_add(6, "hdui", "HD UI pack",
           "Loads the AI-upscaled menu / HUD textures from mods\\hd_ui, made on this PC from your game files by "
           "Saves & tools > Create HD UI pack. Missing or damaged files fall back to the game's own textures. "
           "Experimental.",
           "RSX_HD_UI", { {"Off", ""}, {"On  (mods\\hd_ui)", "1"} });
    lx_add(6, "texhd", "HD world textures (textures_hd)",
           "Loads AI-upscaled (2x) level textures from textures_hd\\world, made on this PC from your game files with "
           "HDUIPack.exe --world (about 2-3 hours on the CPU). Missing or damaged files fall back to the game's own "
           "textures. Off is the PS3 look.",
           "RSX_TEXTURES_HD", { {"Off  (PS3 original)", ""}, {"On  (textures_hd)", "1"} });
    // "ONLINE PLAY" (Multiplayer page). Off by default: offline, the game's network calls get the offline
    // answers exactly as before. On: real sockets, net_hosts.txt and the community server's TLS root
    // (main.cpp online_setup).
    lx_add(0, "online", "Online play",
           "Lets the game's Online menu reach a community server (default r1.rfom.online, run by a fan, not Sony): "
           "sign in, find, create and join custom games. Your player name is in online.txt (a random one if empty; "
           "never your Windows name). The server sees your IP address and player name. Off: the game stays offline, "
           "as before.", "PS3_NET_ONLINE", { {"Off", ""}, {"On", "1"} });
    // cellPad.c RFOM_MP_PAUSE_KEYS: experimental (the game has no pause flag readable in online matches; Esc is followed)
    lx_add(0, "mp_pause_keys", "Pause menu keys in matches",
           "Experimental. In an online match the pause menu ignores the keyboard (the match keeps running). On: Esc "
           "opens it, WASD / arrows move, Enter selects, Backspace goes back, Esc closes. After Resume, move the mouse "
           "once before walking. Only with Online play on; a controller works either way.", "RFOM_MP_PAUSE_KEYS",
           { {"Off", ""}, {"On  (experimental)", "1"} });
    lx_add(0, "net_trace", "Log network traffic",
           "Writes every packet sent and received to the game log (logs\\run.log). Useful when a connection fails; "
           "it makes the log large, so leave it off for normal play. Only with Online play on.", "PS3_NET_TRACE",
           { {"Off", ""}, {"On", "1"} });
}

// ---- online (Multiplayer page) ---------------------------------------------------------------------
// online.txt holds the psnr server and the player name; net_hosts.txt maps the game's hardcoded Sony
// hostnames to a community server. Both are plain text so they can be edited here or by hand.
static std::string lx_online_path()   { return path_of("online.txt"); }
static std::string lx_hosts_path()    { return path_of("net_hosts.txt"); }

// first "key = value" whose key matches, "" if absent
static std::string lx_online_value(const char* key)
{
    FILE* f = fopen(lx_online_path().c_str(), "r");
    if (!f) return {};
    char line[512]; std::string out;
    while (out.empty() && fgets(line, sizeof line, f)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\r' || *p == '\n' || !*p) continue;
        char* eq = strchr(p, '=');
        if (!eq) continue;
        std::string k(p, eq);
        while (!k.empty() && (k.back() == ' ' || k.back() == '\t')) k.pop_back();
        if (_stricmp(k.c_str(), key)) continue;
        std::string v(eq + 1);
        const size_t nl = v.find_first_of("\r\n");
        if (nl != std::string::npos) v.resize(nl);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) v.erase(v.begin());
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
        out = v;
    }
    fclose(f);
    return out;
}

// a value that goes into settings.bat inside set "K=V": nothing that could end the quotes or run a command
static bool lx_bat_safe(const std::string& v)
{
    for (unsigned char c : v)
        if (!(isalnum(c) || c == '-' || c == '_' || c == '.' || c == ':')) return false;
    return !v.empty() && v.size() < 128;
}

static void lx_write_if_missing(const std::string& path, const char* text)
{
    if (GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    fputs(text, f);
    fclose(f);
}

static const char* kOnlineTxt =
    "# Resistance: Fall of Man -- online settings (Multiplayer page).\r\n"
    "# One key=value per line; '#' starts a comment. Only used with Online play on.\r\n"
    "#\r\n"
    "# server: a psnr server (host or host:port). Only games that matchmake through\r\n"
    "#   sceNpMatching2 use it; Resistance has its own Medius stack, so leave this\r\n"
    "#   empty and use net_hosts.txt to reach a community server instead.\r\n"
    "# id: the player name other players see (3-16 letters, digits, '-' or '_',\r\n"
    "#   starting with a letter). Empty: a random name is picked on the first online\r\n"
    "#   start and kept in online_id.txt.\r\n"
    "\r\n"
    "server=\r\n"
    "id=\r\n";

static const char* kHostsTxt =
    "# Resistance: Fall of Man -- hostname overrides (Multiplayer page).\r\n"
    "# One \"hostname ip\" per line ('hostname=ip' also works); '#' starts a comment.\r\n"
    "# With Online play on, the game points PS3_NET_HOSTS at this file, so entries apply\r\n"
    "# to the game's own DNS lookups -- no Administrator edit of the Windows hosts file.\r\n"
    "#\r\n"
    "# These are the Sony hostnames the front end connects to. They no longer\r\n"
    "# answer, so each one is mapped to the community server, r1.rfom.online.\r\n"
    "# The address can be an IP or a domain name; for your own server on this PC\r\n"
    "# use 127.0.0.1.\r\n"
    "\r\n"
    "resistance.ps3.online.scea.com            r1.rfom.online\r\n"
    "resistance.online.scee.com                r1.rfom.online\r\n"
    "resistance-muis.scej-online.jp            r1.rfom.online\r\n"
    "resistance-prod-muis.pdonline.scek.co.kr  r1.rfom.online\r\n"
    "rfom.rt.au.playstation.com                r1.rfom.online\r\n"
    "blob128.scea.com                          r1.rfom.online\r\n";

static void lx_edit_text(const std::string& path, const char* skeleton)
{
    lx_write_if_missing(path, skeleton);
    ShellExecuteA(g_hw, "open", "notepad.exe", path.c_str(), NULL, SW_SHOWNORMAL);
}

static void lx_write_bat(FILE* f)
{
    bool online = false;
    for (auto& o : g_lx) {
        if (g_set[o.si].nobat) continue;
        const char* v = g_set[o.si].choices[g_set[o.si].sel].value;
        if (!strcmp(o.env, "PS3_NET_ONLINE") && *v) online = true;
        if (*v) fprintf(f, "set \"%s=%s\"\n", o.env, v);
    }
    // online.txt is the Multiplayer page's server / player name; offline it changes nothing.
    if (online) {
        const std::string srv = lx_online_value("server"), id = lx_online_value("id");
        if (lx_bat_safe(srv)) fprintf(f, "set \"PSNR_SERVER=%s\"\n", srv.c_str());
        if (lx_bat_safe(id))  fprintf(f, "set \"PS3_NP_ONLINE_ID=%s\"\n", id.c_str());
    }
}
static const char* lx_val(const char* key)
{
    for (auto& s : g_set) if (!strcmp(s.key, key)) return s.choices[s.sel].value;
    return "";
}

// ---- saves -----------------------------------------------------------------------------------------
static std::string lx_save_dir()
{
    bool ex = false; std::string p = saves_folder(&ex);
    return ex ? p : p + "\\dev_hdd0\\home\\00000001\\savedata";
}
// next to dev_hdd0 (Saved Games\Resistance Fall of Man, or gamedata when portable), so it survives a reinstall
static std::string lx_backup_root()
{
    std::string sd = lx_save_dir();
    const std::string tail = "\\dev_hdd0\\home\\00000001\\savedata";
    if (sd.size() > tail.size()) sd.resize(sd.size() - tail.size());
    return sd + "\\save_backups";
}
struct LxEntry { std::string name, title; ULONGLONG newest = 0, bytes = 0; int files = 0; };
static void lx_scan(const std::string& dir, LxEntry& e)
{
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { lx_scan(dir + "\\" + fd.cFileName, e); continue; }
        const ULONGLONG t = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        e.newest = std::max(e.newest, t);
        e.bytes += ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        e.files++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
}
// PARAM.SFO: SUB_TITLE (or TITLE) of a PS3 save
static std::string lx_sfo_title(const std::string& dir)
{
    FILE* f = fopen((dir + "\\PARAM.SFO").c_str(), "rb");
    if (!f) return "";
    std::vector<unsigned char> b(65536);
    const size_t n = fread(b.data(), 1, b.size(), f); fclose(f);
    if (n < 20 || memcmp(b.data(), "\0PSF", 4)) return "";
    auto u32 = [&](size_t o) { return o + 4 <= n ? (unsigned)b[o] | b[o + 1] << 8 | b[o + 2] << 16 | (unsigned)b[o + 3] << 24 : 0u; };
    auto u16 = [&](size_t o) { return o + 2 <= n ? (unsigned)(b[o] | b[o + 1] << 8) : 0u; };
    const unsigned kt = u32(8), dt = u32(12), cnt = u32(16);
    std::string sub, title;
    for (unsigned i = 0; i < cnt && i < 64; i++) {
        const size_t ent = 20 + i * 16;
        const size_t ko = kt + u16(ent), dof = dt + u32(ent + 12), len = u32(ent + 4);
        if (ko >= n || dof + len > n) continue;
        const char* k = (const char*)&b[ko];
        std::string v((const char*)&b[dof], strnlen((const char*)&b[dof], len));
        if (!strcmp(k, "SUB_TITLE")) sub = v; else if (!strcmp(k, "TITLE")) title = v;
    }
    return !sub.empty() ? sub : title;
}
static std::vector<LxEntry> lx_list(const std::string& root, bool saves)
{
    std::vector<LxEntry> out;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((root + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
        LxEntry e; e.name = fd.cFileName;
        lx_scan(root + "\\" + e.name, e);
        if (saves) e.title = lx_sfo_title(root + "\\" + e.name);
        out.push_back(e);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [&](const LxEntry& a, const LxEntry& b) { return saves ? a.name < b.name : a.name > b.name; });
    return out;
}
static bool lx_copy_tree(const std::string& from, const std::string& to)
{
    CreateDirectoryA(to.c_str(), NULL);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((from + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = true;
    do {
        if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
        const std::string a = from + "\\" + fd.cFileName, b = to + "\\" + fd.cFileName;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ok = lx_copy_tree(a, b) && ok;
        else ok = CopyFileA(a.c_str(), b.c_str(), FALSE) && ok;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return ok;
}
static void lx_delete_tree(const std::string& dir)
{
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
            const std::string p = dir + "\\" + fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) lx_delete_tree(p);
            else { SetFileAttributesA(p.c_str(), FILE_ATTRIBUTE_NORMAL); DeleteFileA(p.c_str()); }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryA(dir.c_str());
}
// a backup is save_backups\<YYYY-MM-DD_HHMMSS>_<kind>\<the savedata folders>; kind = auto / manual / before-restore
static std::string lx_backup(const char* kind)
{
    LxEntry cur; lx_scan(lx_save_dir(), cur);
    if (!cur.files) return "";
    SHCreateDirectoryExA(NULL, lx_backup_root().c_str(), NULL);
    SYSTEMTIME t; GetLocalTime(&t);
    char name[96];
    snprintf(name, sizeof name, "%04u-%02u-%02u_%02u%02u%02u_%s", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, kind);
    const std::string dst = lx_backup_root() + "\\" + name;
    if (!lx_copy_tree(lx_save_dir(), dst)) { lx_delete_tree(dst); return ""; }
    return name;
}

// RPCS3 import staging: savedata\.pcimport\<slot>.tmp (the copy) and <slot>.old (the replaced save). The game and
// the saves list skip folders starting with '.', so a leftover never shows as a slot. A run that died mid-swap is
// finished here: <slot> missing + <slot>.old = put the original back; <slot>.old next to the new <slot> = only the
// delete was missed; a .tmp is always an incomplete copy. Returns the originals that could not be moved back.
static std::string lx_import_recover()
{
    const std::string sd = lx_save_dir(), st = sd + "\\.pcimport";
    std::vector<std::string> names;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((st + "\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    do { if (strcmp(fd.cFileName, ".") && strcmp(fd.cFileName, "..")) names.push_back(fd.cFileName); } while (FindNextFileA(h, &fd));
    FindClose(h);
    std::string stuck;
    for (auto& n : names) {
        const std::string p = st + "\\" + n;
        const bool is_old = n.size() > 4 && !_stricmp(n.c_str() + n.size() - 4, ".old");
        if (!is_old) { lx_delete_tree(p); continue; }
        const std::string dst = sd + "\\" + n.substr(0, n.size() - 4);
        if (GetFileAttributesA(dst.c_str()) != INVALID_FILE_ATTRIBUTES) lx_delete_tree(p);
        else if (!MoveFileExA(p.c_str(), dst.c_str(), 0)) stuck += "  " + p + "\n";
    }
    RemoveDirectoryA(st.c_str());   // only goes when empty
    return stuck;
}
// before Play: back up when the saves changed since the newest backup; keep the newest N automatic ones
static void lx_auto_backup()
{
    lx_import_recover();
    const char* v = lx_val("savebackup");
    if (!strcmp(v, "0")) return;
    const int keep = *v ? std::max(1, atoi(v)) : 10;
    LxEntry cur; lx_scan(lx_save_dir(), cur);
    if (!cur.files) return;
    auto bk = lx_list(lx_backup_root(), false);
    for (auto& b : bk) if (b.newest >= cur.newest && b.files == cur.files && b.bytes == cur.bytes) return;   // unchanged
    lx_backup("auto");
    bk = lx_list(lx_backup_root(), false);      // newest first
    int n = 0;
    for (auto& b : bk) {
        if (b.name.size() < 5 || b.name.compare(b.name.size() - 5, 5, "_auto") != 0) continue;
        if (++n > keep) lx_delete_tree(lx_backup_root() + "\\" + b.name);
    }
}
// ---- mods list (mods\order.txt, read by the game's mods layer: rfom_mods.cpp, ps3emu/port_pc_extras.h pcx_mod_rank)
// Listed in the order they are applied (a later mod wins a file both replace). Folders order.txt does not
// name follow alphabetically; '_' / '-' at the start of a folder name still disables it (older layout).
struct LxMod { std::string name; bool on = true, legacy_off = false; };
static std::string lx_mods_root() { return path_of("mods"); }
static std::vector<LxMod> lx_mods_load()
{
    std::vector<std::pair<std::string, bool>> lines;     // name, disabled
    if (FILE* f = fopen((lx_mods_root() + "\\order.txt").c_str(), "r")) {
        char b[512];
        while (fgets(b, sizeof b, f)) {
            std::string l = b;
            l.erase(0, l.find_first_not_of(" \t"));
            l.erase(l.find_last_not_of(" \t\r\n") + 1);
            if (l.empty() || l[0] == '#') continue;
            const bool dis = l[0] == '-';
            lines.push_back({ dis ? l.substr(1) : l, dis });
        }
        fclose(f);
    }
    std::vector<std::pair<size_t, LxMod>> v;
    for (auto& e : lx_list(lx_mods_root(), false)) {
        // not mods: the HD UI pack folder (Advanced > HD UI pack) and caches
        if (!_stricmp(e.name.c_str(), "hd_ui") || e.name[0] == '.') continue;
        LxMod m; m.name = e.name;
        m.legacy_off = m.name[0] == '_' || m.name[0] == '-';
        size_t pos = (size_t)1 << 30;
        for (size_t i = 0; i < lines.size(); i++)
            if (!_stricmp(lines[i].first.c_str(), m.name.c_str())) { pos = i; m.on = !lines[i].second; break; }
        if (m.legacy_off) m.on = false;
        v.push_back({ pos, m });
    }
    std::sort(v.begin(), v.end(), [](const std::pair<size_t, LxMod>& a, const std::pair<size_t, LxMod>& b) {
        return a.first != b.first ? a.first < b.first : _stricmp(a.second.name.c_str(), b.second.name.c_str()) < 0; });
    std::vector<LxMod> out;
    for (auto& p : v) out.push_back(p.second);
    return out;
}
static bool lx_mods_save(const std::vector<LxMod>& mods)
{
    FILE* f = fopen((lx_mods_root() + "\\order.txt").c_str(), "w");
    if (!f) return false;
    fprintf(f, "# Mods in the order they are applied: a later mod wins a file both replace. \"-Name\" = off.\n"
               "# Written by the launcher (Saves & tools > Mods); folders not listed here come last, alphabetically.\n");
    for (auto& m : mods) if (!m.legacy_off) fprintf(f, "%s%s\n", m.on ? "" : "-", m.name.c_str());
    fclose(f);
    return true;
}

static std::vector<LxEntry> g_lx_saves, g_lx_backups;
static std::vector<LxMod> g_lx_mods;
static DWORD g_lx_loaded = 0;
static void lx_refresh(bool force)
{
    if (!force && g_lx_loaded && GetTickCount() - g_lx_loaded < 3000) return;
    g_lx_loaded = GetTickCount();
    lx_import_recover();
    g_lx_saves = lx_list(lx_save_dir(), true);
    g_lx_backups = lx_list(lx_backup_root(), false);
    g_lx_mods = lx_mods_load();
}

// ---- RPCS3 import ---------------------------------------------------------------------------------
static std::string lx_pick_folder(const wchar_t* title)
{
    std::string out;
    const HRESULT ci = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* d = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) {
        DWORD o = 0;
        d->GetOptions(&o);
        d->SetOptions(o | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        d->SetTitle(title);
        IShellItem* it = nullptr;
        if (SUCCEEDED(d->Show(g_hw)) && SUCCEEDED(d->GetResult(&it))) {
            PWSTR w = nullptr;
            if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &w))) {
                char b[MAX_PATH * 4];
                if (WideCharToMultiByte(CP_ACP, 0, w, -1, b, sizeof b, NULL, NULL) > 0) out = b;
                CoTaskMemFree(w);
            }
            it->Release();
        }
        d->Release();
    }
    if (SUCCEEDED(ci)) CoUninitialize();
    while (out.size() > 3 && out.back() == '\\') out.pop_back();
    return out;
}
static const char* const k_lx_ids[] = { LX_TITLE_IDS, nullptr };
static bool lx_read_file(const std::string& p, std::vector<unsigned char>& b)
{
    FILE* f = fopen(p.c_str(), "rb");
    if (!f) return false;
    b.resize(65536);
    b.resize(fread(b.data(), 1, b.size(), f));
    fclose(f);
    return !b.empty();
}
// the title ID this copy of the game saves under: the game's PARAM.SFO, else the saves already there
static std::string lx_local_id()
{
    std::vector<unsigned char> b;
    char id[32];
    if (lx_read_file(gf_path("PS3_GAME\\PARAM.SFO"), b) && pcx_sfo_get(b.data(), b.size(), "TITLE_ID", id, sizeof id) && strlen(id) == 9) return id;
    for (const char* p : { "game\\PS3_GAME\\PARAM.SFO", "gamefiles\\PS3_GAME\\PARAM.SFO", "PS3_GAME\\PARAM.SFO", "game\\PARAM.SFO" })
        if (lx_read_file(path_of(p), b) && pcx_sfo_get(b.data(), b.size(), "TITLE_ID", id, sizeof id) && strlen(id) == 9) return id;
    for (auto& e : lx_list(lx_save_dir(), false))
        if (pcx_title_match(e.name.c_str(), k_lx_ids)) return e.name.substr(0, 9);
    return k_lx_ids[0];
}
static void lx_import_rpcs3()
{
    const std::string pick = lx_pick_folder(L"Pick the RPCS3 folder (or its dev_hdd0 or savedata folder)");
    if (pick.empty()) return;
    const std::string left = lx_import_recover();
    if (!left.empty()) {
        MessageBoxA(g_hw, ("An earlier import left these saved games aside and they could not be moved back yet (in use?):\n\n" +
                           left + "\nClose the game and try again.").c_str(), "Import saves from RPCS3", MB_OK | MB_ICONWARNING);
        return;
    }
    std::string src;
    for (const char* sub : { "\\dev_hdd0\\home\\00000001\\savedata", "\\home\\00000001\\savedata", "\\00000001\\savedata", "\\savedata", "" }) {
        const DWORD a = GetFileAttributesA((pick + sub).c_str());
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY)) { src = pick + sub; break; }
    }
    const std::string local = lx_local_id(), sd = lx_save_dir();
    struct Item { std::string from, to, title; bool local; ULONGLONG mtime; };
    std::vector<Item> items;
    std::string list, skipped;
    for (auto& e : lx_list(src, true)) {
        if (!pcx_title_match(e.name.c_str(), k_lx_ids)) continue;
        WIN32_FILE_ATTRIBUTE_DATA fa;
        if (!GetFileAttributesExA((src + "\\" + e.name + "\\PARAM.SFO").c_str(), GetFileExInfoStandard, &fa)) continue;
        char to[260];
        Item it{ e.name, pcx_save_retarget(e.name.c_str(), k_lx_ids, local.c_str(), to, sizeof to) ? std::string(to) : e.name,
                 e.title, !_strnicmp(e.name.c_str(), local.c_str(), 9),
                 ((ULONGLONG)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime };
        // two regions' saves of the same slot: keep this copy's region, else the newer one
        bool dup = false;
        for (auto& o : items) {
            if (_stricmp(o.to.c_str(), it.to.c_str())) continue;
            if (pcx_import_prefer(it.local, it.mtime, o.local, o.mtime)) std::swap(o, it);   // o = the winner
            skipped += "  " + it.from + "  (same slot as " + o.from + ")\n";
            dup = true;
            break;
        }
        if (!dup) items.push_back(it);
    }
    for (auto& it : items) {
        const bool exists = GetFileAttributesA((sd + "\\" + it.to).c_str()) != INVALID_FILE_ATTRIBUTES;
        list += "  " + (it.title.empty() ? it.from : it.title + "  (" + it.from + ")") + (it.to != it.from ? "  -> " + it.to : "") +
                (exists ? "  [replaces yours]" : "") + "\n";
    }
    if (items.empty()) {
        MessageBoxA(g_hw, ("No Resistance: Fall of Man saved games found in\n" + (src.empty() ? pick : src) +
                           "\n\nPick the RPCS3 folder (the one with rpcs3.exe and dev_hdd0).").c_str(),
                    "Import saves from RPCS3", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (MessageBoxA(g_hw, ("Copy these saved games from RPCS3?\n\n" + list +
                           (skipped.empty() ? std::string() : "\nSkipped (another region's save of the same slot; this "
                            "copy's region or the newer one is used):\n" + skipped) +
                           "\nYour current saves are backed up first "
                           "(\"before-import\"). Don't do this while the game is running.").c_str(),
                    "Import saves from RPCS3", MB_YESNO | MB_ICONQUESTION) != IDYES) return;
    {
        LxEntry cur; lx_scan(sd, cur);
        if (cur.files && lx_backup("before-import").empty()) {
            MessageBoxA(g_hw, ("Could not back up your current saves to\n" + lx_backup_root() +
                               "\n\n(disk full, or the folder is read-only?), so nothing was imported.").c_str(),
                        "Import saves from RPCS3", MB_OK | MB_ICONERROR);
            return;
        }
    }
    SHCreateDirectoryExA(NULL, sd.c_str(), NULL);
    const std::string stage = sd + "\\.pcimport";
    CreateDirectoryA(stage.c_str(), NULL);
    int ok = 0;
    std::string stuck;
    for (auto& it : items) {
        // copy into the staging folder first; only a complete copy replaces the slot (the old one is moved
        // aside, then deleted; lx_import_recover finishes a swap a crash cut short)
        const std::string dst = sd + "\\" + it.to, tmp = stage + "\\" + it.to + ".tmp", old = stage + "\\" + it.to + ".old";
        lx_delete_tree(tmp);
        bool good = lx_copy_tree(src + "\\" + it.from, tmp);
        if (good && it.to != it.from) {
            // another region's save: its PARAM.SFO names the folder too
            std::vector<unsigned char> b;
            size_t off = 0, len = 0;
            if (lx_read_file(tmp + "\\PARAM.SFO", b) && pcx_sfo_find(b.data(), b.size(), "SAVEDATA_DIRECTORY", &off, &len) &&
                len >= 9 && !memcmp(&b[off], it.from.data(), 9)) {
                memcpy(&b[off], it.to.data(), 9);
                FILE* f = fopen((tmp + "\\PARAM.SFO").c_str(), "r+b");
                good = f && fwrite(b.data(), 1, b.size(), f) == b.size();
                if (f && fclose(f)) good = false;
            }
        }
        const bool had = GetFileAttributesA(dst.c_str()) != INVALID_FILE_ATTRIBUTES;
        if (good && had) { lx_delete_tree(old); good = MoveFileExA(dst.c_str(), old.c_str(), 0) != 0; }
        if (good && !MoveFileExA(tmp.c_str(), dst.c_str(), 0)) {
            if (had && !MoveFileExA(old.c_str(), dst.c_str(), 0)) stuck += "  " + old + "\n";   // put the original back
            good = false;
        }
        if (!good) { lx_delete_tree(tmp); continue; }
        if (had) lx_delete_tree(old);
        ok++;
    }
    RemoveDirectoryA(stage.c_str());
    if (!stuck.empty())
        MessageBoxA(g_hw, ("These saved games could not be put back after a failed copy. They are safe here (the "
                           "launcher retries on its next start), or move them back into\n" + sd +
                           "\nwithout the .old ending:\n\n" + stuck).c_str(), "Import saves from RPCS3", MB_OK | MB_ICONWARNING);
    toast(std::to_string(ok) + " of " + std::to_string(items.size()) + " saved games imported from RPCS3." +
          (ok < (int)items.size() ? " The others could not be copied; those slots were left as they were." : ""));
    lx_refresh(true);
}
static std::string lx_when(ULONGLONG ft)
{
    if (!ft) return "";
    FILETIME f = { (DWORD)ft, (DWORD)(ft >> 32) }, l; SYSTEMTIME s;
    FileTimeToLocalFileTime(&f, &l); FileTimeToSystemTime(&l, &s);
    char b[64]; snprintf(b, sizeof b, "%04u-%02u-%02u %02u:%02u", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute);
    return b;
}
static std::string lx_size(ULONGLONG b) { char s[32]; snprintf(s, sizeof s, b > 1048576 ? "%.1f MB" : "%.0f KB", b > 1048576 ? b / 1048576.0 : b / 1024.0); return s; }

// ---- benchmark ---------------------------------------------------------------------------------------
#define LX_TOOLS_KEYS "benchclock benchwarm"   // options shown on Saves & tools (launcher_cats.inc keeps them visible)

// Saves & tools > Compare last two runs (remaster, item 19): the two newest runs in logs\bench\ (a scripted run's
// RFOM_bench_<date>\ folder, else the frame-time .csv of a hotkey capture) go to tools\bench_compare.ps1 in Windows
// PowerShell, hidden, on a worker thread; it writes logs\bench\compare_latest.html, which opens when it is done.
struct LxRun { ULONGLONG when; std::string path; };
static std::vector<LxRun> lx_bench_runs()
{
    std::vector<LxRun> runs;
    std::vector<std::pair<ULONGLONG, ULONGLONG>> copied;    // size and time of each run folder's frames.csv
    const std::string dir = path_of("logs\\bench") + "\\";
    auto ft = [](const FILETIME& f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; };
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((dir + "RFOM_bench_*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
            WIN32_FILE_ATTRIBUTE_DATA a;
            if (!GetFileAttributesExA((dir + fd.cFileName + "\\frames.csv").c_str(), GetFileExInfoStandard, &a)) continue;
            runs.push_back({ ft(a.ftLastWriteTime), dir + fd.cFileName });
            copied.push_back({ ((ULONGLONG)a.nFileSizeHigh << 32) | a.nFileSizeLow, ft(a.ftLastWriteTime) });
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    h = FindFirstFileA((dir + "RFOM_bench_*.csv").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            const std::pair<ULONGLONG, ULONGLONG> k(((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow, ft(fd.ftLastWriteTime));
            // a scripted run copies its .csv into its folder (same size and time): count that run once
            if (std::find(copied.begin(), copied.end(), k) == copied.end()) runs.push_back({ k.second, dir + fd.cFileName });
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    std::sort(runs.begin(), runs.end(), [](const LxRun& a, const LxRun& b) { return a.when > b.when; });
    return runs;
}
static volatile LONG g_lx_cmp_busy = 0;
struct LxCmpJob { std::string cl, html, log; };
static DWORD WINAPI lx_compare_thread(LPVOID p)
{
    LxCmpJob* j = (LxCmpJob*)p;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE lf = CreateFileA(j->log.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi = {};
    if (lf != INVALID_HANDLE_VALUE) { si.dwFlags = STARTF_USESTDHANDLES; si.hStdOutput = si.hStdError = lf; }
    bool ran = false;
    if (CreateProcessA(NULL, &j->cl[0], NULL, NULL, lf != INVALID_HANDLE_VALUE, CREATE_NO_WINDOW, NULL, g_dir, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 15 * 60 * 1000);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        ran = true;
    }
    if (lf != INVALID_HANDLE_VALUE) CloseHandle(lf);
    if (GetFileAttributesA(j->html.c_str()) != INVALID_FILE_ATTRIBUTES) {
        CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        ShellExecuteA(NULL, "open", j->html.c_str(), NULL, NULL, SW_SHOWNORMAL);
        CoUninitialize();
    } else {
        std::string msg;
        if (FILE* f = fopen(j->log.c_str(), "r")) { char b[512]; while (fgets(b, sizeof b, f)) msg += b; fclose(f); }
        if (msg.size() > 1200) msg = "..." + msg.substr(msg.size() - 1200);
        MessageBoxA(NULL, ((ran ? "The comparison did not finish.\n\n" : "Could not start Windows PowerShell.\n\n") + msg).c_str(),
                    "Compare last two runs", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
    }
    delete j;
    InterlockedExchange(&g_lx_cmp_busy, 0);
    return 0;
}
static const char* lx_val(const char* key);
static void lx_bench_compare()
{
    const std::vector<LxRun> runs = lx_bench_runs();
    if (runs.size() < 2) {
        MessageBoxA(g_hw, "Run the benchmark at least twice first. This compares your two newest results.",
                    "Compare last two runs", MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (InterlockedCompareExchange(&g_lx_cmp_busy, 1, 0)) { toast("Already comparing. The report opens when it is ready."); return; }
    char root[MAX_PATH];
    if (!GetEnvironmentVariableA("SystemRoot", root, MAX_PATH)) strcpy(root, "C:\\Windows");
    const char* warm = lx_val("benchwarm");
    LxCmpJob* j = new LxCmpJob;
    j->html = path_of("logs\\bench\\compare_latest.html");
    j->log = path_of("logs\\bench\\compare_latest.log");
    DeleteFileA(j->html.c_str());
    j->cl = "\"" + std::string(root) + "\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoProfile -ExecutionPolicy Bypass -File \"" +
            path_of("tools\\bench_compare.ps1") + "\" \"" + runs[1].path + "\" \"" + runs[0].path + "\" -WarmupSec " +
            (*warm ? warm : "5") + " -Html \"" + j->html + "\"";
    HANDLE t = CreateThread(NULL, 0, lx_compare_thread, j, 0, NULL);
    if (!t) { delete j; InterlockedExchange(&g_lx_cmp_busy, 0); toast("Could not start the comparison."); return; }
    CloseHandle(t);
    toast("Comparing the last two benchmark runs. The report opens when it is ready.");
}

static std::string lx_last_bench()
{
    WIN32_FIND_DATAA fd; std::string best; FILETIME bt = {};
    HANDLE h = FindFirstFileA(path_of("logs\\bench\\RFOM_bench_*.txt").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return "";
    do { if (CompareFileTime(&fd.ftLastWriteTime, &bt) > 0) { bt = fd.ftLastWriteTime; best = fd.cFileName; } } while (FindNextFileA(h, &fd));
    FindClose(h);
    FILE* f = fopen(path_of(("logs\\bench\\" + best).c_str()).c_str(), "r");
    if (!f) return "";
    std::string avg, low, low01, stut, usd, mode, line; char b[256];
    while (fgets(b, sizeof b, f)) {
        line = b; line.erase(line.find_last_not_of("\r\n ") + 1);
        auto v = [&](const char* k) {
            if (line.compare(0, strlen(k), k) != 0) return std::string();
            const size_t s = line.find_first_not_of(' ', strlen(k));
            return s == std::string::npos ? std::string() : line.substr(s); };
        if (!v("avg fps").empty()) avg = v("avg fps");
        if (!v("1% low fps").empty()) low = v("1% low fps");
        if (!v("0.1% low fps").empty()) low01 = v("0.1% low fps");
        if (!v("stutters ").empty()) stut = v("stutters ");
        if (!v("us/draw").empty()) usd = v("us/draw");
        if (!v("mode").empty()) mode = v("mode");
    }
    fclose(f);
    std::string s = (mode == "hotkey capture" ? "Last capture (" : "Last run (") +
                    lx_when(((ULONGLONG)bt.dwHighDateTime << 32) | bt.dwLowDateTime) + "):  " + avg + " fps average,  " + low + " 1% low";
    if (!low01.empty()) s += ",  " + low01 + " 0.1% low";
    if (!stut.empty()) s += ",  " + stut + " stutters";
    if (!usd.empty()) s += ",  " + usd + " \xC2\xB5s per draw";
    return s;
}

// ---- Game files folder (port_gamefiles.h) ---------------------------------------------------------------------
// The folder with the player's copy of the game (PS3_GAME). Default <port>\gamefiles; another one is kept in
// settings.ini gamefiles= / settings.bat PORT_GAMEFILES, which run.bat (PS3_VFS_ROOT) and setup.ps1 (updates) read.
// The game also writes the PS3 hard-drive folders cache\<id> (rebuilt when missing) and game\<id> (its own data, R1:
// quick.sav and settings) there; saved games are elsewhere (lx_save_dir).
static std::string lx_gf_note()
{
    int src = PORT_GF_DEFAULT;
    const std::string gf = gf_dir(&src);
    std::string s = gf + (src == PORT_GF_ENV ? "   (from the PS3_VFS_ROOT environment variable, which wins over this setting)"
                          : src == PORT_GF_SETTING ? "" : "   (the default: Setup copied your game here)");
    if (!port_gamefiles_problem(gf, k_gf_required).empty()) s += "\nNot found or not complete: Play will not start until it is.";
    return s;
}
static void lx_gf_apply(const std::string& dir)   // dir: a checked, complete game files folder
{
    const std::string old = gf_dir(), stored = port_gamefiles_same(dir, path_of("gamefiles")) ? "" : port_gamefiles_clean(dir);
    std::string id = port_gamefiles_title_id(dir);
    if (id.size() != 9) id = k_gf_title_ids[0];
    // the game's own data on the PS3 hard drive (game\<id>): offered to the new folder when it has none, so the
    // game does not start as on a new PS3. cache\<id> is only a cache: the game fills it again.
    const std::string from = old + "\\game\\" + id, to = dir + "\\game\\" + id;
    if (!port_gamefiles_same(old, dir) && port_gamefiles_is_dir(from)) {
        LxEntry e; lx_scan(from, e);
        LxEntry t; if (port_gamefiles_is_dir(to)) lx_scan(to, t);
        if (e.files > 0 && t.files == 0) {
            const int r = MessageBoxA(g_hw, ("Copy the game's data (game\\" + id + ", " + lx_size(e.bytes) + ": its settings and "
                "the quick save) from\n" + old + "\nto the new folder?\n\nYes = copy (recommended). No = the game starts there "
                "as on a new PS3. Your saved games are not in this folder and stay where they are.").c_str(),
                "Game files folder", MB_YESNOCANCEL | MB_ICONQUESTION);
            if (r == IDCANCEL) return;
            if (r == IDYES) {
                SHCreateDirectoryExA(NULL, (dir + "\\game").c_str(), NULL);
                HCURSOR was = SetCursor(LoadCursor(NULL, IDC_WAIT));
                const bool ok = lx_copy_tree(from, to);
                SetCursor(was);
                if (!ok) {
                    lx_delete_tree(to);   // it was empty: do not leave half of it
                    MessageBoxA(g_hw, ("Could not copy " + from + " to " + to + ". Is the folder writable? Nothing was changed.").c_str(),
                                "Game files folder", MB_ICONERROR);
                    return;
                }
            }
        }
    }
    // the PS3 hard-drive folders the game expects (as Setup makes them); this also checks the folder is writable
    const std::string cache = dir + "\\cache\\" + id, gdata = dir + "\\game\\" + id + "\\USRDIR";
    SHCreateDirectoryExA(NULL, cache.c_str(), NULL); SHCreateDirectoryExA(NULL, gdata.c_str(), NULL);
    if (!port_gamefiles_is_dir(cache) || !port_gamefiles_is_dir(gdata)) {
        MessageBoxA(g_hw, ("The game writes to its game files folder (cache\\" + id + ", game\\" + id + "), but this one is not "
                           "writable:\n" + dir + "\n\nPick a folder you can write to. Nothing was changed.").c_str(),
                    "Game files folder", MB_ICONERROR);
        return;
    }
    g_gamefiles = stored;
    if (!save_settings()) { MessageBoxA(g_hw, "Could not write settings.ini / settings.bat.", "Game files folder", MB_ICONERROR); return; }
    int src = PORT_GF_DEFAULT; gf_dir(&src);
    if (src == PORT_GF_ENV)
        MessageBoxA(g_hw, "Saved. But PS3_VFS_ROOT is set in your environment, and it wins over this setting: remove it "
                          "(Windows: Edit environment variables) to use the folder picked here.", "Game files folder", MB_ICONWARNING);
    toast(stored.empty() ? "Game files: the default folder (gamefiles)." : "Game files folder: " + stored);
}
static void lx_gf_pick()
{
    const std::string pick = lx_pick_folder(L"Pick your game files folder (the one with PS3_GAME in it)");
    if (pick.empty()) return;
    const std::string dir = port_gamefiles_normalize(pick);
    const std::string bad_path = port_gamefiles_same(dir, path_of("gamefiles")) ? "" : port_gamefiles_path_problem(dir);
    const std::string bad = !bad_path.empty() ? bad_path : port_gamefiles_problem(dir, k_gf_required);
    if (!bad.empty()) { MessageBoxA(g_hw, (bad + "\n\nNothing was changed.").c_str(), "Game files folder", MB_ICONERROR); return; }
    const std::string id = port_gamefiles_title_id(dir);
    bool known = false;
    for (const char* const* k = k_gf_title_ids; *k; k++) known = known || id == *k;
    if (!known) {
        std::string want;
        for (const char* const* k = k_gf_title_ids; *k; k++) { if (!want.empty()) want += " / "; want += *k; }
        if (MessageBoxA(g_hw, ("This copy of the game is " + (id.empty() ? std::string("of an unknown version") : id) +
                               ", but the port is made for " + want + " (the versions Setup checks). Use it anyway?").c_str(),
                        "Game files folder", MB_YESNO | MB_ICONWARNING) != IDYES) return;
    }
    lx_gf_apply(dir);
}
static void lx_gf_default()
{
    const std::string def = path_of("gamefiles");
    if (!port_gamefiles_problem(def, k_gf_required).empty()) {
        if (MessageBoxA(g_hw, ("The default folder has no complete copy of the game:\n" + def + "\n\nUse it anyway? Play will not "
                               "start until Setup copies your game there (or you pick a folder again).").c_str(),
                        "Game files folder", MB_YESNO | MB_ICONWARNING) != IDYES) return;
        g_gamefiles.clear();
        if (!save_settings()) MessageBoxA(g_hw, "Could not write settings.ini / settings.bat.", "Game files folder", MB_ICONERROR);
        else toast("Game files: the default folder (gamefiles).");
        return;
    }
    lx_gf_apply(def);
}

// Saves & tools > Export discovered shader pipelines (remaster, item 22): writes the pipelines this PC's game has
// built to shadercache\\my_pso_seed_r1.txt in the format of the shipped list (shaderseed\\pso_seed_r1.txt): shader identifiers and render state only, no shader
// code or game data. Testers on later chapters send the file in; nothing is uploaded.
static void lx_seed_export()
{
    const std::string out = path_of("shadercache\\my_pso_seed_r1.txt"), log = path_of("logs\\export_pipelines.log");
    CreateDirectoryA(path_of("logs").c_str(), NULL);
    std::string cl = "cmd.exe /c \"powershell -NoProfile -ExecutionPolicy Bypass -File \"" + path_of("tools\\export_pso_seed_r1.ps1") + "\" > \"" +
                     log + "\" 2>&1\"";
    STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi = {};
    HCURSOR was = SetCursor(LoadCursor(NULL, IDC_WAIT));
    DWORD code = 2;
    if (CreateProcessA(NULL, &cl[0], NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 180000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    }
    SetCursor(was);
    std::string msg;
    if (FILE* f = fopen(log.c_str(), "r")) { char b[512]; while (fgets(b, sizeof b, f)) msg += b; fclose(f); }
    if (msg.size() > 1500) msg = "..." + msg.substr(msg.size() - 1500);
    const bool ok = code == 0 && GetFileAttributesA(out.c_str()) != INVALID_FILE_ATTRIBUTES;
    MessageBoxA(g_hw, ((ok ? "Exported to\n" + out + "\n\nSend this file to the port's testers (for example with a bug report). "
                             "It holds shader identifiers and render state only. Nothing was uploaded.\n\n"
                           : std::string("Nothing was exported.\n\n")) + msg).c_str(),
                "Export discovered shader pipelines", MB_OK | (ok ? MB_ICONINFORMATION : MB_ICONWARNING));
    if (ok) ShellExecuteA(g_hw, "open", "explorer.exe", ("/select,\"" + out + "\"").c_str(), NULL, SW_SHOWNORMAL);
}

// Saves & tools > Verify game files (remaster, item 21): tools\\verify_gamefiles.ps1 checks the game files folder
// against tools\\gamefiles_sha256.txt (SHA-256 and size of every file of a known-good dump). Read-only, in its own
// console window (it takes minutes); nothing is changed or uploaded.
static void lx_verify_gamefiles()
{
    std::string cl = "cmd.exe /c \"title Verify game files & powershell -NoProfile -ExecutionPolicy Bypass -File \"" +
                     path_of("tools\\verify_gamefiles.ps1") + "\" -GameFiles \"" + gf_dir() + "\" & echo. & pause\"";
    STARTUPINFOA si = { sizeof si }; PROCESS_INFORMATION pi = {};
    if (CreateProcessA(NULL, &cl[0], NULL, NULL, FALSE, CREATE_NEW_CONSOLE, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    } else MessageBoxA(g_hw, "Could not start PowerShell to check the game files.", "Verify game files", MB_ICONERROR);
}

enum { BT_X_BACKUP = 100, BT_X_OPEN_SAVES, BT_X_OPEN_BACKUPS, BT_X_BENCH, BT_X_BENCH_LOGS, BT_X_RESTORE, BT_X_DELETE,
       BT_X_IMPORT, BT_X_MOD_UP, BT_X_MOD_DOWN, BT_X_MOD_TOGGLE, BT_X_OPEN_MODS, BT_X_HDUI_MAKE, BT_X_HDUI_REMOVE,
       BT_X_GF_PICK, BT_X_GF_DEFAULT, BT_X_GF_OPEN, BT_X_ONLINE_TXT, BT_X_HOSTS_TXT, BT_X_SEED_EXPORT, BT_X_GF_VERIFY,
       BT_X_BENCH_CMP };

static void lx_online_controls(float x, float& y, float w)
{
    y += SF(26);
    Widget& b1 = add(W_BUTTON, RectF(x, y, SF(190), SF(38)), BT_X_ONLINE_TXT);
    b1.title = "Edit online.txt";
    b1.help = "Your player name (id=).";
    Widget& b2 = add(W_BUTTON, RectF(x + SF(202), y, SF(210), SF(38)), BT_X_HOSTS_TXT);
    b2.title = "Edit net_hosts.txt";
    b2.help = "Which server the game connects to (default r1.rfom.online).";
    y += SF(56);

    std::string id = lx_online_value("id");
    if (id.empty()) {   // the random name np_psnr_setup saved on an earlier online start
        if (FILE* f = fopen(path_of("online_id.txt").c_str(), "r")) {
            char line[64] = "";
            if (fgets(line, sizeof line, f)) { id = line; id.erase(id.find_last_not_of(" \t\r\n") + 1); }
            fclose(f);
        }
    }
    std::string note = "Player name: " + (id.empty() ? std::string("picked at random on the first online start") : id) + ".";
    deco(D_NOTE, RectF(x, y, w, SF(66)), note);
    y += SF(72);
}

static void lx_layout_tools(float x, float& y, float w)
{
    lx_refresh(false);
    deco(D_H1, RectF(x, y, w, SF(34)), "Saves & tools"); y += SF(36);
    deco(D_INTRO, RectF(x, y, w, SF(20)), "Back up, restore and import saved games, manage mods, choose where your game files "
                                          "are, and measure performance.");
    y += SF(40);
    deco(D_H2, RectF(x, y, w, SF(22)), "SAVED GAMES"); y += SF(30);
    if (g_lx_saves.empty()) { deco(D_NOTE, RectF(x, y, w, SF(22)), "No saved games yet."); y += SF(30); }
    for (size_t i = 0; i < g_lx_saves.size(); i++) {
        const LxEntry& e = g_lx_saves[i];
        Widget& row = add(W_ROW, RectF(x - SF(12), y, w + SF(24), SF(34)), -300 - (int)i);
        row.title = e.name; row.help = e.title.empty() ? e.name : e.title + "  (" + e.name + ")";
        deco(D_LABEL, RectF(x, y, w - SF(260), SF(34)), e.title.empty() ? e.name : e.title);
        deco(D_LABEL_DIM, RectF(x + w - SF(250), y, SF(250), SF(34)), lx_when(e.newest) + "  \xC2\xB7  " + lx_size(e.bytes));
        y += SF(36);
    }
    y += SF(8);
    Widget& b1 = add(W_BUTTON, RectF(x, y, SF(150), SF(38)), BT_X_BACKUP);
    b1.title = "Back up now"; b1.help = "Copies all saved games to save_backups (kept until you delete them).";
    Widget& b2 = add(W_BUTTON, RectF(x + SF(162), y, SF(170), SF(38)), BT_SAVES);
    b2.title = "Open save folder"; b2.help = "The game's save folder (see Display \xE2\x80\xBA Save location).";
    Widget& b3 = add(W_BUTTON, RectF(x + SF(344), y, SF(190), SF(38)), BT_X_OPEN_BACKUPS);
    b3.title = "Open backups folder"; b3.help = lx_backup_root();
    y += SF(46);
    Widget& bi = add(W_BUTTON, RectF(x, y, SF(240), SF(38)), BT_X_IMPORT);
    bi.title = "Import saves from RPCS3"; bi.help = "Pick your RPCS3 folder: copies its Resistance: Fall of Man saved games (any "
        "region) into this game's saves. Yours are backed up first; a save of the same slot is replaced.";
    y += SF(56);
    deco(D_H2, RectF(x, y, w, SF(22)), "BACKUPS"); y += SF(30);
    if (g_lx_backups.empty()) { deco(D_NOTE, RectF(x, y, w, SF(22)), "No backups yet. Play makes one automatically (Advanced page, "
                                                                     "\"Back up saves before playing\")."); y += SF(30); }
    for (size_t i = 0; i < g_lx_backups.size() && i < 40; i++) {
        const LxEntry& e = g_lx_backups[i];
        Widget& row = add(W_ROW, RectF(x - SF(12), y, w + SF(24), SF(40)), -400 - (int)i);
        row.title = e.name; row.help = "Backup " + e.name + ": " + std::to_string(e.files) + " files, " + lx_size(e.bytes) + ".";
        deco(D_LABEL, RectF(x, y, w - SF(230), SF(40)), e.name);
        Widget& r = add(W_BUTTON, RectF(x + w - SF(220), y + SF(4), SF(110), SF(32)), BT_X_RESTORE, (int)i);
        r.title = "Restore"; r.help = "Replaces your current saved games with this backup (they are backed up first).";
        Widget& d = add(W_BUTTON, RectF(x + w - SF(100), y + SF(4), SF(100), SF(32)), BT_X_DELETE, (int)i);
        d.title = "Delete"; d.help = "Deletes this backup.";
        y += SF(42);
    }
    y += SF(24);
    deco(D_H2, RectF(x, y, w, SF(22)), "MODS"); y += SF(30);
    deco(D_NOTE, RectF(x, y, w, SF(40)), std::string(strcmp(val(S_MODS), "") && strcmp(val(S_MODS), "0") ? "" :
         "Mods are off: turn on Advanced \xE2\x80\xBA Mods folder. ") +
         "Each folder in mods\\ is one mod. They are applied top to bottom: a lower one wins a file both replace.");
    y += SF(44);
    if (g_lx_mods.empty()) { deco(D_NOTE, RectF(x, y, w, SF(22)), "No mods installed (mods\\<mod name>\\USRDIR\\...)."); y += SF(30); }
    for (size_t i = 0; i < g_lx_mods.size() && i < 60; i++) {
        const LxMod& m = g_lx_mods[i];
        Widget& row = add(W_ROW, RectF(x - SF(12), y, w + SF(24), SF(40)), -500 - (int)i);
        row.title = m.name;
        row.help = m.legacy_off ? "Off: the folder name starts with '_' or '-'. Rename it to turn it on." : "mods\\" + m.name;
        deco(m.on ? D_LABEL : D_LABEL_DIM, RectF(x, y, w - SF(330), SF(40)), m.name + (m.on ? "" : "   (off)"));
        Widget& u = add(W_BUTTON, RectF(x + w - SF(320), y + SF(4), SF(90), SF(32)), BT_X_MOD_UP, (int)i);
        u.title = "Up"; u.help = "Applied earlier (a mod below it wins a shared file)."; u.disabled = i == 0 || m.legacy_off;
        Widget& dn = add(W_BUTTON, RectF(x + w - SF(220), y + SF(4), SF(90), SF(32)), BT_X_MOD_DOWN, (int)i);
        dn.title = "Down"; dn.help = "Applied later (wins a file it shares with the mods above)."; dn.disabled = i + 1 == g_lx_mods.size() || m.legacy_off;
        Widget& t = add(W_BUTTON, RectF(x + w - SF(120), y + SF(4), SF(120), SF(32)), BT_X_MOD_TOGGLE, (int)i);
        t.title = m.on ? "Turn off" : "Turn on"; t.help = "Turns this mod on or off (mods\\order.txt)."; t.disabled = m.legacy_off;
        y += SF(42);
    }
    Widget& bm = add(W_BUTTON, RectF(x, y + SF(4), SF(190), SF(38)), BT_X_OPEN_MODS);
    bm.title = "Open mods folder"; bm.help = "mods\\ in the game folder (created if missing).";
    y += SF(56);
    deco(D_H2, RectF(x, y, w, SF(22)), "HD UI PACK"); y += SF(30);
    {
        const bool have = hdui_have_pack();
        deco(D_NOTE, RectF(x, y, w, SF(60)), std::string(have ? (*lx_val("hdui") ? "Installed and on. " : "Installed, but off (Advanced > HD UI pack). ")
                                                              : "Not created yet. ") +
             "Upscales the menu and HUD textures 2-4x with an AI model on the graphics card (the CPU if that fails), from "
             "your own game files (minutes on a recent graphics card, several GB once). Then turns Advanced > HD UI pack on.");
        y += SF(66);
        Widget& hm = add(W_BUTTON, RectF(x, y, SF(240), SF(38)), BT_X_HDUI_MAKE);
        hm.title = have ? "Update HD UI pack" : "Create HD UI pack";
        hm.help = "Makes mods\\hd_ui from the game files on the graphics card, or the CPU if that fails (Real-ESRGAN comes with the "
                  "port), skips textures already made. "
                  "Log: logs\\hd_ui_pack.log.";
        Widget& hr = add(W_BUTTON, RectF(x + SF(252), y, SF(190), SF(38)), BT_X_HDUI_REMOVE);
        hr.title = "Remove HD UI pack"; hr.help = "Deletes mods\\hd_ui and turns HD UI pack off."; hr.disabled = !have;
        y += SF(56);
    }
    deco(D_H2, RectF(x, y, w, SF(22)), "GAME FILES FOLDER"); y += SF(30);
    deco(D_NOTE, RectF(x, y, w, SF(40)), lx_gf_note());
    y += SF(44);
    {
        Widget& gp = add(W_BUTTON, RectF(x, y, SF(190), SF(38)), BT_X_GF_PICK);
        gp.title = "Choose folder..."; gp.help = "Where your copy of the game is (the folder with PS3_GAME in it), if you moved "
            "it out of gamefiles. Play, updates and Setup use it. Checked before it is saved.";
        Widget& gd = add(W_BUTTON, RectF(x + SF(202), y, SF(150), SF(38)), BT_X_GF_DEFAULT);
        gd.title = "Use default"; gd.help = "Back to gamefiles in the game folder."; gd.disabled = g_gamefiles.empty();
        Widget& go = add(W_BUTTON, RectF(x + SF(364), y, SF(150), SF(38)), BT_X_GF_OPEN);
        go.title = "Open folder"; go.help = "Opens the game files folder in Explorer.";
        Widget& gv = add(W_BUTTON, RectF(x + SF(526), y, SF(180), SF(38)), BT_X_GF_VERIFY);
        gv.title = "Verify game files"; gv.help = "Checks every file of your copy against a known-good dump (SHA-256; a few minutes, in its own window) and lists missing or damaged files. Read-only.";
        y += SF(56);
    }
    deco(D_H2, RectF(x, y, w, SF(22)), "SHADER PIPELINES"); y += SF(30);
    deco(D_NOTE, RectF(x, y, w, SF(40)), "For testers: saves the shader pipelines your game has built so far to shadercache\\my_pso_seed_r1.txt, "
                                         "to send in so the shared shader list covers later chapters. Nothing is uploaded.");
    y += SF(44);
    {
        Widget& px = add(W_BUTTON, RectF(x, y, SF(330), SF(38)), BT_X_SEED_EXPORT);
        px.title = "Export discovered shader pipelines";
        px.help = "Writes shadercache\\my_pso_seed_r1.txt in the format of the shipped list (shaderseed\\pso_seed_r1.txt): shader identifiers and render state only, no "
                  "shader code or game data. Then shows the file in Explorer. Log: logs\\export_pipelines.log.";
        y += SF(56);
    }
    deco(D_H2, RectF(x, y, w, SF(22)), "BENCHMARK"); y += SF(30);
    deco(D_NOTE, RectF(x, y, w, SF(60)), "Starts the game with your settings and continues your campaign from the title "
                                         "screen by itself; in the level it waits 45 s, measures for 60 s, writes logs\\bench\\ "
                                         "and closes. Don't touch the keyboard or controller while it runs (about 5 minutes). "
                                         "Or press F11 in game to record any stretch yourself (F11 again stops).");
    y += SF(66);
    Widget& b4 = add(W_BUTTON, RectF(x, y, SF(170), SF(38)), BT_X_BENCH);
    b4.title = "Run benchmark"; b4.help = "Average fps, 1% / 0.1% low (average of the slowest frames), stutters and CPU time per draw, plus a CSV of every frame time, to logs\\bench\\. Needs a saved "
                                          "campaign to continue (or set RFOM_BENCH_SCRIPT=none and start a level yourself).";
    Widget& b5 = add(W_BUTTON, RectF(x + SF(182), y, SF(170), SF(38)), BT_X_BENCH_LOGS);
    b5.title = "Open results"; b5.help = "logs\\bench\\: one report per run and bench_history.csv.";
    {
        const bool wrap = w < SF(600);              // narrow window: Compare goes on its own row
        if (wrap) y += SF(46);
        Widget& b6 = add(W_BUTTON, RectF(wrap ? x : x + SF(364), y, SF(230), SF(38)), BT_X_BENCH_CMP);
        b6.title = "Compare last two runs"; b6.help = "Compares your two newest benchmark results and opens the report.";
    }
    y += SF(50);
    for (const char* k : { "benchclock", "benchwarm" })
        for (size_t i = 0; i < g_set.size(); i++) if (!strcmp(g_set[i].key, k)) layout_setting_row(x, y, w, (int)i);
    y += SF(8);
    const std::string last = lx_last_bench();
    if (!last.empty()) { deco(D_LABEL_DIM, RectF(x, y, w, SF(28)), last); y += SF(30); }
}

// returns true when the button was ours
static bool lx_click(int id, int sub)
{
    if (id == BT_X_BACKUP) {
        const std::string n = lx_backup("manual");
        toast(n.empty() ? "Nothing to back up (no saved games yet)." : "Saved games backed up to save_backups\\" + n);
        lx_refresh(true);
    } else if (id == BT_X_OPEN_BACKUPS) {
        SHCreateDirectoryExA(NULL, lx_backup_root().c_str(), NULL);
        ShellExecuteA(g_hw, "open", lx_backup_root().c_str(), NULL, NULL, SW_SHOWNORMAL);
    } else if (id == BT_X_RESTORE || id == BT_X_DELETE) {
        lx_refresh(true);
        if (sub < 0 || sub >= (int)g_lx_backups.size()) return true;
        const std::string name = g_lx_backups[sub].name, src = lx_backup_root() + "\\" + name;
        if (id == BT_X_DELETE) {
            if (MessageBoxA(g_hw, ("Delete the backup " + name + "?").c_str(), "Saves", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                lx_delete_tree(src); toast("Backup deleted.");
            }
        } else if (MessageBoxA(g_hw, ("Replace your saved games with the backup " + name + "?\n\nYour current saves are backed "
                                      "up first (\"before-restore\"). Don't do this while the game is running.").c_str(),
                               "Restore saves", MB_YESNO | MB_ICONWARNING) == IDYES) {
            lx_backup("before-restore");
            const std::string sd = lx_save_dir();
            for (auto& s : lx_list(sd, true)) lx_delete_tree(sd + "\\" + s.name);
            SHCreateDirectoryExA(NULL, sd.c_str(), NULL);
            toast(lx_copy_tree(src, sd) ? "Saved games restored from " + name + "." : "Restore failed - see save_backups.");
        }
        lx_refresh(true);
    } else if (id == BT_X_IMPORT) {
        lx_import_rpcs3();
    } else if (id == BT_X_MOD_UP || id == BT_X_MOD_DOWN || id == BT_X_MOD_TOGGLE) {
        g_lx_mods = lx_mods_load();
        if (sub < 0 || sub >= (int)g_lx_mods.size() || g_lx_mods[sub].legacy_off) return true;
        if (id == BT_X_MOD_TOGGLE) g_lx_mods[sub].on = !g_lx_mods[sub].on;
        else {
            const int to = sub + (id == BT_X_MOD_UP ? -1 : 1);
            if (to < 0 || to >= (int)g_lx_mods.size()) return true;
            std::swap(g_lx_mods[sub], g_lx_mods[to]);
        }
        if (!lx_mods_save(g_lx_mods)) toast("Could not write mods\\order.txt.");
        lx_refresh(true);
    } else if (id == BT_X_OPEN_MODS) {
        CreateDirectoryA(lx_mods_root().c_str(), NULL);
        ShellExecuteA(g_hw, "open", lx_mods_root().c_str(), NULL, NULL, SW_SHOWNORMAL);
    } else if (id == BT_X_HDUI_MAKE) {
        hdui_start();
    } else if (id == BT_X_HDUI_REMOVE) {
        hdui_remove();
    } else if (id == BT_X_GF_PICK) {
        lx_gf_pick();
    } else if (id == BT_X_GF_DEFAULT) {
        lx_gf_default();
    } else if (id == BT_X_GF_VERIFY) {
        lx_verify_gamefiles();
    } else if (id == BT_X_GF_OPEN) {
        ShellExecuteA(g_hw, "open", gf_dir().c_str(), NULL, NULL, SW_SHOWNORMAL);
    } else if (id == BT_X_BENCH) {
        if (MessageBoxA(g_hw, "Run the benchmark now?\n\nThe game starts, continues your campaign by itself, measures for 60 "
                              "seconds in the level and closes. Don't press anything while it runs.", "Benchmark",
                        MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return true;
        SetEnvironmentVariableA("RFOM_BENCH", "1");      // the game also turns pause-on-focus-loss off for the run
        play();
    } else if (id == BT_X_BENCH_CMP) {
        lx_bench_compare();
    } else if (id == BT_X_SEED_EXPORT) {
        lx_seed_export();
    } else if (id == BT_X_BENCH_LOGS) {
        CreateDirectoryA(path_of("logs").c_str(), NULL); CreateDirectoryA(path_of("logs\\bench").c_str(), NULL);
        ShellExecuteA(g_hw, "open", path_of("logs\\bench").c_str(), NULL, NULL, SW_SHOWNORMAL);
    } else if (id == BT_X_ONLINE_TXT) {
        lx_edit_text(lx_online_path(), kOnlineTxt);
    } else if (id == BT_X_HOSTS_TXT) {
        lx_edit_text(lx_hosts_path(), kHostsTxt);
    } else return false;
    return true;
}
