# Settings

R1 hybrid Vulkan: `RSX_RT_COLOUR=1` keeps the most recent color writer when
a depth-only pass reuses its address. `0` restores the old lookup.
`RSX_AUGER_FX=1` follows the D3D12 fallback for refraction: skip it without
a verified GPU screen copy. The hybrid host does not yet supply that copy.
`0` disables the effect; `2` forces it and can cause black patches.

The private York launcher accepts `--window 3440x1440` for ultrawide
testing (default 1920x1080). It passes through `RFOM_ASPECT`,
`RFOM_MENU_ASPECT` and `RFOM_PAUSE_PRESS_ASPECT`. `RFOM_SHADOW_SCALE`
is capped at the host's 1.5x render scale; `--soft-shadows` requests
three PCF taps per axis. `RFOM_HDR=auto`, `1`, `hdr10` or `scrgb` requests
Vulkan HDR with `RFOM_HDR_PAPER` and `RFOM_HDR_PEAK` in nits. CE selects
the available format, preferring scRGB. These options do not force an
output format or map saturation to hue.

For private York runs, `RSX_HD_UI=1` and `RSX_TEXTURES_HD=1` select
`mods\hd_ui` and `textures_hd\world` under the game root, not the save
stage. Either option also accepts a pack directory. Both default off.
The launcher accepts `0` or `1` for `RFOM_LIMITER_DEADLINE`,
`RFOM_WAITFLIP_FREE` and `RFOM_AI_RATE30` without changing the 60 fps cap.

`R1_CHIMERA_INDEX_PACKETS=1` opts into direct dispatch for multiword,
non-incrementing `DRAW_INDEX_ARRAY` packets in the Chimera quick walker.
Each word still runs feature coverage, the draw marker and the original
indexed callback, including its flush, epoch, restart and range checks.
The continuation meter, method chain and tracing retain scalar dispatch
when other packet experiments are off. Default off.

`R1_CHIMERA_FIFO=2` opts into a per-thread cache of register-only packet handlers.
Mode `1` checks the same register banks without caching; unset disables both.
Payloads are always read again in FIFO order. Mixed packets use normal dispatch.

`R1_CHIMERA_QUICK_RUNS=1` independently checks eligible multiword packets once for
FIFO synchronization and report hooks. It still dispatches every method in order.
Packets crossing a hook keep the original per-word checks. Off by default.

`R1_CHIMERA_DRAW_PACK=1` copies all 16 texture bindings into each draw in one
block in Chimera builds. Records remain private and use the usual retirement
fences. Off by default; this does not merge draws or reuse guest memory.

`R1_CONTINUATION_METER=1` with `R1_WALKER_METER=1` in FIFO attribution builds
reports `[r1-continuation]` per walker window. `eligible` counts successful
GPU-fetch extensions at consecutive words in the same non-incrementing packet,
with the same record, generation, contiguous indices and tracked draw state.
Other successes are cross-packet, same-packet exclusions, or unknown. Untagged
callbacks (including quick-run dispatch) cannot qualify. `failed` counts actual
failed extension attempts, not every new record. Flush, restart-index hits,
state and generation changes are overlapping callback flags. This observes
the existing draw path only; it does not enable batching.

For an isolated diagnostic only, set `R1_CONTINUATION_CAPTURE=5` alongside
both meters to sample the first 4,096 indexed callbacks in walker window 5.
The window number is selectable. At its end the port writes a new local
`logs\r1-continuation.bin` (never overwrites). The file includes raw index
bytes for resolved extension attempts, packet positions, state, bounds and
outcomes. Keep it local. Replay with `test_chimera_geometry.exe --replay
<file>` from the matching test build. This checks extension inputs, not
complete draw replay. Leave capture and meters unset for timed comparisons.

`test_chimera_geometry.exe --guarded <file>` additionally checks an offline
AVX2 continuation prototype against the same reference. Only complete blocks
of 16-bit indices without active restart or staging qualify. Rejected inputs
stay on the reference replay path. This does not change live dispatch.

`RSX_RECPROF=2` adds `[recprof-exclusive]` to mode 1's recording diagnostics.
Each column is microseconds per guest draw, not per frame. GPU-fetch index
decode is separate from begin and extend. Array and indexed residuals include
unmarked work; fill and flush measure the instrumented indexed paths only.
Out-of-draw finalization is excluded. Discard windows with `valid=0` (clock
regression or totals disagree). Leave profiling off for speed comparisons.

**Experimental R1 geometry (off by default):** `R1_CHIMERA_GEOMETRY=1` enables exact
matches against validated `shadercache\geometry\levelNN.r1geo` packs in Chimera builds.
`R1_CHIMERA_RESIDENT=1` additionally keeps matched vertex and UV streams across batches
in the existing fenced `R1_VTX_REUSE` buffer. It uses at most 128 entries and one
quarter of the active half. Capacity misses use the batch path; unmatched or ambiguous
draws retain normal rendering. Unset the resident switch to return to batch uploads.

> **From 0.4.0-beta** the launcher no longer shows the *Advanced â€º Testing* and diagnostic options: the fixes there are on by default and the logs are off. Where this page names a launcher row under *Advanced â€º Testing*, set its switch in a `user.bat` file next to `run.bat` instead (one `set "NAME=value"` per line; the launcher and updates never change it). Delete `user.bat` to go back to the defaults.

> The detailed part of the old README, moved here unchanged. Where the text says *see Section*, that section is on this page or on another one: [Install](INSTALL.md) Â· [Controls](CONTROLS.md) Â· [Features](FEATURES.md) Â· [Settings](SETTINGS.md) Â· [Technical](TECHNICAL.md) Â· [FAQ & known issues](FAQ.md) Â· [Changelog](CHANGELOG.md). Back to the [README](../README.md).

All launcher settings and the switches (environment variables) behind them. More switch tables are on the other pages: [Features](FEATURES.md) (PC features, ultrawide, frame rate, audio), [Controls](CONTROLS.md) (controllers, co-op), [Technical](TECHNICAL.md) (shaders and performance switches), and the new switches of each release in the [changelog](CHANGELOG.md).

## Launcher settings

`Launcher.exe` writes `settings.ini` (its own choices) and `settings.bat` (the environment variables the game reads); **Play** runs `run.bat`, which loads `settings.bat`. On the first start (no `settings.ini` yet) the launcher detects your hardware and fills in the recommended settings. Each list tags the value recommended for your PC with a small "recommended" label. The Display, Graphics and Upscaling & Frame Gen pages open with a **Recommended for your PC** panel: what was detected (GPU, VRAM, CPU cores/threads, RAM, screen), the recommended configuration, whether your settings differ from it, and **Auto-detect (recommended)**, which applies it. Hover a setting to see what it does in the help strip at the bottom; most options state their pros and cons.

The options are sorted into pages (the same pages as the Resistance 2 / 3 launchers); each page groups them under headings. `Launcher.exe --page N` opens on page N:

