# Resistance: Fall of Man: native PC port

A native Windows version of the PS3 game *Resistance: Fall of Man*. Nothing is emulated: the game's own code is translated and built into a real PC program, on your PC, from your own copy of the game. It has its own Direct3D 12 renderer with NVIDIA DLSS / DLAA, AMD FSR 3.1 and Intel XeSS, high frame rates, ultrawide, and real keyboard and mouse controls.

> ⚠️ **Beta.** Every chapter has been played on my PC, and a player finished the whole campaign on 0.3.1 ([#48](https://github.com/miroslavdanutalexandru-alt/Resistance-Fall-of-Man-Recomp/issues/48)), but I haven't completed it in one run yet. Some crashes or freezes may still happen: please [report them](docs/REPORTING.md).

**Performance on my PC** (Ryzen 5 5600X, GeForce RTX 5070, 32 GB RAM, Windows 11, 1080p): about **52-59 fps** on average, close to the 60 fps target; the slowest 1% of frames are around 21-28 fps. Measured with the port's frame-time report (`PORT_FRAMETIME=1`, gameplay only) in short sessions across different levels; your numbers depend on your PC, the level and the settings.

> **No game files and no translated game code are distributed**, in this repository or in the installer. You need your own copy of the game. Setup builds the game on your PC from that copy, and nothing it makes ever leaves your PC. ([Details](docs/TECHNICAL.md#how-it-works))

**New in 0.4.1-beta:** the Compendium (weapons, enemies and intel from your own game files, on the launcher's Extras page), a Setup time estimate for your PC and fewer antivirus false alarms. See the [changelog](docs/CHANGELOG.md).

## What you need

- Windows 10 or 11 (64-bit).
- A CPU with AVX2 (Intel 4th generation or newer, or any AMD Ryzen). Older CPUs get a slower version automatically.
- A DirectX 12 graphics card. DLSS needs a GeForce RTX card; every other card uses FSR 3.1 or XeSS.
- Your own copy of **Resistance: Fall of Man, US disc (BCUS98107), version 1.00** (an ISO, or the folder with `PS3_GAME` in it, the same kind RPCS3 uses). Other regions and patched versions are not supported yet.
- About 25 GB of free disk space and an internet connection for setup.

Full requirements and measured build times: [docs/INSTALL.md](docs/INSTALL.md).

## Install

1. Download the release zip from the [Releases page](https://github.com/miroslavdanutalexandru-alt/Resistance-Fall-of-Man-Recomp/releases) and unzip **all** of it to a folder **with no spaces** in the path, for example `C:\Games\ResistancePort`.
2. Run **`Setup.exe`**. It isn't code-signed: if Windows says *"Windows protected your PC"*, click **More info → Run anyway**.
3. Pick your game: **ISO...** or **Folder...**. Setup checks it straight away and tells you if it can't be used.
4. Click **Install** and wait (roughly 30-75 minutes the first time). Setup asks before installing the free build tools it needs, then builds the game and starts the launcher. If it stops (error, sleep, power cut), run `Setup.exe` again and click **Resume**.

Manual install, game copies that are not accepted, uninstalling and troubleshooting (SmartScreen, antivirus, low memory): [docs/INSTALL.md](docs/INSTALL.md).

## Updating

The launcher updates itself: when a new version is out it downloads it, rebuilds only what changed and keeps your settings, saves and game copy. If anything fails, the old files are put back. Prefer to be asked first? Set **Updates** to **Notify** (or **Off**) in the launcher.

You can also update by hand: unzip the new release **over** your port folder (overwrite the files) and run `Setup.exe` again. Some updates take a while to rebuild, and the shaders are compiled once more on the first start after an update.

## Playing

Start **`Launcher.exe`** (or the desktop shortcut). On first start it detects your hardware and picks recommended settings; everything can be changed there, and many options also in game under *Options > PC SETTINGS* or the **F10** menu.

**Default keyboard and mouse controls** (all rebindable in the launcher):

| Action | Key | Action | Key |
|---|---|---|---|
| Move | W A S D | Fire / alternate fire | Left / middle mouse |
| Jump | Space | Zoom / aim | Right mouse |
| Crouch | Shift or C | Reload | R or mouse 4 |
| Use / interact | F | Melee | Mouse 5 |
| Throw grenade | G | Weapon wheel | E |
| Change grenade | Mouse wheel | Pause / journal | Esc / Tab |

| Key | What it does |
|---|---|
| **F10** (or hold Esc / Start) | PC menu: Resume, PC options, Quit to Desktop |
| **F3** | Performance overlay |
| **F12** or **PrtScn** | Screenshot (saved in `screenshots`) |
| **F8** | Free / capture the mouse cursor |
| **Alt + Enter** | Window / fullscreen |

Xbox and PlayStation controllers work and can be swapped at any time; button prompts follow the device you use. **Local co-op (split-screen)** is in the launcher's Controls page. Full controls, controller and co-op details: [docs/CONTROLS.md](docs/CONTROLS.md).

## Features

- **60 fps and higher** (30 to 165, or unlimited), with correct game speed at every frame rate.
- **DLSS / DLAA, FSR 3.1, XeSS**, NVIDIA Reflex, and experimental **Frame Generation** (DLSS on RTX 40 / 50, FSR 3 elsewhere).
- Render resolutions up to 4K, **ultrawide** (HUD kept at 16:9), field of view slider.
- **Real mouse look** (not stick emulation), rebindable keys, separate melee and interact keys, gyro aiming, modern stick aiming.
- **PC remaster options**, all off by default: motion blur, colour grading, headphone 3D audio, surround sound, ambient occlusion and more. One switch returns to the original PS3 look.
- **Launcher** with hardware detection, presets (including Steam Deck / handheld) and automatic updates.
- **Achievements** (fan-made), PS3-style trophy pop-ups, **texture-pack support** (for modder-made packs), mods folder, Discord status, benchmark mode.
- Saves in *Saved Games* with automatic backups; crash and freeze reports are written automatically.
- Steam Deck / Linux through Proton (experimental).

All features and options in detail: [docs/FEATURES.md](docs/FEATURES.md) and [docs/SETTINGS.md](docs/SETTINGS.md).

## Shaders: fewer stutters on first play

A game like this has to prepare ("compile") a graphics shader the first time it shows something new, and that causes a short stutter. To avoid it:

- **Before the game starts**, it compiles every shader it already knows, with a *Compiling shaders N / M* bar. You can skip it with Esc.
- **shaderscan**, a small tool Setup downloads, prepares the shaders from **your own** game files.
- **A shared shader list** ships with the port: the shaders seen in a full playthrough (1,732 of them). It contains only identifiers, no game data or shader code, so those shaders are ready before you ever reach a level.

**You can help:** after playing, open the launcher's **Saves & tools** page and click **Export discovered shader pipelines**. It writes `shadercache\my_pso_seed_r1.txt` (nothing is uploaded); send me that file in a [GitHub issue](https://github.com/miroslavdanutalexandru-alt/Resistance-Fall-of-Man-Recomp/issues), and the shaders you found will be in the next release for everyone. Technical details: [docs/TECHNICAL.md](docs/TECHNICAL.md#shader-precompile-and-rebuilding-the-shader-cache).

## How it works

- Setup decrypts the game's program from your copy and translates its PowerPC (PPU) and SPU code into C/C++ (static recompilation), re-applies this port's own fixes to that code, and compiles it into a normal Windows program with clang. Nothing is emulated at run time.
- [ps3recomp](https://github.com/sp00nznet/ps3recomp) (by sp00nznet, modified here) replaces the PS3 system: memory, threads, file system, audio, input and SPU scheduling.
- Graphics: the game's RSX commands and shaders are translated to this port's own **Direct3D 12** renderer, with DLSS / DLAA, FSR 3.1 and XeSS.

### Insomniac engine quirks

- **Built around SPU jobs.** The main game thread hands collision, particles, animation and other work to the PS3's SPU co-processors and waits for the answers. On a PC those jobs run as translated code on ordinary CPU threads, so in heavy fights the frame rate is set by the main thread and those jobs, which is why a fast CPU helps most.
- **Busy-wait loops.** The game's own loops that wait for SPU jobs call a "pause a moment" routine that did nothing once translated, so the main thread burned a CPU core flat out; the port gives it a real pause.
- **Made for 30 fps.** The game clock has minimum frame times, and some movement code assumes a 30 fps step: above about 75 fps the hero could not start walking. The port patches these so 60 fps and higher work.
- **Shaders are made on the fly.** Every PS3 shader has to be translated and compiled for your graphics card the first time it is seen, which causes stutters. A shared list of the shaders seen in full playthroughs, plus [shaderscan](https://github.com/miroslavdanutalexandru-alt/shaderscan), compiles them before you play.

### Why not a native renderer?

This port already has its own Direct3D 12 renderer. Most of the speed-ups since then came from the CPU side (SPU job waits, wait loops, thread placement), because that is where the heavy scenes spend their time. A renderer can't make the game's own code run faster.

The full technical notes are in [docs/TECHNICAL.md](docs/TECHNICAL.md).

## Known issues

- Frame rate drops in some heavy areas, sometimes with audio crackle.
- Falling through the floor has been seen a few times (a safeguard tries to put you back).
- Rare shadow flicker, rare FSR ghosting on the sky, stray triangles on out-of-bounds water.
- Frame Generation is experimental and still shows some artifacts.
- Cutscenes jitter slightly.
- Every chapter has been played, but not the whole campaign in one run, so a few bugs may still be waiting in places nobody has reported yet.

Full list with details: [docs/FAQ.md](docs/FAQ.md#known-issues).

## Future plans

No dates; priorities depend on what testers report (details in [docs/ROADMAP.md](docs/ROADMAP.md)).

- Fix the remaining freezes, and falling through the floor in rare spots.
- Fewer frame-rate drops in heavy areas.
- **Online co-op** through community servers.
- Possibly one launcher for all three Resistance ports.

**PC remaster ideas** (optional, like the remaster options already in; some need a lot of research and may not turn out possible):

- Free-camera **photo mode**.
- **Contact shadows** and **volumetric fog / god rays**; research into **ray-traced shadows and reflections**.
- **1-9 number keys** to pick weapons directly.
- No **letterbox bars** in cutscenes, and a background box behind subtitles.
- Full-rate animation for distant characters.
- **Two-monitor split-screen** with keyboard + mouse for one player.

## Reporting problems

Please describe how to reproduce the problem and attach `logs\run.log` (plus `logs\crash\` after a crash). How and where to report: [docs/REPORTING.md](docs/REPORTING.md).

## More documentation

| Page | What's in it |
|---|---|
| [CHANGELOG](docs/CHANGELOG.md) | What changed in each version |
| [INSTALL](docs/INSTALL.md) | Requirements, install, updating, troubleshooting, Steam Deck / Linux |
| [CONTROLS](docs/CONTROLS.md) | Keyboard, mouse, controllers, local co-op, online |
| [FEATURES](docs/FEATURES.md) | Frame rate, DLSS / FSR, ultrawide, audio, mods, texture packs, achievements, saves |
| [SETTINGS](docs/SETTINGS.md) | Every launcher setting and advanced switch |
| [TECHNICAL](docs/TECHNICAL.md) | Shaders, performance work, how the port works |
| [FAQ](docs/FAQ.md) | Common questions, status and known issues |
| [ROADMAP](docs/ROADMAP.md) | Future plans |
| [RELEASE_HISTORY](docs/RELEASE_HISTORY.md) | Full technical release notes |

## Credits and licences

- Original Resistance: Fall of Man recomp: [Psyykosis](https://github.com/Psyykosis/Resistance-Fall-of-Man-Recomp). This fork adds DLSS / FSR 3.1, the PC menu, ultrawide, the performance work and the other PC features above.
- ps3recomp, by Ned Heller / sp00nznet: MIT.
- SoundTouch 2.4.1 by Olli Parviainen (audio time stretching), in `ps3recomp/third_party/soundtouch/`: LGPL-2.1 (`COPYING.TXT` there).
- at3_standalone, FFmpeg's ATRAC3 / ATRAC3plus decoders made standalone by the PPSSPP project (PPSSPP commit `ebc151f`), in `ps3recomp/third_party/at3_standalone/`: LGPL-2.1-or-later (`COPYING.LGPLv2.1` there). Like SoundTouch it is linked statically; this repository is the source you need to relink it with a modified version.
- AMD FidelityFX SDK (FSR 3.1), the DLLs in `tools/ffx_bin/`: MIT, © Advanced Micro Devices. FSR 3 frame generation (`amd_fidelityfx_framegeneration_dx12.dll`, SDK 2.3.0, MIT) is downloaded by Setup into the same folder.
- NVIDIA DLSS SDK v310.9.16, downloaded during setup into `tools/dlss/` only after you accept NVIDIA's licence: NVIDIA RTX SDK licence (`tools/dlss/LICENSE.txt`), not part of this repository. It is used only by the separate DLSS bridge DLL that build.bat builds on your PC. This port uses NVIDIA DLSS; NVIDIA, GeForce RTX and NVIDIA DLSS are trademarks of NVIDIA Corporation.
- NVIDIA Streamline SDK 2.14.16 (DLSS Frame Generation), downloaded during setup into `tools/streamline/` only after you accept NVIDIA's licences, and not part of this repository: the SDK and `sl.*.dll` are MIT (`tools/streamline/license.txt`, third-party notices in `tools/streamline/3rd-party-licenses.md`); `nvngx_dlssg.dll` (DLSS Frame Generation) is under the NVIDIA RTX SDK licence (`tools/streamline/bin/x64/nvngx_dlss.license.txt`) and Reflex under `reflex.license.txt`. `build.bat` builds the bridge `rfom_dlssg.dll` and copies the unmodified DLLs next to the game. NVIDIA DLSS Frame Generation and NVIDIA Reflex are trademarks of NVIDIA Corporation.
- NVIDIA NVAPI SDK (headers and `nvapi64.lib`, statically linked for Reflex), in `tools/nvapi/`: MIT licence (`tools/nvapi/License.txt`).
- Intel XeSS SDK 2.1.1 (runtime `libxess.dll` and headers), downloaded during setup into `tools/xess/` only after you accept Intel's licence, and not part of this repository: Intel Simplified Software License (`tools/xess/LICENSE.txt`, third-party notices in `tools/xess/third-party-programs.txt`). `build.bat` copies the unmodified `libxess.dll` next to the game; reverse engineering it is not allowed. Needs the Visual C++ 2015-2022 runtime (14.40 or newer).
- FFmpeg 7.1 (the BtbN `win64-lgpl-shared-7.1` build: unmodified `avcodec-61`, `avutil-59` and `swresample-5` DLLs), downloaded during setup into `tools/ffmpeg_bin/` for the game's videos and audio (the H.264, MPEG-2 video and AC-3 decoders): LGPL-3.0-or-later (`tools/ffmpeg_bin/LICENSE.txt`; `tools/ffmpeg_bin/SOURCE.txt` says where it came from and where its source is). It is loaded at run time and is not part of this repository. The FFmpeg headers in `ffmpeg/include/` are LGPL-2.1-or-later (see each file).
- RPCS3 (`key_vault.cpp`), downloaded during setup and used only to decrypt your own copy.
- The port's own code: MIT, see `LICENSE`.

## Support

This port is free and always will be: no paid builds, no early access and no perks. It is a fan project made in my spare time.
If you enjoy it and feel like buying me a coffee, it's genuinely appreciated and keeps the late-night debugging going ☕
[buymeacoffee.com/damiro98](https://buymeacoffee.com/damiro98)

A tip supports my own time and tools, such as [shaderscan](https://github.com/miroslavdanutalexandru-alt/shaderscan). It is not a payment for the game or this port, and nothing is unlocked by it. You still need your own copy of the game.
This port is built on Psyykosis' original recomp and on ps3recomp; they deserve the credit (and any coffee) just as much.

## Contact Psyykosis (original author)

Instagram: @psyykosis

Snapchat: @travisstodd2021

## A note from Psyykosis

I haven't been the most active lately on these recomp projects mainly because of price for the subscription to Claude, but I love seeing what the community has done with what I randomly decided to try and throw on Github one day. This project coincided within a month of the 20th anniversary of the game's release, which I only just now realized, and we've made more of a "remaster" at heart than Sony has. I have been considering getting back into these projects. I've added my Instagram and Snapchat to this repository so anyone can get into contact with me if needed. The reddit post I first posted this link at is my friend's profile, I had him post it for me as I don't have reddit anymore. I am excited to see what people do with Resistance 2 and 3!

*Resistance: Fall of Man* is © Sony Interactive Entertainment, developed by Insomniac Games. This is an unofficial fan project, not affiliated with or endorsed by Sony or Insomniac. Please own the game you play.
