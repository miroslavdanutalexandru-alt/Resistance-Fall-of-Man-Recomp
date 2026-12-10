# FAQ, status and known issues

**Do I need my own copy of the game?**
Yes: Resistance: Fall of Man, US disc (BCUS98107), version 1.00. Nothing from the game is included. See [Install](INSTALL.md#what-you-need).

**Setup says my game copy is not accepted.**
See [If your game copy is not accepted](INSTALL.md#if-your-game-copy-is-not-accepted).

**How do I update?**
The launcher updates itself by default (*Updates* = Auto-install); set it to *Notify* or *Off* to be asked first. You can also unzip the new release over your port folder and run `Setup.exe` again. Settings, saves and game files are kept. See [Install](INSTALL.md#setup-faq).

**Why does it say "Compiling shaders" when the game starts?**
The game prepares its graphics shaders before you play, so you get fewer stutters later. It is much faster after the first time, and you can skip it with Esc. See [Shader precompile](TECHNICAL.md#shader-precompile-and-rebuilding-the-shader-cache).

**Where are my saves?**
In *Saved Games*, with automatic backups. See [Saves](FEATURES.md#saves).

**Where is the log I should send with a report?**
`logs\run.log` in the port folder (plus `logs\crash\` after a crash). See [REPORTING.md](REPORTING.md).

**Does it work on Steam Deck / Linux?**
Experimentally, through Proton. See [Steam Deck / Linux](INSTALL.md#steam-deck--linux).

**What does "not yet tested in game" mean in the changelog?**
The fix was built and checked, but nobody has played through that spot with it yet. Every such fix has a switch to turn it off again; if one causes trouble, report it and I'll tell you how.

> The detailed part of the old README, moved here unchanged. Where the text says *see Section*, that section is on this page or on another one: [Install](INSTALL.md) · [Controls](CONTROLS.md) · [Features](FEATURES.md) · [Settings](SETTINGS.md) · [Technical](TECHNICAL.md) · [FAQ & known issues](FAQ.md) · [Changelog](CHANGELOG.md). Back to the [README](../README.md).

## Status

- I have played up to Cheddar Gorge. A player has reported finishing the whole campaign on 0.3.1 (issue #48), but the later levels have had much less testing, so problems are possible there.
- Crashes and freezes are rare. Crash and hang reports are written automatically (see *Crash and hang reports*), and the port can restart the game process after a freeze.
- The game is mostly CPU-bound and uses little GPU. CPU use and temperatures are far lower than when emulating the game.

## Known issues

- **Performance drops in heavy areas.** These come from the game's SPU jobs: they already run on three SPU threads at once, but many are chained (each waits for the previous), with the main thread waiting on the chain, so the cost is mostly latency rather than core count. The scheduler wakes only the thread that has work (`RFOM_SPU_WAKE`) and spreads SPU threads over free cores; `RFOM_SPU_WORKERS=auto` (experimental) adds virtual SPUs. A faster CPU helps most.
- **Audio crackle when the frame rate drops** in intensive spots, for example coming out of the crater at the start of York. Audio mixing is one of the SPU jobs. The audio buffer and time stretching (see [Audio](FEATURES.md#audio)) are meant to cover these drops; check the `[audio]` log line if it still happens.
- **Falling through the floor** has been seen a few times and hasn't been reproduced yet. A safeguard tries to put you back in place before the fall kills you.
- **Shadows can flicker** occasionally. Shadow-map edges now read the map with the game's own edge rule (`RFOM_SHADOW_TAPS`, on); this is the likely cause but is *not yet tested*, so please report if it still happens.
- **FSR can ghost** on some things, such as the sky, at rare moments. DLSS doesn't show this. Possibly fixed: FSR now uses fixed exposure like DLSS (`RSX_FSR_AUTOEXP`, *not yet tested*). When the camera is briefly lost, the sky now keeps some motion, which should ease the ghosting (`RFOM_CAM_FILL_DECAY`, *not yet tested*); the camera being lost now and then is not fixed.
- **Grimsby Cathedral: the Steelheads never break through the boarded door** after the first Leaper assault, so the game can't go on (GitHub #47). The wave waits until nearly all Leapers are dead; no frame-rate cause was found, so a Leaper stuck out of reach is the likely reason. A safety net (`RFOM_CATHEDRAL_ASSIST`, on, *not yet tested*) counts a Leaper that has been stuck out of reach (far away, or up in the rafters) and out of view for over 20 s as dead. If it still happens, please send `logs\run.log` and your save.
- **Cream / white screen** (GitHub #46): one player saw the 3D view turn a flat cream colour while the HUD still drew. It hasn't been reproduced and its cause is unknown. If it happens to you, send `logs\run.log`: the port now detects it and writes a `[cream-probe]` report there (`R1_CREAM_PROBE`).
- **Out-of-bounds water** (off the dock in Grimsby, under the bridge in Manchester) shows some stray triangles. The suspected cause (as on RPCS3 without *Write Color Buffers*): a draw takes its vertices from memory the GPU rendered into, which this renderer keeps only on the GPU. `RFOM_RTVTX_DBG=1` logs such draws as `[RTVTX]` lines; `RFOM_RTVTX_SKIP=1` drops them (stray triangles become missing pieces). Please send `logs\run.log` from a run with `RFOM_RTVTX_DBG=1` at those spots.
- **Rollers:** on RPCS3 they crashed the game unless OpenGL was used. Their level hasn't been reached on this port yet.
- **Ultrawide HUD:** the HUD is kept in a centred 16:9 area and edge-to-edge overlays are stretched (see *Ultrawide*); a HUD part the renderer cannot evaluate (drawn with many vertices at once) that should reach the screen edge may still stop at the 16:9 area, and markers attached to the world may sit off their targets. `RSX_HUD_FIX=0` = stretched HUD.
- **Frame Generation is experimental** (DLSS on RTX 40/50, FSR 3 elsewhere; off by default). Some artifacts remain: some ghosting at building entrances, and artifacts on the weapon (carbine) and at a distance. A hot patch is planned; reports are welcome.
- **Missing HUD / health bar or menu selection highlight:** some players see no HUD or health bar, or no highlight on the selected menu entry. Fixed in 0.3.1 (`RSX_BC_UNALIGNED`): on Windows 10 the HUD and menu textures whose size is not a multiple of 4 could not be created; they are now decompressed on upload. If you still see it on 0.3.1 or later, please report it with `logs\run.log`.
- **Two programs:** on the PS3 disc the main menu and the levels are separate programs, so the port restarts the game process when you load into a level from the main menu (and back). A black cover window stays on screen during the switch, and the new window opens at the same place, so it looks like one window. `RFOM_SEAMLESS=0` turns the cover off (the window then closes and reopens). Log: `[exitspawn] cover window up`, `[exitspawn] cover released after N ms`.

If you hit a problem, describe how to reproduce it and send `logs\run.log` from that session (plus `logs\crash\` if there was a crash).