| N | Page | What is on it |
|---|---|---|
| 0 | Display | Screen (mode, window size, monitor, resizable window, Alt+Enter, aspect ratio, seamless level loads), Frame rate (limit, menu frame rate, VSync, tearing), HDR |
| 1 | Graphics | Resolution (render resolution, scaling), Quality (texture filtering, LOD bias, shadow maps, ambient occlusion), View (field of view), Accessibility (colour-blind filter), PC remaster (motion blur, colour grading LUT; off = PS3 look) |
| 2 | Upscaling & Frame Gen | Anti-aliasing and upscaling (DLSS / FSR / XeSS, DLSS model, sharpening, object motion vectors), Frame generation and latency (Frame Generation, Reflex) |
| 3 | Performance | Shader cache (compile before playing, compile threads, **Rebuild shader cache**) |
| 4 | Controls | Key bindings, Mouse, Controller, Gyro, PC remaster (Sixaxis motion, DualSense adaptive triggers, Number keys pick weapons), Controller buttons |
| 5 | Multiplayer | Online play (off by default; the community server), pause menu keys in matches (experimental), network logging, **Edit online.txt**, **Edit net_hosts.txt** |
| 6 | Audio | Sound (speaker layout, audio output, audio buffer), In the background, PC remaster (headphone 3D audio, full dynamic range) |
| 7 | Interface & Notifications | Notifications (achievement pop-ups), Movies (hold to skip, skip hint), Overlays (F3 overlay and its corner), Photo mode and Discord |
| 8 | Advanced | Start-up and quitting, Gameplay (gore, adaptive difficulty), Cheats (single player), Mods and textures, Saves (location, backups, **Open save folder**), Updates |
| 9 | Achievements | Unofficial fan-made achievements read from your save (see *Achievements* under *Trophies*) |
| 10 | Saves & tools | Save backups, the benchmark (**Run benchmark**, **Compare last two runs**, benchmark fixed clock and warm-up), **Game files folder** (game files on another drive) |
| 11 | About | Version, credits and licences, the key list, folder buttons, the project page, **Report a problem**, **Reset all to defaults** |
| 12 | Home | The launcher opens here: **Play**, update status, what's new in this version, **Auto-detect** settings |

Options that are empty by default write nothing to `settings.bat` until changed (the game's default is used).

**Display**

| Setting | Choices (default) | Environment variable | Notes |
|---|---|---|---|
| Display mode | **Borderless fullscreen**, Windowed | `RSX_DISPLAY=borderless\|windowed` | Alt+Enter switches in game. |
| Window size | 1280x720 â€¦ 3840x2160 (**1920x1080**) | `RSX_WINDOW=WxH` | Windowed mode only. |
| Monitor | **Main display**, Monitor 2-4 | `RSX_MONITOR=0\|2\|3\|4` | Numbered in Windows' order, main display first. The log shows `[display] monitor n of m`. |
| Remember window position | **On**, Off | `RSX_WINDOW_REMEMBER` (`0` = always centred) | Windowed: reopens where you last left the window, at that size (`window_pos.txt`, saved when a move / resize ends and on close, never while borderless). Ignored when the window size or monitor setting changed or the spot is off every screen. Borderless starts ignore it. Also in F9. |
| Resizable window / Alt+Enter | **On**, Off | `RSX_RESIZABLE=0`, `RSX_ALT_ENTER=0` | See *PC features*. |
| Alt key does not open the window menu | **On**, Off | `WIN_ALT_MENU_FIX=0` | See *PC features*. |
| No Sticky Keys pop-up | **On**, Off | `WIN_ACCESS_HOTKEYS_FIX=0` | See *PC features*. |
| Aspect ratio | **Auto** (window shape), 16:9 (PS3), 16:10, 21:9, 32:9 | `RFOM_ASPECT=auto\|off\|16:10\|21:9\|32:9\|<a:b>\|<decimal>` | Ultrawide / Hor+; see *Ultrawide* below. |
| Seamless level loads | **On**, Off | `RFOM_SEAMLESS=0` | |
| Frame rate | 30, 40, 45, 55, **60**, 72, 82, 90, 120, 144, 165, Just under refresh (G-Sync / FreeSync), Unlimited (240) | `CHILD_RFOM_FPS` (â†’ `RFOM_FPS`, `vrr` = just under refresh; `0` still caps at 240) | Game speed is the same at every limit (see *Frame rate* below). 40 suits a 40 Hz handheld mode (Steam Deck) or a 120 Hz screen, 45 a 90 Hz one. |
| Menu frame rate | 30, 60, **90**, Same as the game | `RFOM_MENU_FPS` (0 = same as the game) | Cap while the pause / options menu is up over the game. Above ~90 fps the pause menu's dimming layer can flicker. |
| VSync | **Off**, Every refresh, Every 2nd, Every 3rd | `RSX_VSYNC=0..3` | Off is smoothest with FreeSync / G-Sync. |
| Tearing | **Allowed** (lowest latency, VRR), Never | `RFOM_PRESENT=tearing\|notear` | With VSync off: Allowed presents immediately (with G-Sync / FreeSync the screen follows the frame rate); Never drops late frames instead of tearing (`mailbox` / `fifo` are accepted as synonyms). Log: `[D3D12] present: ...`. |
| Display sync | **Auto**, VRR (G-Sync / FreeSync), Fixed refresh | `RFOM_DISPLAY_SYNC=auto\|vrr\|fixed\|off` (`PORT_DISPLAY_SYNC` when unset) | Auto measures the screen's vertical blanks in 2 s windows (only while the game is in front and not minimized): if 3 windows in a row show the refresh does not follow the frames (VRR off, or not active in a borderless window, or a laptop panel on the integrated GPU) it switches to fixed-refresh pacing, where every frame stays on screen for the same number of refreshes: VSync on, the frame limit set to refresh / k (no frame generation: 165 Hz â†’ 55 fps, 144 â†’ 72, 120 â†’ 60; frame generation 2x: 165 Hz â†’ 41.25 rendered / 82.5 shown, 144 â†’ 72 / 144, 60 Hz â†’ 30 / 60; never above the Frame rate setting, 60 allows up to 75; a setting no refresh / k fits without going under 30 is kept exactly with VSync every refresh, each frame 4 or 5 refreshes on 144 Hz with 30; not paced at all when even every refresh would mean under 30 rendered fps, e.g. 60 Hz with frame generation 3x; a PC that can't hold it -- over 20% of the frames of a 2 s window late -- steps one refresh slower per frame, 144 Hz: 72 â†’ 48 rather than a steady 36, and tries the faster rate again after 10 s without misses, waiting twice as long after each failed try, up to 2 min; loading and stalls of 1 s or more don't count; `PORT_PACING_ADAPT=0` = never, log `[display] fixed-refresh pacing: stepping to ...`), videos with VSync every refresh (on 144 / 165 Hz a 30 fps video can't be fully even; that is the least judder). 2 windows in a row where it does switch back. Until Auto has decided (about 6 s of gameplay) it presents with VSync every refresh, not tearing; if it never can tell (frame rate at the refresh rate) it stays so. *Fixed refresh* always does this, *VRR* never (the old behaviour; the measurement is still logged), `off` = VRR without measuring. Not with Frame rate `orig` (videos only). Log: `[display] VRR effective: yes/no ...`, `[display] fixed-refresh pacing: ...`, `[fps] frame limit ...`. Also turn off a forced *Vertical sync* in the NVIDIA app / control panel profile for Auto / VRR to work as intended. |
| HDR output, paper white, peak brightness, saturation | **Off**, Auto, HDR10, scRGB | `RFOM_HDR`, `RFOM_HDR_PAPER`, `RFOM_HDR_PEAK`, `RFOM_HDR_SAT` | See *PC features*. |

Button: **Reset to defaults** (asks first; also on the Graphics and Upscaling & Frame Gen pages) puts the display, graphics and upscaling settings, the field of view and the launcher's original PC options back to the recommended defaults for this PC. Controls are not changed.

**Graphics**

