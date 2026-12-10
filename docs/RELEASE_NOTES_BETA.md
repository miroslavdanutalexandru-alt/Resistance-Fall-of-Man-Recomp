# Resistance: Fall of Man PC port: community beta release notes

**Version:** 0.4.0-beta (GitHub pre-release). **Release date:** TBD.

A native PC port of *Resistance: Fall of Man* (PS3) built by static recompilation: the game's PowerPC and SPU code is translated to C/C++ and compiled for Windows. Nothing is emulated. It renders through the port's own **Direct3D 12** renderer.

> **No game files and no prebuilt game are included.** This release is the source code plus Setup. You need your own legally dumped copy of the game (see [INSTALL.md](INSTALL.md)); Setup builds the game on your PC from that copy.

This is a **beta**. I have played up to Cheddar Gorge; a player has reported finishing the whole campaign on 0.3.1 (issue #48), but the later levels have had much less testing. Please report what you find (see [REPORTING.md](REPORTING.md)).

> **Before you start**
> - **Automatic updates are now on by default.** From 0.4.0 the launcher updates itself when a new version is out, keeps your settings, saves and game copy, and puts the old files back if anything fails. Prefer to be asked first? Set *Updates* to *Notify* (or *Off*) in the launcher.
> - **Already have 0.3.2 (or older) installed?** Use **Update now** in the launcher, or download **`ResistancePort-Setup-0.4.0-beta.exe`** and run it over your install (same folder). Your settings, saves and game copy are kept.
> - **The update takes a while:** the game's code hooks changed, so Setup generates the PowerPC half of the game code again (about 10 to 25 minutes) and then rebuilds what changed. It shows progress and time left for every step. If you update a git checkout by hand, run `Setup.bat` afterwards.
> - **Shaders compile once more** on the first start after the update (the *Compiling shaders* bar). After that, starts are fast again.
> - **New install?** Download `ResistancePort-Setup-0.4.0-beta.exe` and run it. It finds your game copy and builds the port on your PC; the first setup takes about 30 to 75 minutes. Install into a folder **without spaces** (the default `C:\Games\ResistancePort` is fine).
> - You need your **own decrypted copy** of the game (ISO or folder). No game files are included.
> - **Many fixes are marked *Not yet tested in game*.** Each one has a switch to turn it off again; if one causes trouble, report it and I'll tell you how. Please report how they work for you.
> - **All new remaster options are off by default.** The game looks and sounds like the PS3 version until you turn them on.
> - **Frame Generation is still experimental** (FSR 3.1 is the safe choice), and **online custom games are an experiment, off by default**.
> - **No debug logging or statistics run by default.** If I need one for a bug report I'll tell you which option to turn on.
> - The `.zip` (`ResistancePort-0.4.0-beta-Windows-x64.zip`) has the same content as the installer (run `Setup.exe` inside it); `ResistancePort-0.4.0-beta-source.zip` is the source only. Checksums are in `SHA256SUMS.txt`.
> - If you enjoy it and feel like buying me a coffee: [buymeacoffee.com/damiro98](https://buymeacoffee.com/damiro98) ☕

## What's new in 0.4.0-beta

- **Smoother frame rate**, especially at 60 fps and below, with fewer stutters and short freezes while playing.
- **Fewer shader stutters on first play:** a shared list of the shaders seen in a full playthrough now ships with the port and is built before you start. The list has no game data; the shaders are built from your own game files.
- **Grimsby Cathedral softlock fixed** with a safety net (#47), plus fixes for Hale walking into walls in level openings and scripted walks with the mouse (#38).
- **New PC remaster options (all opt-in):** motion blur, colour grading (LUTs), headphone 3D audio, full dynamic range, Sixaxis tilt / shake, DualSense adaptive triggers, and an *Original PS3 look* switch in the F10 menu.
- **Modern aiming for controllers** (#36), a Lynx (jeep) you can drive with W / S, and the Infinite ammo cheat fixed (#40).
- **More accurate picture:** many small renderer accuracy fixes, less FSR sky ghosting and a fix for flickering shadows.
- **New launcher look:** a Home page with a big Play button and no debug / test options, plus *Verify game files* and *Export discovered shader pipelines*.
- **Automatic updates are now on by default:** the launcher downloads a new version, rebuilds only what changed and keeps your settings, saves and game copy.

## Help with shaders

After playing, click **Export discovered shader pipelines** in the launcher's *Saves & tools* page and send me the file it writes (`shadercache\my_pso_seed_r1.txt`) in an issue. Nothing is uploaded automatically. The shaders you found go into the shared list for everyone in the next release.

## Known issues

- Frame rate drops in some heavy areas, sometimes with audio crackle.
- Falling through the floor has been seen a few times.
- Frame Generation still shows some artifacts.
- The Auger see-through shimmer fix is turned off for now (it made the screen flicker).
- Levels after Cheddar Gorge have had little testing (one full playthrough reported on 0.3.1, issue #48).

**Full list of changes:** [CHANGELOG.md](CHANGELOG.md). Problems: please follow [REPORTING.md](REPORTING.md) and attach `logs\run.log`.

## More

- Short list of every change in this version: [CHANGELOG.md](CHANGELOG.md).
- Full technical notes (switch names, logs, measurements) for this and all earlier versions: [RELEASE_HISTORY.md](RELEASE_HISTORY.md).
- Future plans: [ROADMAP.md](ROADMAP.md).