| Setting | Choices (default) | Environment variable | Notes |
|---|---|---|---|
| Render resolution | 1280x720 (PS3), 1920x1080, **2560x1440**, 3200x1800, 3840x2160 | `RSX_RES_SCALE=1\|1.5\|2\|2.5\|3` (x 720p) | Above your screen's resolution it acts as supersampling. |
| Scaling | **Smooth**, Sharp pixels, AMD FSR 1 | `RSX_FILTER=linear\|point\|fsr` | How the final image is fitted to the screen. AMD FSR 1 = edge-adaptive EASU upscale in the present pass (Sharpening still applies). |
| Texture filtering | Trilinear (PS3), 2x, 4x, 8x, **16x** anisotropic | `RSX_ANISO=0\|2\|4\|8\|16` | |
| Texture LOD bias | **Auto** (matches the upscale ratio), 0, -0.5, -1, -1.5, +0.5 | `RSX_LOD_BIAS` | |
| Shadow map resolution | **Auto** (up to 2x), 1x (PS3), 1.5x, 2x, 3x, Same as resolution | `RFOM_SHADOW_SCALE` | |
| Field of view | slider 60-150 (default 82, the game's own) | `RFOM_FOV=<degrees>` | Gameplay camera FOV. |
| Weapon field of view | 50 (PS3) / 55 â€¦ 80 | `RFOM_GUN_FOV=<degrees>` (30-120) | FOV of the first-person weapon's own camera: higher draws the gun smaller and further away (suits a wide Field of view). Aiming keeps its zoom. Also in F9 â€º PC Options. |
| Colour-blind filter | **Off**, Protanopia, Deuteranopia, Tritanopia | `RFOM_COLORBLIND=1\|2\|3` | Also live in F9. | The filter decodes sRGB to linear light, daltonizes (ReShade *Daltonize* matrices: simulate the deficiency, shift the lost red/green error into green/blue), re-encodes, and runs before HDR encoding. Strength is fixed at full.
| Colour grading (LUT) (remaster) | **Off**, Original (identity), Custom | `RFOM_LUT=<name>` (`luts\<name>.cube`), `RFOM_LUT_MIX=0..100` | Launcher *Graphics â€º PC remaster*. 3D colour LUT on the final picture (any .cube LUT_3D_SIZE 2..64, resampled to 16Â³), before Brightness / colour-blind filter / HDR. `luts\original.cube` = identity (the PS3 look, template for packs). Off: the present pass is unchanged. |

**Upscaling & Frame Gen**

| Setting | Choices (default) | Environment variable | Notes |
|---|---|---|---|
| Anti-aliasing | **Off**, AMD FSR 3.1, NVIDIA DLSS / DLAA, Intel XeSS | `RSX_FSR=0\|1\|2\|3` | DLSS needs a GeForce RTX card; XeSS runs on any GPU (XMX on Intel Arc, DP4a elsewhere). If DLSS or XeSS cannot start the game uses FSR 3.1, and if that fails too, plain bilinear scaling. |
| Upscaling | **Native**, Quality 67%, Balanced 58%, Performance 50%, Ultra Performance 33% | `RSX_UPSCALE=1\|0.667\|0.58\|0.5\|0.333` | With FSR / DLSS / XeSS on, the 3D scene is drawn at that share of the render resolution and rebuilt by the upscaler. The menus and HUD stay at full resolution. |
| DLSS preset | **Auto**, transformer K / J / M / L, CNN E / F | `RSX_DLSS_PRESET=K\|J\|M\|L\|E\|F` (or 11/10/13/12/5/6); unsupported values fall back to Auto with a log line | |
| Sharpening | Off, **Low**, Medium, High | `RSX_SHARPEN=0\|0.25\|0.5\|0.8` | |
| FSR 3.1 sharpening | Off, **0.25**, 0.5, 0.75, 1.0 | `RSX_FSR_SHARP` | |
| Object motion vectors | **On**, Off | `RSX_DLSS_OBJMV=1\|0` | |
| Dynamic resolution | **Off**, On | `RSX_DYN_RES=1` (`2` = also when the CPU side is slower) | Only with an upscaler and Upscaling below Native. When the GPU can't hold the frame-rate target (at most the refresh rate, capped at `RSX_DYN_RES_MAX_FPS`, default 72) the render share steps down in 1/8 steps and back up when there is room; the upscaler keeps its history (no recreation). `[dynres]` lines in run.log. |
| Dynamic resolution floor | **75%**, 62.5%, 50% of the render share | `RSX_DYN_RES_FLOOR=0.25..0.95` | `RSX_DYN_RES_UP` = headroom windows needed to step up (3). |
| Frame Generation | **Off**, DLSS 2x, DLSS 3x, DLSS 4x (needs Anti-aliasing = NVIDIA DLSS on an RTX 40 / 50), FSR 3 2x (any GPU, any temporal anti-aliasing) | `RFOM_DLSS_FG=0\|2\|3\|4\|fsr3`, `RFOM_FG_BACKEND=auto\|dlss\|fsr3` | See *Frame Generation*. |
| NVIDIA Reflex / low latency | **Off**, On, On + Boost | `RFOM_REFLEX=1\|2` | See *PC features*. |
| Latency reduction | **Default**, Off, NVIDIA Reflex, AMD Anti-Lag 2, Auto | `PORT_LATENCY=off\|reflex\|antilag\|auto` | Default = the row above alone decides. See *PC features*. |

**Performance**

| Setting | Choices (default) | Environment variable | Notes |
|---|---|---|---|
| Compile shaders before playing | **On**, Off | `PORT_SHADER_PRELOAD` | See *Shader precompile*. |
| Shader compile threads | **Auto** (all cores but one), 2-16 | `RSX_PSO_PRECOMPILE_THREADS` | |

Button: **Rebuild shader cache** (asks first).

**Controls:** key bindings, the mouse (sensitivity, invert, mouse aiming, the free-cursor key, vertical and zoomed sensitivity, zoom mode, aim assist (`PORT_AIM_ASSIST=on\|off`, unset = Auto), shaking off grabs with the mouse (`RFOM_GRAB_MOUSE=0` = off), the extra crosshair), the controller (use / interact button, deadzone, response curve, controller support, button prompts `RFOM_PAD_GLYPHS=\|xbox\|ps`, Nintendo layout, light bar, pause on disconnect, southpaw, player 1 controller `PAD_P1_CONTROLLER=1..4`), gyro, and the controller button remap. See *Controls* above.

**Multiplayer**

Online play is **off by default**. With it on, the game's Online menu reaches a community server, `r1.rfom.online` ([Resistance-Fall-of-Man-Recomp-Server](https://github.com/soccerzebra/Resistance-Fall-of-Man-Recomp-Server), run by a fan, not Sony): sign in, then find, create and join custom games. Off, the game never touches the network and runs exactly as before.

| Setting | Choices (default) | Environment variable | Notes |
|---|---|---|---|
| Online play | **Off**, On | `PS3_NET_ONLINE=1` | Real host sockets, a connected network, the hostname map below, and the community server's certificates accepted by the front end only (`PS3_MP_SCERT_ACCEPT`, and its TLS root swapped in memory from `tools\mp\r1_root.der`; nothing on disk is changed). |
| Pause menu keys in matches | **Off**, On (experimental) | `RFOM_MP_PAUSE_KEYS=1` | The pause menu of an online match does not read the keyboard (the match keeps running). On: Esc opens it, WASD / arrows move, Enter selects, Backspace goes back, Esc closes; after *Resume* move the mouse once before walking. The game has no pause flag the port can read online, so it follows Esc presses. Only with Online play on. |
| Log network traffic | **Off**, On | `PS3_NET_TRACE=1` | Every packet sent and received goes to `logs\run.log`. Large and slow; for diagnosing a failed connection. Only with Online play on. |
| Edit online.txt | button | `PS3_NP_ONLINE_ID` | `id=` your player name (3-16 letters, digits, `-` or `_`). Empty: a random one (such as ExcitingHippo), saved in `online_id.txt` so it stays the same. Never your Windows user name. |
| Edit net_hosts.txt | button | `PS3_NET_HOSTS` | Which server the game connects to: one `hostname address` per line (IP or domain). Default: every Sony hostname -> `r1.rfom.online`. Created the first time Online play runs. |

Privacy: the server sees your IP address and player name, and may log the lobby traffic. `RFOM_MP_TRACE=1` writes the port's own lobby diagnostics (`logs\mp_game.log`); off by default. Two copies on one PC: `tools\mp\run_player2.bat`.
**Audio**

| Setting | Choices (default) | Environment variable | Notes |
|---|---|---|---|
| Speaker layout | **Auto**, 7.1 surround, Stereo, 5.1 surround | `RFOM_SPEAKERS=8\|2\|6` | Auto = 7.1 on a 7.1 output, 5.1 on 5.1, the game's stereo mix on stereo |
| Audio output | **Auto**, Stereo, 5.1, 7.1 | `PORT_AUDIO_CHANNELS=2\|6\|8` | Auto = the Windows device's speaker setup |
| Audio buffer | **Auto** (100 ms; 150 ms under 12 CPU threads), 80, 100, 150, 200 ms | `PORT_AUDIO_BUFFER_MS` | See *Audio*. |
| Headphone 3D audio (remaster) | **Off**, On | `PORT_SPATIAL_AUDIO=1` | Launcher *Audio â€º PC remaster*. 7.1 mix through Windows Spatial Sound (Windows Sonic / Dolby Atmos / DTS Headphone:X must be chosen in Windows); falls back to the normal output |
| Full dynamic range (remaster) | **Off**, On | `PORT_AUDIO_FULL_RANGE=1` | Launcher *Audio â€º PC remaster*. Fixed -6 dB headroom before the port's peak limiter (the games have no compressor), so loud scenes stop pumping; quieter overall |
| Soften high sounds (accessibility) | **Off**, Gentle (8 kHz), Strong (5 kHz) | `PORT_AUDIO_HFCUT` | Launcher *Audio â€º PC remaster*. Accessibility low-pass on the final mix (12 dB per octave above the cutoff) for tinnitus or sensitive hearing; softens hiss, whistles and gunfire crack. At the next start. |
| Audio fade on focus loss (no launcher row) | **On**, Off | `PORT_AUDIO_FADE=0` | When the game mutes in the background (focus lost, quit prompt), the sound fades out over 150 ms and back in when you return, instead of cutting. `0` = old instant cut. |
| In the background | **Pause and mute**, Mute only, Keep running | `RSX_FOCUS_PAUSE=0\|1`, `RSX_FOCUS_MUTE=0\|1` | What happens on Alt+Tab or a click on another window. Pausing frees the CPU/GPU, releases the mouse and resumes exactly where you were. |

**Interface & Notifications**

| Setting | Choices (default) | Environment variable | Notes |
|---|---|---|---|
| Achievement notifications | **On**, Off | `RFOM_TROPHY_TOAST=0` | The pop-up when an achievement is earned. Off still records it. |
| Achievement pop-up style | **PS3**, Classic | `PORT_TROPHY_STYLE=old` | PS3: a PS3 trophy-style pop-up ("You have earned an achievement.", a cup in the grade's colour, the name). Classic: the older panel with the grade badge and description. |
| Hold to skip movies | **On**, Off | `RFOM_CUTSCENE_SKIP=0` | |
| Skip unwatched movies | **On**, Off | `RFOM_CUTSCENE_SKIP_ALL=0` | The hold also skips story movies not watched yet. Needs *Hold to skip movies*. |
| Show cutscene skip hint | **Auto**, On, Off | `PORT_SKIP_HINT` (unset = Auto, `1` = on, `0` = off; `RFOM_SKIP_HINT` also works) | The "Hold Space / A to skip" notification when a movie starts. Auto: shown when Skip unwatched movies is on, since every story movie can then be skipped. |
| Performance overlay | **Off** (F3 shows it), On at start, Disabled | `RFOM_OVERLAY=\|1\|0` | See *Performance overlay*. |
| Overlay corner | **Top left**, Top right, Bottom left, Bottom right | `RFOM_OVERLAY_POS=tl\|tr\|bl\|br` | Notifications appear in the opposite top corner. |
| Photo mode (F7), Discord Rich Presence | **On** / **Off** | `RFOM_PHOTO=0`, `RFOM_DISCORD=1` | See *PC features*. |
| Photo mode free camera | **Off** / On | `RFOM_FREECAM=1` | F7 freezes the world and flies the camera (WASD, Q / E, right mouse / arrows, Shift / Ctrl). |

**Advanced**

| Setting | Choices (default) | Environment variable | Notes |
|---|---|---|---|
| Skip intro movies | **On**, Off | `RFOM_SKIP_INTRO=0` | |
| Quit keys | **On**, Off (Alt+F4 only) | `RFOM_QUIT_PROMPT=1\|0` | F10 / hold Esc / hold Start â†’ the PC menu (Resume / PC Options / Quit to Desktop). |
| Game language | **Windows language**, English, English (UK), French, German, Italian, Spanish, Dutch, Portuguese, Russian, Polish, Finnish, Swedish, Danish, Norwegian, Japanese, Korean | `PS3_LANG=en\|en-gb\|fr\|de\|...` | The language the game is told the console uses (text and speech your copy has; others fall back to English). Also in F9; takes effect at the next start. |
| Blood and gore | **Full**, Console region setting | `RFOM_GORE=0` | |
| Adaptive difficulty | **On (PS3 original)**, Off | `RFOM_DYNDIFF=0` | |
| Cheats (single player): God mode, Infinite ammo, Infinite grenades, Cheat hotkeys | **Off**, On | `PORT_CHEAT_GODMODE=1`, `PORT_CHEAT_AMMO=1`, `PORT_CHEAT_GRENADES=1`, `PORT_CHEAT_KEYS=1` | Only your hero (and the other local split-screen player); enemies are untouched. Also in F9 (live). With Cheat hotkeys on, **Ctrl+F1** toggles God mode and **Ctrl+F2** ammo and grenades (ignored while F1 / F2 is bound in controls.txt). Once a cheat has been on, trophies are off until the game is restarted; a benchmark run never cheats. Scripted deaths (falls, instant kills) still happen. |
| Cheats (single player): Unlock all extras | **Off**, On | `PORT_CHEAT_UNLOCK=1` | Like the RPCS3 patch *Unlock All Extras*: every skill point reads as earned, so Superhuman difficulty, the extra skins and every Extras reward are open. The skill points themselves are not written to your save, but **new skill points are not recorded while it is on**, and anything the game saves while it is on (a level finished on Superhuman, a chosen skin) stays in that save for good. Also in F9 (live; a menu that is already open shows it once you open it again). Not online or in a benchmark run. Trophies are off until the game is restarted. |
| Mods folder | **Off**, On | `RFOM_MODS=0\|1\|<folder>` | See *Mods*. |
| Texture packs | **Off**, Load mods\textures, Dump to texdump | `RSX_TEXPACK=0\|1\|<folder>`, `RSX_TEXDUMP=0\|1\|<folder>` | See *Texture packs*. |
| HD UI pack | **Off**, On (mods\hd_ui) | `RSX_HD_UI=1\|<folder>` | Experimental. See *HD UI pack*. |
| HD world textures | **Off**, On (textures_hd) | `RSX_TEXTURES_HD=1\|<folder>` | 2x AI-upscaled level textures from textures_hd\world, made with `HDUIPack.exe --world`. See *HD UI pack*. |
| Save location | **Saved Games folder**, Game folder (portable) | `RFOM_SAVE_DIR=` (empty) \| `portable` \| a folder path | See *Saves* below. |
| Back up saves before playing | **On (keep 10)**, keep 5, keep 30, Off | `RFOM_SAVE_BACKUP` | |
| Updates | Notify, **Auto-install**, Off | â€” (launcher only) | `PORT_NO_UPDATE_CHECK=1` = Off |

Button: **Open save folder**.

**Achievements, Saves & tools and About** are as before: unofficial achievements, save backups, the benchmark and the **Game files folder** (see the FAQ), and the version / credits / folders / **Report a problem** / **Reset all to defaults** (asks first; resets every setting, the key bindings included).

The sidebar picture is drawn by `tools\art\make_r1_art.py` (original artwork, generated in code) and embedded in `Launcher.exe` from `project\launcher_side.png`.

### Hardware presets (auto-detect)

The launcher's recommendation (also available without the launcher with `RFOM_PRESET`) picks the discrete GPU if there is one and maps it to a tier:

| Tier | Typical GPU | Render (output) | Anti-aliasing / upscaling | Filtering |
|---|---|---|---|---|
| Low | integrated graphics, < 1.5 GB cards | 720p | off | 4x |
| Low | GTX 1050 / RX 560 / Radeon 780M, 1.5-3.5 GB | 1080p | DLSS (RTX) or FSR 3.1, Quality (67%) | 8x |
| Medium | GTX 1060-1660 / RX 580 / RTX 3050, 3.5-7 GB | your screen, up to 1440p | DLSS or FSR 3.1 (Quality at 1440p, native AA below) | 16x |
| High | RTX 2070-4060 / RX 6600-7700, 7 GB+ | your screen | DLSS or FSR 3.1 (Performance on 4K screens, Quality at 1440p, native AA at 1080p) | 16x |
| **Ultra** | **RTX 4070 / 5070 or better, or RTX 3080+, with 10 GB+**; RX 6800 / 7800 or better with 12 GB+ | **3840x2160** | **DLSS Performance on RTX** (scene at 1080p â†’ 4K), FSR 3.1 Performance otherwise | 16x |

The discrete GPU is preferred on laptops. Sharpening is Low (Medium for 720p on a larger screen). Frame rate: 60 fps (30 on CPUs with 4 threads or fewer); VSync off.

`RFOM_PRESET=auto|low|medium|high|ultra` fills in only the graphics variables you have **not** set yourself (running through the launcher sets them all, so the preset is for running `build\ResistanceFoM.exe` directly). The log shows `[preset] ...`.

### 1080p rendered â†’ DLSS 4K output (recommended for RTX 40 / 50 cards)

The scene is drawn at 1920x1080, DLSS (Performance) rebuilds it at 3840x2160, and the 4K image is scaled down to your screen, which is much sharper than native 1080p on a 1080p monitor. The HUD and menus are drawn at 4K.

- **Launcher:** Graphics â†’ Auto-detect (recommended) on an RTX 4070 / 5070-class card, or by hand: Render resolution **3840 x 2160**, Anti-aliasing **NVIDIA DLSS / DLAA**, Upscaling **Performance (50%)**.
- **Environment variables:** `RSX_RES_SCALE=3`, `RSX_FSR=2`, `RSX_UPSCALE=0.5` (or `RFOM_PRESET=ultra`).
- DLSS history is reset only on real scene changes (camera cuts, level loads); if DLSS cannot start, FSR 3.1 is used, then plain scaling.

## Other options

| Variable | Default | What it does |
|---|---|---|
| `RSX_LOD_BIAS` | `auto` | Texture mip LOD bias, -2â€¦2. `auto` = log2 of the upscaling ratio when FSR / DLSS upscaling is on (-1 at Performance), so textures keep output-resolution detail; 0 otherwise. |
| `RSX_STRIP_CARRY` | `1` | A triangle strip / fan / quad list split over several 256-vertex draw batches is assembled as one stream, as on PS3 (stops small holes at the seams). A vertex-base or vertex-constant write between batches ends the stream, as on hardware. `0` = old per-batch assembly. Log: `[STRIPCARRY]`. |
| `RSX_QUAD_STRIP` | `1` | Quad strips (and polygons, drawn as fans) go through the normal vertex-program path. `0` = skip them as before. Log: `[QUADSTRIP]`. |
| `RSX_POINT_SPRITE` | `1` | Point-list draws (particles) are expanded to camera-facing squares of the game's point size, with sprite texture coordinates on the units the game selects (point sprite control). `0` = skip point draws as before. Log: `[PSPRITE]`, `[VSX]`. |
| `RSX_CLIP_PLANES` | `1` | The game's user clip planes (up to 6, from the vertex program's clip outputs) cut geometry as on PS3, e.g. for water reflections. `0` = ignore them. Log: `[VSX]`. |
| `RSX_A2C` | `1` | Alpha-to-coverage (foliage, fences, hair) is drawn as an alpha test at 0.5 when the game enables it (replacing no test or a looser one), so cut-out edges are not drawn as solid blocks. `0` = ignore it. Log: `[A2C]`. |
| `RSX_GUEST_SAMPLER` | `1` | Each texture uses the game's own filtering, anisotropy, LOD bias and min / max mip level (instead of one shared trilinear sampler). `RSX_ANISO` and `RSX_LOD_BIAS` still apply on top. `0` = shared samplers as before. Log: `[GSAMP]`. |
| `RSX_GUEST_SAMPLER_ADDR` | `1` | Accuracy pass: the wrap / clamp / mirror / border mode comes from the game's sampler, as on RSX and in RPCS3 (the port's shader-side edge fixes still apply on top and agree with it). `0` = samplers wrap and only the shader-side fixes clamp or mirror (old). Launcher: Advanced â€º Testing (new fixes) â€º *Game's texture edge modes*. |
| `RSX_MRT_STATE` | `1` | With several render targets, targets 2-4 use the game's own per-target colour write mask and blend on / off (instead of copying target 1's). `0` = copy target 1 as before. |
| `RSX_BLEND_CONST` | `1` | The game's blend colour is used by blend modes that refer to a constant colour (8-bit and FP16 targets). `0` = constant stays 0 as before. |
| `RSX_LOGIC_OP` | `1` | Colour logic ops CLEAR, NOOP and COPY are reproduced with blend state (D3D12 logic ops need integer targets, which the game does not use). Other ops keep the normal blend and log once. `0` = ignore logic ops. Log: `[EXT]`. |
| `RSX_DEPTH_BOUNDS` | `1` | The depth bounds test (light volumes) runs on GPUs that support it. `0` = ignore it. Log: `[EXT]`. |
| `RSX_STENCIL_BACK_MASK` | `1` | Two-sided stencil uses separate back-face read / write masks on GPUs with independent front / back masks (otherwise the front masks, logged once). Back-face stencil functions and ops are always honoured. `0` = front masks for both. Log: `[STENCIL]`. |
| `RSX_SCISSOR` | `1` | The game's scissor rectangle clips drawing (intersected with the viewport). `0` = viewport rectangle only, as before. |
| `RSX_CLEAR_SCISSOR` | `1` | Colour / depth clears of an off-screen render target only clear the game's scissor rectangle (moved by the window offset), as on PS3. Split-screen co-op clears each player's half separately; clearing the whole target wiped player 1's view (issue #13). `0` = clears cover the whole target, as before. |
| `RSX_ZCLEAR_RESET` | `1` | The GPU's depth-clear value starts at the far plane, as on a PS3, until the game sets its own. It started at 0 (the near plane): a depth clear before the game set the value hid the whole 3D scene, so *Path of Least Resistance* opened on a flat cream screen for ~1.5 s. `0` = old. |
| `RSX_POLY_MODE` | `1` | Polygons the game draws in line mode are drawn as wireframe (point mode is drawn filled). `0` = always filled. |
| `RSX_DEPTH_CLIP` | `1` | Depth clipping follows the game's depth clip / clamp control (near and far planes clip unless the game asks for clamping). `0` = always clamp depth, as before. |
| `RSX_DEPTH_RANGE` | `1` | The game's depth range (clip min / max) is honoured. `0` = always 0 to 1, as before. |
| `RSX_TWO_SIDE_LIGHT` | `1` | With two-sided lighting on, back-facing polygons use the vertex program's back colours. `0` = front colours on both sides. Log: `[VSX]`. |
| `RSX_FLAT_SHADE` | `1` | Flat shading mode draws colours without interpolation (D3D takes the first vertex's colour where PS3 takes the last). `0` = always smooth. |
| `RSX_FOG` | `1` | The fragment program's fog input is computed from the game's fog mode and parameters (linear, exp, exp2 and their abs forms), as on PS3. `0` = raw fog coordinate as before. |
| `RSX_BORDER_COLOR` | `1` | Textures in border address mode return the game's border colour outside the texture, per axis (U=wrap, V=border borders V only). Mirror-once-border mirrors first and borders past 1. Plain 2D samples are patched in the shader unless the honoured guest sampler (`RSX_GUEST_SAMPLER_ADDR=1`) already applies it (plain border mode). `0` = clamp to the edge as before. |
| `RSX_BC_UNALIGNED` | `1` | DXT (BC1/2/3) textures whose width or height is not a multiple of 4 (many HUD and menu pieces) are decompressed to RGBA8 on upload. D3D12 can only create such BC textures when the device reports unaligned block textures (Windows 11 runtimes); without that, creation fails and the HUD / menu highlight is missing (Windows 10). `2` = decompress only when the device lacks the support, `0` = old path (always create as BC). The log's `[EXT]` line shows the device support and `[BCALIGN]` the first such texture. While they are decompressed, texture packs (`RSX_TEXDUMP` / `RSX_TEXPACK`) see them as colour textures (dumped as `.png`, with a different key than the `.dds` an older version dumped). |
| `RSX_ALPHA_FACTOR` | `1` | Blend CONSTANT_ALPHA uses the device's alpha blend factor (D3D12 OPTIONS13) when supported; otherwise the blend constant is splatted to its alpha when only CONSTANT_ALPHA is used. `0` = never use the device alpha factor (splat fallback). The pipeline manifest records the device caps (alpha factor, back-face stencil masks, depth bounds); a manifest from other caps (GPU/driver swap, toggling this) is discarded and re-recorded. |
| `RSX_LINE_AA` | `1` | Line smoothing turns on antialiased lines. `0` = aliased lines. |
| `RSX_FP_EXTOPS` | `1` | Fragment-program ops DDX, DDY, TXD, DST, LIT, STR, SFL, BEM, DP2A, RFL, TEXBEM and TXPBEM are translated as RPCS3 does (derivatives in game pixels with the game's window Y direction). `0` = these ops are dropped as before. |
| `RSX_FP_RFL` | `0` | Reflection op RFL: `0` = the NVIDIA formula `2*dot(a,b)/dot(a,a)*a - b` (axis need not be unit length). `1` = RPCS3's `reflect(a, b)`. |
| `RSX_FP_PRECISION` | `1` | Accuracy pass: fragment-program register precision as on RSX and in RPCS3 (FragmentProgramDecompiler SetDst / ClampValue with native half types). Every write to an H register is rounded through fp16 (finite values clamped to Â±65504 first, so it never makes a new Inf), and OPDEST precision 2 / 3 (fixed12 / fixed9) clamps the result to [-2, 2] / [-1, 1] with NaN -> 0, except NRM, MIN, MAX, SIN, COS, RFL, FRC, LIT, LIF, LG2 and H-to-H MOV, which RPCS3 exempts. All 329 R1 fragment programs change text, so every shader is compiled once again. shaderscan v1.0.5 (`tools\shaderscan.version`) builds the same text (it reads `RSX_FP_PRECISION`, `RSX_VTX_EXACT` and `RSX_GUEST_SAMPLER_ADDR` from the game's settings), and `shaderseed\pso_seed_r1.txt` was re-keyed with `python tools\shader_seed.py rekey <SHADERSCAN_KEYMAP file>` (all 1732 pipelines mapped, including the 199 recorded at another `RSX_RES_SCALE`). `0` = fp32 registers with only `_sat` applied (old). Launcher: Advanced â€º Testing (new fixes) â€º *Accurate shader precision*. |
| `RSX_VTX_EXACT` | `1` | Accuracy pass: S1 vertex attributes are normalised as `(x + 0.5) / 32767.5` and CMP (11/11/10-bit packed normals) as the 16-bit fixed point they widen to divided by 32767, as RPCS3's vertex fetch does. Applies to the CPU fetch, the fast fetch plan and the GPU fetch shader. `0` = `x / 32767` and `x / 1023`, `x / 511` (old). Launcher: Advanced â€º Testing (new fixes) â€º *Accurate model data*. |
| `RSX_TEXCSUM_EXACT` | `1` | Accuracy pass: the per-bind test for a changed texture hashes every byte the upload reads (four 64-bit lanes): level 0 with its row pitch padding, all six cube faces at the face stride, and the lower mip levels the upload decodes; before, 1024 / 128 sampled words of level 0 (`w*h*bpp`) only, so an update the samples miss is still uploaded on the next bind (RPCS3 gets the same from page write protection). Costs CPU time per textured bind; `RSX_TEXCSUM_QUICK` is ignored while on. `0` = the sparse sums (old). Launcher: Advanced â€º Testing (new fixes) â€º *Notice every texture change*. |
| `RSX_CUBE_FACE_EXACT` | `1` | Accuracy fix: cube map face stride as RPCS3 lays it out (`get_subresources_layout_impl`). Each face is its whole mip chain (mip count clamped to the levels the size has), DXT levels use the format's block size (8 bytes for DXT1, 16 for DXT2/3/4/5), swizzled and DXT faces start 128-byte aligned, and linear faces use the texture's row pitch with no alignment. Before, every DXT cube counted 8-byte blocks, so faces 1-5 of a DXT3/DXT5 cube were read from the wrong guest offset. The change check covers the same range. `0` = the old stride. Launcher: Advanced â€º Testing (new fixes) â€º *Accurate cube map faces*. |
| `RSX_LOD_BIAS_SCENE` | `1` | Accuracy fix (DLSS / FSR / XeSS below native): the upscaler's negative texture LOD bias only goes to the guest samplers of draws rendered at the reduced scale (scene draws before the frame's upscaler pass, the same test as the viewport reduction). HUD, menus, post-processing, shadow maps and other targets render at the output resolution and keep the game's own mip selection, as R2/R3 scope it. A hand-set bias (`RSX_LOD_BIAS` / `PORT_UPSCALE_LOD_BIAS` = a number) still applies to every sampler, and so does `RSX_GUEST_SAMPLER=0`. `0` = every guest sampler (old). Launcher: Advanced â€º Testing (new fixes) â€º *Sharper textures only in the upscaled scene*. |
| `RSX_TEX_WRITEWATCH` | `1` | Same result as the full hash, much cheaper: the guest reservation is made with `MEM_WRITE_WATCH`, and each texture check asks Windows which 4 KB pages of that texture's source range (the same faces / mips / padded rows as the hash) were written (query and reset in one call; a reported page gets a new generation number so other textures on the page still see it). The texture is re-uploaded exactly when a page changed, like RPCS3's page protection, without reading it. Measured outside the game: 0.7 Âµs (64 KB) to 30 Âµs (16 MB) per check instead of 4.7 Âµs to 1.85 ms for the hash; file reads into guest memory (cached and unbuffered) are reported. Ranges the watch cannot answer are hashed: with `PORT_LARGE_PAGES` the first 512 MB of the guest (main memory, in large pages, which Windows cannot watch), and everything if the reserve with `MEM_WRITE_WATCH` fails. With large pages the rest of the guest space, RSX local memory included, is still watched. `2` = also hash and log `[TEXWATCH] MISMATCH` if the watch said clean but the bytes changed (debug); `0` = hash only (old). Launcher: Advanced â€º Testing (new fixes) â€º *Notice texture changes (fast exact check)*. |
| `R1_RT_READSTAMP` | `1` | Accuracy fix: on the RSX a render target is VRAM and keeps its pixels until something overwrites it. When the offscreen RT pool (256 slots) is full, the port retires or retargets a slot, and nothing is written back to guest memory, so a later read of that address uploads guest memory (zeros or stale CPU data). The pool used to rank slots by their last use as a *target* only, so a surface drawn once and sampled every frame could be chosen. Now a slot sampled (texture unit the program reads, or an NV3089 source) in this batch or the previous one is not retired or retargeted, and the LRU key is the later of its last draw and last read, as the depth pool already does; if every slot is protected the old choice is made. Only the variant a read resolves to (latest target / latest colour write at that address) is protected; older same-address variants stay reusable. Only changes anything when the pool is full; no per-draw cost when `0`. `0` = rank by target use only (old). Launcher: Advanced â€º Testing (new fixes) â€º *Keep render targets that are still being read*. |
| `RSX_MIRROR_HW` | `1` | Accuracy fix: a texture unit set to MIRROR (2) or MIRROR_ONCE (6, 8) on its mirrored axes is sampled through its guest sampler's own D3D12 MIRROR / MIRROR_ONCE mode alone, as RPCS3 does (VKFormats vk_wrap_mode). Before, the shader also folded the coordinate (`rsx_sampm`), so the LOD came from the folded coordinate and a 2x2 quad across a fold line picked too sharp a mip. Units in mode 7 (mirror once + border), clamp-replaced or rescaled units, and units without a guest sampler keep the shader fold. Launcher: Advanced â€º Testing (new fixes) â€º *Mirrored textures sampled like the PS3*. `0` = old (always folded in the shader). |
| `R1_MV_MRT` | `0` | FSR / DLSS / XeSS motion vectors from the scene pass itself. Today the motion pass draws every opaque scene draw a second time (10-25% of scene GPU time at 4K). With `1`, a scene draw whose result the motion pass would reproduce exactly gets an MRT variant of its pipeline: its VS also runs the previous-frame transform and its PS writes the motion and depth targets after its colour, and the motion pass skips it. Only draws after the segment's last depth clear / depth-writing draw that writes no motion, before any unsafe draw left to the motion pass (one that does not write depth with LESS/LEQUAL/ALWAYS or comes before a depth-raising draw), with LESS/LEQUAL, no alpha test / KIL / stencil / polygon offset / depth bounds / logic op, and the motion pass's exact viewport and scissor; the rest keep the second pass. Known differences, on coplanar ties only: the motion pass pulls its depth 16 units nearer (`RSX_FSR_MV_BIAS`) and compiles its own copy of the VS. Scene draws are not recorded on the replay worker threads (`RSX_MT_REPLAY`) while on. `2` = draw both, write the scene pass's motion into separate targets and log `[MV-MRT] diff` every 120 frames (pixels that differ, largest difference); `[MV-MRT]` stats every 600 frames. Default off until tested. Launcher: Advanced â€º Testing (new fixes) â€º *Motion vectors from the scene pass (MRT)*. |
| `RSX_FSR_MV_CUTZ` | `64` | Accuracy fix (DLSS / FSR / XeSS / frame generation ghosting): the motion pass redraws alpha-tested / KIL draws (grass, fences, branches, wires) as whole cards against the final scene depth, so the see-through part of a card in front of a wall or the ground stamped the card's depth and motion over what is behind it: invisible wedge and spike shapes with wrong motion, which the upscaler and frame generation smear. Now the scene depth is copied once per frame (only when such a draw is replayed) and those draws keep a pixel only where their depth matches the scene depth within this tolerance (D24 units, plus the draw's own depth slope). Measured with a still camera: world pixels with false motion 4.7% â†’ 0.5% (what is left is real grass sway). `0` = whole cards (old). |
| `RSX_SHADOW_BORDER` | `1` | Accuracy fix: shadow-map (depth compare) taps on a BORDER edge compare the reference against the border colour's R, and outside the map the guest address mode decides, as RPCS3's border-coloured compare samplers do. Shader text is unchanged when the border always passes on both BORDER axes: with the RSX's reversed compare that is GEQUAL (`reference <= depth`, what Fall of Man uses) with a white border, or LEQUAL with a border of 0. Launcher â€º Advanced â€º Testing (new fixes) â€º "Exact shadow-map edges". `0` = taps outside the map always lit (old). |
| `RSX_ALPHA_FLOAT_RT` | `1` | Accuracy fix: on FP16/FP32 colour surfaces (formats 0xB-0xD) the alpha test compares the unquantised alpha with the half/float `ALPHA_REF`, as RPCS3 does (it quantises only for 8-bit framebuffers). 8-bit targets are unchanged. Launcher â€º Advanced â€º Testing (new fixes) â€º "Exact alpha test on HDR targets". `0` = always quantised to 8 bits with an 8-bit ref (old). |
| `RSX_CLIP_OUTMASK` | `1` | Accuracy fix: a user clip plane clips only when its vertex-program output (`VERTEX_ATTRIB_OUTPUT_MASK` UC0-UC5, bits 6-11) is on, as RPCS3 writes `gl_ClipDistance`. Launcher â€º Advanced â€º Testing (new fixes) â€º "Clip planes only when the shader writes them". `0` = every enabled plane clips (old). |
| `RSX_WINDOW_OFFSET` | `1` | The game's window offset moves the viewport and scissor inside the render target, as on PS3. `0` = ignored as before. |
| `RSX_MIRROR` | `1` | Textures in mirror-once address modes are mirrored in the shader (D3D12 has no mirror-once-border mode; mirror-once-border axes always mirror, as part of the border path). `0` = no mirror rewrite for the other mirror-once modes. |
| `RSX_FEATCOV` | `0` | Graphics feature trace (diagnostic, off by default; `1` = on): every RSX method, render state value and shader op the game uses is listed once in `run.log` as `[featcov]` lines, each marked with what this renderer does with it (real / noop / ignored / unhandled). Summarise with `python scripts\featcov_report.py run.log`. Costs about 2.5 ns per method write when on. |
| `RSX_FEATCOV_SEC` | `60` | Seconds between `[featcov]` dumps (only newly seen items); a final dump is always written at exit. `0` = only at exit. |
| `PORT_DLSS_RESET_CUTS` | `0` | `1` = also reset the DLSS / FSR / XeSS history when the render or output size changes. |
| `AUDIO_P1_DECOMB` | `1` | Movie audio de-comb: the game copies the stereo movie track to the side surrounds about 4.6 ms late, and folding that back into stereo sounds hollow ("tin can"). When the sides are detected to be the delayed fronts they are faded out of the stereo fold (loudness compensated). `0` = old fold. Log: `[audio] port 1 de-comb on`. |
| `AUDIO_P1_DECOMB_LAG` | `222` | Delay in samples (48 kHz) that the de-comb looks for. |
| `RFOM_FOV_ANYCAM` | off | `1` = zoom-matched mouse speed follows any camera's FOV (old behaviour); by default only the player's view camera counts. |
| `RFOM_ZOOM_SENS` | `1.0` | Zoom-matched mouse speed when aiming / scoped: 1 = a mouse move covers the same part of the screen zoomed or not, 0 = off, up to 2. |
| `PAD_AIM_CENTER` | `6` | The game ignores a zoom (R3) press while the right stick / mouse look is turning (GitHub #37: zoom didn't engage, or hold-to-zoom didn't let go, while rotating). Each zoom press centres the right stick the game reads for this many frames (at most 250 ms) so it counts; mouse turning keeps going. `0` = off (old). |
| `RFOM_PAUSE_PRESS_ASPECT` | `1` | Ultrawide / custom aspect: Start or Select pressed in play, with the game stopping right after, switches the picture to 16:9 at once, so the pause menu and documents book don't flash stretched while they fade in (GitHub #2). `0` = only once the pause menu's text loaded (0.4.3). |
| `RFOM_KEY_PROMPTS` | `1` | `0` = no keyboard / Xbox prompt text (PlayStation prompts always). |
| `RFOM_PC_TEXT` | `1` | PC wording in the game's text, all languages: "PLAYSTATIONÂ®3" â†’ "PC", "PLAYSTATIONÂ®Network" â†’ "online service", HDD / save-icon / power-off warnings and "press and hold the PS button" â†’ PC wording ("Press F10 to quit the game."), "wireless controller" â†’ "controller". Only the text in memory changes (the game files aren't touched). Log: `[prompts] text file: N console wording(s) -> PC wording`. `0` = the original console wording. |
| `RFOM_SPEAKERS` | auto | Speaker layout: 6 = 5.1, 8 = 7.1, 2 = the game's stereo layout. Unset: 8 when the host output is 7.1, 6 on 5.1, 2 on stereo. |
| `RFOM_SURROUND_WATCHDOG` | 1 | With a 5.1 / 7.1 layout, watches the game's mixer: when a stale stereo copy of its channel mask lands after the surround setup (the session would play front left / right only), the game's own speaker-mode setter is run again (GitHub #52; `[audio] surround channel mask lost ... re-applied` in run.log). `0` = off. |
| `RFOM_SURROUND_INIT_FIX` | 0 | 0.4.2's attempt at #39 / #52: the sound engine's first (stereo) bus count is set to the surround one. Off after 0.4.3: it made the lost channel mask more likely, not less (the surround watchdog fixes it instead). `1` = 0.4.2 / 0.4.3 behaviour. |
| `PORT_AUDIO_CHANNELS` | auto | Host output channels: 2 / 6 / 8 (`stereo` / `5.1` / `7.1`). Unset: the Windows default device's mix format; a 5.1 / 7.1 device gets every PS3 channel on its own speaker (L R C LFE, Ls/Rs on the side pair, Lb/Rb on the back pair). The `[audio] host output:` log line shows what was opened. |
| `PORT_AUDIO_SWAP_SURROUND` | `0` | `1`: PS3 Ls/Rs to the back speakers and Lb/Rb to the sides (if 7.1 surrounds sound swapped). |
| `PORT_AUDIO_SPU_BOOST` | `1` | The SPU lane running the game's sound list (workload 5) runs above normal priority while it does, so low-fps CPU load doesn't cut the sound out. `2` = highest, `0` = off. `PORT_AUDIO_SPU_WID` picks another workload. Log: `[audio] sound SPU lane boost:`. |
| `RFOM_NATIVE_BUCKETER` | `0` | CE build: `1` = native C++ render bucket sort on the PPU instead of the SPU bucketer job (same output). Off by default: slower in York (3/3 pairs). |
| `R1_NATIVE_JOBS` | `107` | CE build: hex mask of native SPU job kernels (eC080 filters 1 + 2, eC400 filters 4 + 100). `707` also runs the igGeomCullClip loops natively (6dc2 42C8 200 + 4410 400; bit-exact, York 2/3 pairs, so still off). `800` = 96bc RenderMats 4650 loop (bit-exact fixture, not benched yet; e.g. `907`). `0` = lifted SPU code. |
| `SPU_FLOAT_RZ` | `1` | CE build: SPU float math runs with the host FPU in round-toward-zero + flush-denormals mode (what the SPU does natively), so the lifted SPU code uses plain float instructions instead of exact emulation. Every float op of all 18 lifted R1 SPU programs is bit-exact this way (offline check); York +4.8 fps, 3/3 pairs. `0` = exact emulation (old behaviour). |
| `R1_NJ_STATS` | on in `RFOM_BENCH` | CE build: native SPU kernel table in the benchmark summary: per kernel bit native vs lifted entries per frame, igGeomCullClip bulk passes (calls, declines by reason, iterations) and WWS job ms/frame per job module image (igGeomCullClip marked). `0` = off, `1` = also counted outside benchmarks. |
| `R1_GCC_CAP` | `0` | CE build, diagnostic: capture `<n>` igGeomCullClip slots (6dc2 driver loop: slot LS + registers, every GET/PUT with its bytes, LS after the slot) to `logs\gcc_cap.bin` (`R1_GCC_CAP_FILE`) after `R1_GCC_CAP_SKIP` slots (default `3000`), whole chains on one lane. Input for the offline split fixture `project\tests\native_ce\gcc_split`. |
| `RFOM_GRASS_FIX` | `1` | Effects SPU job frees the buffer block it used (fixes the rare level-1 grass hang). `0` = original code. |
| `RFOM_HIFPS30` | `1` | Master switch for the 30 Hz gameplay fixes above 30 fps (`project/rfom_hifps30.cpp`). `0` = all off. |
| `RFOM_HIFPS_LEAP` | `1` | Swarmer leap above 30 fps: carries the 30 fps animation leftover into the next clip, so leapers don't start inside the floor. `0` = original value. |
| `RFOM_WAITSTAT` | `1` | Scripted benchmark summary lists the game's SPU job-list waits (polls 0x5290DC / 0x5296E4 by caller: count, total ms, ms/frame, max ms), whole calls of the tagged wait functions (0xB7B8C, 0x70408, 0x10A530, 0x91CA0, 0x1C05C) and the RSX label waits (0x7F01C flip label, 0x91CA0 report; 0xD7570 is the PPU worker-job wait, not RSX, so its walker split is only context) split into walker catch-up (`get` reached `put`) vs after; `project/rfom_waitstat.cpp`. `0` = off. |
| `GCM_FLIP_TRAILER` | `1` | CE build: after a FIFO flip stops the walker's pass, the NV406E semaphore offset/release pairs right after it (R1's end-of-kick label 0x41, polled by 0x7F01C next frame) are executed in the same pass, as the RSX does; `project/tests/native_ce/flip_trailer.inc`. `0` = label written on the next pass. |
| `RFOM_REPORT_NOWAIT` | `1` | CE build: the ZPASS report poll (0x91CA0) does not wait for the walker when the report's value word already reads 0xFFFF (the value the CE walker always writes); `project/rfom_waitstat.cpp`. `0` = wait for the timestamp. |
| `RFOM_PROFILE` | `0` | `1` = in-process profiler over the scripted benchmark: samples every thread's instruction pointer (`RFOM_PROFILE_HZ`, default 1000; only threads that ran at least `RFOM_PROFILE_MINCYC` cycles, default 50000), polls thread states/wait reasons every `RFOM_PROFILE_STATE_DIV` ticks (default 40) and frame times, up to `RFOM_PROFILE_MAX_S` (120) s. Files `profile_*` in the run folder; `project/tests/native_ce/r1_profile_sum.py` summarises them. `project/rfom_profile.cpp`. |
| `RFOM_DRAWCENSUS` | `0` | `1` = benchmark summary lists the draw-bucket dispatcher (0x6FEB0) calls per (bucket, callback): records, callback CPU time, FIFO KB, BEGIN and index counts per frame; every span goes to `drawcensus.bin` in the run folder. FIFO CALLs (moby subroutines; IO offset + ioBase at 0x102A8988) are followed to their RETURN and counted (`sub/f` column); spans with other jumps or unresolvable CALLs are counted in `flow`. `project/rfom_native_draw.cpp`. |
| `RFOM_NATIVE_SHADOW` | `0` | `1` = also rebuild the tie main pass (0xA9F00) FIFO natively and compare it word by word with the game's (shadow only, nothing is submitted); accepted / rejected counts and the first rejects go to the summary. Implies `RFOM_DRAWCENSUS`. |
| `RFOM_LS_FILL` | `1` | CE build: the sound-mixer job's memory allocators clear new blocks with one native fill instead of a lifted 16-byte store loop (same bytes and registers; `tools/r1_ls_fill.py`). `0` = lifted loop. |
| `RFOM_GORE` | `1` | Full gore (as the US release); `0` = the console setting, `-1` = reduced. |
| `PS3_MUTE`, `PS3_NO_AUDIO` | off | Mute / disable audio. |

Not included, and why: MSAA (the renderer's render targets are shared with PS3-format readbacks and post-process passes that expect single-sample surfaces; FSR / DLSS anti-aliasing covers it); a higher-precision depth buffer (the game's depth is read back in PS3's 24-bit format by its own effects; changing it risks shadow and depth-test artefacts).
