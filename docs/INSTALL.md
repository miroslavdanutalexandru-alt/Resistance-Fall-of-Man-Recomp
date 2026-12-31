# Installing Resistance: Fall of Man (PC port)

The release zip contains the port's source code and `Setup.exe`. It contains no game code: Setup builds the
game on your PC from your own copy of the game (decrypted ISO or game folder, **Resistance: Fall of Man, US disc
BCUS98107 or EU disc BCES00001**, version 1.00).

## Quick install

1. Download the release zip and unzip **all** of it to a folder with no spaces in the path, for example
   `C:\Games\ResistancePort`. Don't run Setup from inside the zip viewer.
2. Run **`Setup.exe`**. If Windows shows *"Windows protected your PC"*, see [SmartScreen](#windows-protected-your-pc-smartscreen).
3. **Your game:** click **ISO...** or **Folder...** and pick your copy. Setup checks it at once and says what is
   wrong if it can't be used (see [If your game copy is not accepted](#if-your-game-copy-is-not-accepted)).
4. Click **Install** and wait. Setup:
   - installs the missing build tools (one administrator prompt; see [Build tools](#build-tools));
   - copies the game files into the port folder;
   - runs `setup.ps1` (decrypts the game's two program files, generates the game code, builds the game and the launcher);
   - downloads [shaderscan](https://github.com/miroslavdanutalexandru-alt/shaderscan) (GPL-2.0, a separate tool with its own
     repository) into `tools\shaderscan.exe`: the release pinned in `tools\shaderscan.version`, checked by SHA-256. The
     launcher uses it to prepare the shader cache from your game files. Offline, this step is skipped and the game
     works without it; to use your own build, set `SHADERSCAN_EXE=<path to shaderscan.exe>` before Setup / `build.bat`.
   - adds Start-menu shortcuts (and a desktop one if ticked) and starts the launcher. The launcher can compile the
     shaders before you play, so the first level doesn't stutter.

Progress, the current step and an estimate of the time left are shown in the window. Everything is logged to
`logs\setup.log`. You can keep using the PC; Setup keeps it from going to sleep while it works.

## Requirements (measured)

| | Minimum | Recommended |
|---|---|---|
| Windows | 10 or 11, 64-bit | |
| RAM | 12 GB (slow build) | 16 GB or more |
| Free disk space, port drive | 25 GB | 35 GB |
| Free disk space, C: (build tools) | 10 GB | |
| Internet | for the build tools, FFmpeg and the optional DLSS SDK (about 3 GB of downloads) | |

Disk space on the port drive, measured on a complete install:

| Part | Size |
|---|---|
| Game files (`gamefiles\`) | 15.5 GB |
| Generated game code (`recompiled\`, `recompiled_game\`) | 0.3 GB |
| Build folders (`build\`, `build_game\`) | 2.1 GB |
| Port source and tools | 0.3 GB |
| **Total** | **about 18.2 GB** |

If you pick a game folder on the same drive as the port, Setup can move it instead of copying it, which saves
the 15.5 GB for the game files. An ISO is always copied from (it is left as it is).

The game files can live on another drive: after Setup, move the `gamefiles` folder and pick it in the launcher
(**Saves & tools > Game files folder**). Updates and rebuilds then use it too (see the [Setup FAQ](#setup-faq)).

The build tools take about 8 GB on C: (Visual Studio Build Tools with the Windows SDK about 5 GB, LLVM about
2.8 GB, CMake, Ninja and Python about 0.5 GB), plus temporary installer files.

**Time:** installing the tools takes 10–30 minutes, copying the game 5–15 minutes. The build is CPU-bound: the
generated game code is about 40 CPU-minutes, plus about 15 CPU-minutes for the rest. Measured on a
12-thread desktop CPU: about 20–30 minutes with 32 GB of RAM, 30–45 minutes with 16 GB, about 1 hour with 12 GB. Later runs only rebuild what changed.

## Memory and build speed

The generated game code is split into large `ppu_recomp_*.cpp` files. Each one needs several GB of RAM to compile
(this game's are smaller than Resistance 2's and 3's; Setup plans 4 GB each). Compiling several at once on a 16 GB PC runs out of memory, so Setup:

- compiles these files in their own queue (a Ninja job pool) with
  `max(1, floor((RAM − 6 GB) / 4 GB))` files at once, never more than the free RAM allows;
- compiles the other files with more jobs, limited by the CPU cores and free RAM;
- shows its choice in the **Build** box (for example *"1 big game-code file at a time, -j 2"*);
- if a compile still runs out of memory, it retries automatically with half the jobs (and remembers that).

With 12 GB it builds one file at a time. Close browsers and games while it builds.

To choose yourself (manual builds or `build.bat`), set these environment variables before running
`setup.ps1`/`build.bat`: `PORT_PPU_JOBS` (big files at once), `RFOM_JOBS` (other files). `PORT_PPU_GB` changes Setup's RAM estimate per big file. The CMake option
`-DPORT_PPU_JOB_POOL=OFF` turns the separate queue off (it needs CMake 4.2 or newer).

## Resume, repair and uninstall

- **Resume:** if Setup stops (error, power cut, sleep, you clicked **Stop**), run `Setup.exe` again; it remembers the
  game and where it stopped (`logs\setup_state.ini`) and shows **Resume**. Tools already installed are skipped, a
  half-copied game copy is finished, and the build continues with the files not yet compiled.
- **Repair or rebuild:** Start menu → *Resistance Fall of Man* → *Setup (repair, rebuild, uninstall)*, then **Install**.
- **Uninstall:** in Setup, click **Uninstall...**. It deletes the build output, the generated code, the downloaded
  SDKs and the shortcuts. It asks before deleting the game files (`gamefiles\`, default: keep). It **keeps** your
  saves (`gamedata\`), settings (`settings.ini`, `controls.txt`, `mouselook.cfg`), `%USERPROFILE%\Saved Games\Resistance Fall of Man`,
  screenshots and logs. Then it asks whether to remove the build tools Setup installed
  ([Removing the build tools](#removing-the-build-tools); tools that were on the PC before are never touched).
  Then delete the port folder if you want it gone completely.

## Build tools

The release cannot contain the compiled game (that would be the game's own code), so the port is compiled on your PC
from your copy, and that needs a compiler and its helpers. Setup checks which of these are missing and **asks before it
installs anything**: it lists each missing tool, what it is for, where it comes from and its size, then offers
**system-wide** (winget / the official installers, recommended), **portable** (experimental, see below) or **no**.
Tools already on the PC are used as they are. Nothing else is installed:

| Tool | Why | winget ID |
|---|---|---|
| Visual Studio 2022 Build Tools (C++ tools + Windows SDK) | linker, Windows headers, resource compiler | `Microsoft.VisualStudio.2022.BuildTools` |
| LLVM (clang-cl 22 or newer: the PGO profile `pgo\r1.profdata` is LLVM profile format 13) | the compiler | `LLVM.LLVM` |
| CMake 4.2 or newer | build files (the per-file memory queue needs 4.2) | `Kitware.CMake` |
| Ninja | runs the build | `Ninja-build.Ninja` |
| Python 3.10 or newer | the code generator and decryption | `Python.Python.3.12` |

No GPU SDK is needed (the game uses Direct3D 12). The checks and installs are done by
`tools\installer\prereqs.ps1`, which you can run yourself:
`powershell -ExecutionPolicy Bypass -File tools\installer\prereqs.ps1 -Check`, or
`... -Install -Ids LLVM.LLVM,Kitware.CMake -DryRun` to see the commands without running them.

**Python and IDLE.** The Python installer from python.org also adds *IDLE*, Python's small editor, to the Start menu:
it is part of Python, not something extra. Python runs the port's own scripts (decrypting your `EBOOT.BIN` and
generating the game code); Setup adds one Python package, `pycryptodome`, with pip. Everything comes from the
official sources: winget's packages from Microsoft's winget repository (Python from python.org, LLVM from llvm.org,
CMake from Kitware, Ninja from its GitHub releases, Visual Studio from Microsoft), or, without winget, the
pinned installers from those sites, checked against their SHA-256 hash (Visual Studio: Microsoft's signature).

### Removing the build tools

Setup records everything it installs or changes in `tools_cache\installed_by_setup.txt`: the winget / installer
packages it installed (only when they were not on the PC before: a tool that was already there, even an older CMake or LLVM that winget updated, stays yours and is never removed; when winget cannot tell, e.g. on a PC without winget, the tool is not recorded either), the `pycryptodome` package, and the portable tools. Once the game is built, the
tools are only needed again to update or rebuild the port (Setup installs them again then). To remove exactly what
Setup installed:

- at the end of `Setup.bat` (it asks), or `Setup.bat -RemoveTools` any time (`Setup.bat -RemoveTools -CheckOnly`
  only lists them);
- in Setup.exe: **Uninstall...** asks about them after the build files;
- the Inno uninstaller asks too.

Removing system-wide tools needs one administrator prompt. A tool that cannot be removed stays in the list, and you
can remove it in Windows *Settings → Apps*. The game itself keeps working without the tools.

### Portable build tools (experimental)

If you would rather not install anything system-wide, answer **P** in `Setup.bat` (or **No** in Setup.exe's question,
or run `Setup.bat -PortableTools`). Setup then downloads the tools into `tools_cache\` inside the port folder: no
installer runs, no administrator rights are needed, nothing is added to Windows, the PATH or the Start menu, and
deleting the folder removes them.

| Tool | Portable download (pinned version, checked against its hash) |
|---|---|
| Python 3.12 | the official NuGet `python` package (python.org's build, with pip) |
| LLVM (clang-cl, lld-link, llvm-rc, llvm-mt) | LLVM's GitHub release archive (only `bin` and the clang headers are kept) |
| CMake | Kitware's Windows zip |
| Ninja | the Ninja zip from its GitHub release |
| MSVC C/C++ libraries + Windows SDK | [xwin](https://github.com/Jake-Shadle/xwin), which downloads them from Microsoft's own servers |

The MSVC libraries and the Windows SDK are Microsoft's: before xwin downloads them, Setup shows Microsoft's licence
(<https://go.microsoft.com/fwlink/?LinkId=2086102>) and asks you to accept it (`-AcceptMicrosoftLicense` for an
unattended setup). xwin downloads about 1 GB; with LLVM (~900 MB download) everything takes about 4 GB in `tools_cache\`. LLVM's own
linker, resource compiler and manifest tool replace Microsoft's (`tools_cache\shims\`).

`build.bat` picks the portable tools up automatically (`tools\toolchain_env.bat`): when `tools_cache\msvc` is complete
it uses them instead of Visual Studio. Set `PORT_TOOLCHAIN=system` to ignore `tools_cache\` and use the installed
tools. After switching between the two, delete the `build*` folders once (CMake remembers the compiler).

This mode is **experimental**: Microsoft's tools are what the port is tested with. If a portable build fails, run
`Setup.bat` again and answer **S**, or report it ([REPORTING.md](REPORTING.md), attach `logs\portable_tools.log` and
`logs\build.log`).

## Troubleshooting

### "Windows protected your PC" (SmartScreen)

`Setup.exe` is not code-signed (signing certificates cost money and this is a free project), so Windows
SmartScreen warns about it the first times it is run. Click **More info**, then **Run anyway**. If you'd rather
not, build `Setup.exe` yourself (below) or use the [manual install](#manual-install-advanced).

### Antivirus warnings

Some antivirus programs flag new, unsigned programs that download and run installers, or flag the freshly
compiled game. These are false positives: `Setup.exe` is built from `tools\installer\setup_exe\setup.cpp` in this
repository (one readable file), and it only runs the scripts in `tools\installer\` and `setup.ps1`. If your
antivirus blocks or quarantines `Setup.exe`, `Launcher.exe` or files in `build\`:

- restore the file and add the port folder as an exclusion, or
- build `Setup.exe` yourself, or use the manual install.

A real-time scan of the build folders also slows the build down; an exclusion for the port folder helps.

### Out of memory / the PC becomes very slow

Setup retries automatically with fewer jobs. If it still fails, close other programs and click **Resume**. On
12 GB, also make sure Windows manages the page file automatically (*System → About → Advanced system settings →
Performance → Advanced → Virtual memory*), with at least 16 GB available on some drive.

### Not enough disk space

Setup checks before it starts and says how much it needs. Free up space or move the port folder to another drive
(move the whole folder, then run `Setup.exe` from the new place).

### winget is missing

`winget` comes with the *App Installer* from the Microsoft Store (preinstalled on current Windows 10 and 11).
Without it, Setup downloads the tools from their official sites instead (fixed versions; each download is
checked against a known SHA-256 hash, and the Visual Studio installer against Microsoft's signature). To get
winget, install or update **App Installer** from the Microsoft Store. You can also install the tools in the table
above yourself, then run Setup again.

### A tool install fails

Restart the PC (Visual Studio's installer sometimes needs that) and click **Resume**. Details are in
`logs\prereqs.log`. If it keeps failing, install the tool yourself from its website and run Setup again.

### The game copy is not accepted

See [If your game copy is not accepted](#if-your-game-copy-is-not-accepted). Only the version listed there is supported.

### Anything else

Click **Open logs**. `logs\setup.log` (Setup), `logs\setup_script.log` (setup.ps1), `logs\build.log` and `logs\build_game.log` (the build)
say what went wrong. To report a problem, see [REPORTING.md](REPORTING.md) (it explains how to create a report).

## Manual install (advanced)

1. Install the tools in [Build tools](#build-tools) (with Visual Studio Build Tools: the *Desktop development
   with C++* workload).
2. Run `Setup.bat` (or `powershell -ExecutionPolicy Bypass -File setup.ps1 -Game "<path to ISO or folder>"`).
   See [Manual install (advanced)](#manual-install-advanced-1) below for details.

Useful `setup.ps1` options: `-Game <path>`, `-GameCopyMode Copy|Move`, `-AcceptSdkLicenses` / `-NoOptionalSdks`,
`-Unattended` (no questions; the log goes to `logs\setup_script.log`; it installs no build tools unless `-InstallTools` or `-PortableTools` is given - it stops and lists the missing ones; if you chose the portable tools before, it fetches missing ones into `tools_cache\` again. Updates run Setup this way),
`-InstallTools` (install the missing build tools system-wide without asking), `-PortableTools [-AcceptMicrosoftLicense]`
(experimental portable tools in `tools_cache\`), `-RemoveTools` (remove the build tools Setup installed; with
`-CheckOnly` only list them). `-CheckOnly` lists what would be installed, changed or removed, without doing it.

## Building Setup.exe yourself

With the Visual Studio C++ build tools installed, run `tools\installer\setup_exe\build_setup.bat`. It compiles
`setup.cpp` (with clang-cl if LLVM is installed, otherwise cl) into `Setup.exe` in the port folder.

Testing without changing anything: `Setup.exe --dry-run` prints the tool check, the install commands it would
run, the game check (`--game <path>`), the disk space, the job counts (`--ram-gb 16 --free-gb 12 --cores 8` to
simulate another PC), the resume state and the uninstall list (`--uninstall --dry-run`). From PowerShell, pipe it
(`.\Setup.exe --dry-run | Out-Host`) so the output is shown.

---

*The sections below were moved here from the README.*

## What you need

- A PC running Windows 10 or 11 (64-bit).
- A CPU with AVX2 (Intel 4th generation or newer, or any AMD Ryzen). Older CPUs get the slower variant without AVX2 (`build_baseline\`, built by setup); its minimum is SSE4.1 (Intel Core 2 Penryn / 45 nm or newer, AMD Bulldozer / FX or newer). On a CPU below that, the game says the processor is below the minimum (SSE4.1) and exits; setup skips the variant without AVX2 only when Windows reports SSE4.1 as missing (older Windows 10 versions can't tell, and then it is built as usual).
- A DirectX 12 GPU. It has been tested on AMD (RX 6700 XT) and NVIDIA (RTX 5070) cards. DLSS needs a GeForce RTX card; every other GPU uses FSR 3.1 or Intel XeSS (XeSS runs on any DirectX 12 GPU with Shader Model 6.4).
- Your own dump of **Resistance: Fall of Man, US disc (BCUS98107) or EU disc (BCES00001), version 1.00**: the folder that contains `PS3_GAME`, the same kind of folder RPCS3 uses (EU v1.00 carries the same program binaries and game assets as US). Other regions and patched versions are not supported yet.
- About 25 GB of free disk space: 16 GB for the game files, the rest for the build tools and the build.
- An internet connection for setup.

## Install

**Quick install (recommended):**

1. Download the release zip from the Releases page and unzip all of it to a folder with no spaces in the path, for example `C:\Games\ResistancePort`.
2. Run **`Setup.exe`** in that folder. (It is not code-signed: if Windows says *"Windows protected your PC"*, click **More info → Run anyway**.)
3. Pick your game: **ISO...** or **Folder...**. Setup checks the copy at once and says what to do if it can't be used (see *If your game copy is not accepted* below).
4. Click **Install** and wait. Setup lists the build tools that are missing, says what each one is for and where it comes from, and asks before installing them (system-wide with one administrator prompt, or, experimental, portable inside the port folder; [details](INSTALL.md#build-tools)). Then it copies your game files, builds the game with as many parallel jobs as your RAM allows, adds Start-menu and desktop shortcuts and starts the launcher. It shows the progress and the time left. If it stops (error, sleep, power cut), run `Setup.exe` again and click **Resume**.

The release contains no game code: the game is always built from your own copy. Requirements, disk space, build times, uninstalling and troubleshooting (SmartScreen, antivirus, low RAM, no winget): [docs/INSTALL.md](INSTALL.md).

### Manual install (advanced)

**With the Inno installer** (if a `-Setup-<version>.exe` is on the Releases page): download `ResistancePort-Setup-<version>.exe` from the Releases page and run it. It installs the port (default `C:\Games\ResistancePort`), adds Start-menu and desktop shortcuts, and asks for your game. It lists the copies it finds on the PC (common folders and RPCS3's game list); you can also type or paste a path, or use the **ISO...** / **Folder...** buttons. It checks the copy before going on and says what is wrong and what to do if it can't be used (see *If your game copy is not accepted* below). At the end it opens **Setup**, the window with the progress bar, with your game already filled in: click **Install** there (step 2 below). The installer contains only the port; the game files always come from your own copy. Use a decrypted ISO or a game folder (the same kind RPCS3 uses). Tick **Portable mode** to keep settings and saves only in the install folder.

**By hand:**

1. Download this repository (**Code → Download ZIP**) and unzip it to a path without spaces, for example `C:\Games\ResistancePort`.
2. Double-click **`Setup.bat`**. It:
   - lists the free build tools that are missing (Visual Studio 2022 Build Tools, LLVM, CMake, Ninja, Python), what each is for and where it comes from, and asks first: **S** installs them system-wide with `winget`, **P** puts them only into `tools_cache\` in the port folder (experimental), **N** stops. `Setup.bat -RemoveTools` removes what Setup installed again ([docs/INSTALL.md](INSTALL.md#removing-the-build-tools));
   - looks for your game (an ISO or a game folder), checks it, then copies it into the port folder (or moves a folder, if it's on the same drive);
   - decrypts the game's two program files using the application keys from RPCS3's public source code;
   - downloads the DLSS SDK and FFmpeg;
   - generates the game code from your copy and builds the game.

   The first run takes a while: installing the tools, plus a 20 to 60 minute build.
3. Play with **`Launcher.exe`**. On the first start it detects your hardware and picks recommended settings; everything is adjustable there.

Run Setup again only after downloading a newer version of the port.

**Choosing the game in Setup.bat:** it lists the copies it found, numbered. Type a number, or type or paste the path of the ISO or game folder (you can also drag it into the window). **B** opens a file picker (Windows only). `Setup.bat -Game "<path>"` skips the question. The path can be an ISO, the game folder, or a file inside it. An ISO is opened by Windows, copied from and closed again; if Windows can't open it, Setup reads it directly.

### Setup FAQ

- **Why does the first setup take so long? Is it a one-time thing?** Mostly, yes. The first run installs the build tools (10-30 minutes, once per PC), copies your game (5-15 minutes) and then compiles the whole game from your copy. That compile is the long part: the generated game code is split into a few very large files, each needing up to 4 GB of RAM, so a PC can only compile as many of them at once as its RAM allows. Measured on a 12-thread desktop CPU: about 20-30 minutes with 32 GB of RAM, 30-45 minutes with 16 GB, about 1 hour with 12 GB; slower CPUs, laptops on battery and antivirus scanning add to that. Setup prints its own estimate and the time each step took (in `logs\setup.log`).
- **Updates are much faster.** Unzip the new version **over your existing port folder** (overwrite the files) and run Setup again: the tools, your game copy, the generated code and the compiled files are reused and only what changed is rebuilt, usually in 5-20 minutes. Unzipping into a **new** folder starts the game copy and the build from scratch again (the tools are still reused). When an update changes the code generator, Setup notices it by itself and generates the game code again (10-25 minutes; the first update after 0.2.3 does this once). Generated files that come out the same keep their date, so only the files that really changed are compiled again.
- **Making the first build faster:** close browsers and games while it runs (free RAM = more files at once); put the port on an internal NTFS drive (not a USB/exFAT drive or a network drive); optionally exclude the port folder from Microsoft Defender's real-time scan (Windows Security, *Virus & threat protection > Manage settings > Exclusions > Add an exclusion > Folder*), which otherwise scans every file the build writes. Setup tells you if Defender is scanning the folder; it never adds the exclusion itself.
- **How much disk space does it take, and what can I delete?** A finished install is about 20 GB: your game copy (`gamefiles`, the largest part), the generated code (`recompiled`), the compiled files (`build*` folders) and the tools. Keep them all: the build folders are what makes updates fast. Setup no longer copies the disc's bonus videos (`PS3_CONTENT`) or system update (`PS3_UPDATE`), which the game never reads, and deletes them and its work folder (`build_regen`) after a successful build. At the end Setup prints how much each part takes; run `powershell -ExecutionPolicy Bypass -File tools\build_doctor.ps1 -DiskUsage` to see it again. It also points out folders Setup did not make, such as a second copy of the port left by unzipping an update into a subfolder. Your original ISO or game folder is not needed after Setup has finished.
- **Can I keep the game files (`gamefiles`) on another drive?** Yes. Move the whole `gamefiles` folder (or copy it and delete the old one when the game works), then in the launcher open **Saves & tools > Game files folder > Choose folder...** and pick it (the folder that holds `PS3_GAME`; picking the folder above it, `PS3_GAME` or `USRDIR` also works). The launcher checks that the game's files are there (`PS3_GAME\PARAM.SFO`, `USRDIR\EBOOT.BIN`, `game.self`, `game.psarc`) and that it can write there, and offers to copy the game's settings and quick save (`game\BCUS98107` or `game\BCES00001` inside the game files folder) along. The game, the launcher's updates and rebuilds (Setup), Setup.exe, trophies, the HD UI pack and the problem report all use that folder from then on; **Use default** goes back to `gamefiles` in the port folder. Your saves do not move: they stay in `Saved Games\Resistance Fall of Man` (or `gamedata` with a portable save location). The path must be a full path in plain English letters (no accents, `%`, `!` or `"`), at most 200 characters. A `PS3_VFS_ROOT` you set yourself (in Windows' environment variables, or by hand in `run.bat`) wins over the launcher setting; updates replace `run.bat`, so the launcher setting is the one that lasts. Setup can also be pointed at a folder once with `setup.ps1 -GameFiles <folder>`. Uninstalling only ever deletes `gamefiles` in the port folder, never a folder you picked.
- **"ninja: error: manifest 'build.ninja' still dirty after 100 tries" and other build errors:** the "still dirty" error came from files dated in the future (the release zip's time zone, or a PC clock that was set wrong), which made the build loop. Fixed in 0.2.2: every build now resets such dates first. If a build still fails, Setup shows the first error and tries once more with a fresh build configuration (the files already compiled are kept). It does the same after the port folder was moved. To do it by hand: `powershell -ExecutionPolicy Bypass -File tools\build_doctor.ps1 -ResetConfig`, then run `build.bat` or Setup. `-FirstError` shows the first error from `logs\build.log` / `logs\build_game.log`; include that line and `logs\setup.log` when reporting a problem.

### If your game copy is not accepted

The installer and Setup check the copy before copying anything. The supported versions are **Resistance: Fall of Man (US disc BCUS98107 or EU disc BCES00001, version 1.00)**, about 16.5 GB.

| Message | What to do |
|---|---|
| compressed archive (.zip, .7z, .rar) | Extract it first, then pick the ISO or folder inside. |
| PlayStation Store package (.pkg) / game update folder | Pick the disc copy. Game updates are not needed. |
| not &lt;game&gt; / from another region | Use one of the supported disc versions listed above. |
| PlayStation Store version | Only the disc version is supported. |
| encrypted disc image / PARAM.SFO is not valid | Decrypt the ISO first (for example PS3Dec with the disc key from the `.dkey` file), or use a game folder from a PS3 or RPCS3. |
| program file was decrypted or replaced (plain ELF) | Use the original, unmodified files. Setup decrypts them itself. |
| files are missing / smaller than expected | The copy is incomplete. Copy or dump it again. |
| different from the known file (warning) | The copy may be modified. You can continue; Setup stops later if the decrypted program is not the supported version. |
| not enough free space | Free up space, or install on another drive. |

The checks run on your PC only. Nothing is uploaded.

**Updates:** the launcher checks this repository's Releases page once at start. The *Updates* option (Advanced page) picks what happens when a newer version is out: **Notify** asks **Update now** / **Release page** / **Skip version**; **Auto-install** (the default from 0.4.0-beta; Notify before) asks once, then updates; **Off** does not check (also `PORT_NO_UPDATE_CHECK=1`; `PORT_UPDATE_NOTIFY_ONLY=1` brings back the old notice that only opens the release page). *Update now* closes the launcher and runs `tools\update.ps1` in a progress window (download, install and rebuild, with the time left; `PORT_UPDATE_CONSOLE=1` = the old console window): it downloads the release zip (checks its size and SHA-256), waits for the game to close, replaces the port's files, runs Setup in update mode (incremental: usually 5-20 minutes) and starts the launcher again. Your settings, key bindings you changed, saves, logs, game copy, generated code, build folders and shader caches are kept; a file is deleted only if an older release shipped it and you did not change it. If anything fails, the previous files are put back (log: `logs\update.log`; `tools\update.ps1 -Rollback` undoes an interrupted update, `-DryRun` only shows what would change). Git checkouts (`git pull`, then Setup) and copies installed by RecompLauncher (update them there) only get the notice. The installed version is in the `VERSION` file.

**Settings and controls** (`settings.ini`, `settings.bat`, `controls.txt`, `mouselook.cfg`) are also kept in `%USERPROFILE%\Saved Games\Resistance Fall of Man\config`. Missing files are restored from there when the launcher or game starts, so they survive reinstalling or updating the port. To keep everything in the port folder only, create an empty file named `portable.txt` next to `Launcher.exe` (the installer's *Portable mode* does this).

**No console window:** the launcher starts the game without a console. Everything the console used to show is written to `logs\run.log`.

**First launch:** the game shows its one-time "initial setup" screens. Shaders are compiled before the game starts, with a **Compiling shaders N / M** progress panel (see *Shader precompile*), so levels don't sit black while they compile. The shader cache is kept, including a backup that survives updates and reinstalls.


## Steam Deck / Linux

The port is a Windows program. On Linux and the Steam Deck it runs through Proton (Wine). This has not been tested on a real Deck yet, so treat it as experimental.

1. Build the port, either on Linux itself with `setup_linux.sh` (see [Building on Linux](#building-on-linux-experimental) below), or on a Windows PC with Setup (no file picker is needed: the installer and Setup find the game on their own, or take a typed path). If you built it on another PC, copy the whole port folder to the Deck, for example to `/home/deck/Games/ResistancePort` (or a microSD card). Setup.exe / Setup.bat themselves do not run under Wine or Proton (they need Windows PowerShell and Visual Studio).
2. In Desktop Mode, open Steam → **Games → Add a Non-Steam Game to My Library…**, click **Browse**, and pick `Launcher.exe` in the port folder.
3. Right-click the new entry → **Properties → Compatibility** → tick **Force the use of a specific Steam Play compatibility tool** and choose **Proton Experimental** (or Proton 9.0 or newer).
4. Launch options are not needed. `SteamDeck=1 %command%` forces the Deck preset on other Linux PCs.

What the port does under Proton:

- The launcher detects Proton and the Deck (log and the launcher's hardware line say `Steam Deck` or `Wine / Proton`). On the Deck, **Auto-detect** picks a Deck preset: PS3 resolution with FSR 3.1 anti-aliasing, 30 fps, 4x anisotropic filtering.
- **Preset: Steam Deck** (launcher, the *Recommended for your PC* panel): battery-friendly handheld settings on any PC — the Deck recommendation (PS3 resolution, FSR), **40 fps** (set the Deck's screen to 40 Hz), 30 fps menus, a 1280 x 800 window, 150 % UI scale and Xbox button prompts. Screen shake and subtitle size: no option (no hook found; subtitles are drawn at a fixed size). The Deck is detected by `SteamDeck=1` (set by Steam), the APU name, or (Windows on a Deck) the SMBIOS board name `Jupiter` / `Galileo`; there the 40 fps / 1280 x 800 choices appear and 1280 x 800, 150 % UI and Xbox prompts become the defaults.
- **Preset: Handheld 800p** (remaster preset; launcher, the *Recommended for your PC* panel, next to the Deck preset): for any handheld PC — the Deck preset's 1280 x 800 window, low quality tier, 150% UI and Xbox prompts, plus **FSR 3.1 Quality** at the 720p render resolution and a choice of **60 fps** (60 Hz screen) or **40 fps** (40 Hz mode). It only sets existing options; *Auto-detect* undoes it.
- The frame rate list gets a **40** option. Set the Deck's screen to 40 Hz (Quick Access → Performance → Framerate limit / refresh rate) to match it. The window list gets **1280x800** (the Deck's screen).
- DLSS is not used under Proton; FSR 3.1 is used instead (XeSS should work through vkd3d-proton but is untested). The Direct3D 12 renderer runs through Proton's vkd3d-proton.
- In the launcher, the controller's **A** or **Start** button starts the game. In game, Steam Input presents the Deck's controls as an Xbox controller.
- The black cover window between the main menu and levels is off under Proton (the window closes and reopens). `RFOM_SEAMLESS=1` turns it on.
- The update check works the same way and can be turned off on the launcher's Advanced page.

### Building on Linux (experimental)

`setup_linux.sh` does what Setup does, natively on Linux and without PowerShell: it checks and copies your game, decrypts the program files, generates the game code and builds the same Windows programs with LLVM (clang-cl and lld-link). The Windows headers and libraries (Microsoft's C runtime and the Windows SDK) are downloaded from Microsoft with [xwin](https://github.com/Jake-Shadle/xwin) into `tools_cache/msvc_linux`, after you accept Microsoft's licence. You then play the result through Proton as described above. It has been checked less than the Windows setup, so please report problems with `logs/setup_linux.log`.

1. Install the tools (LLVM 22 or newer is recommended; with older LLVM the PGO profile is skipped and the game runs a bit slower):
   - Arch: `sudo pacman -S --needed python cmake ninja clang lld llvm curl 7zip`
   - Fedora: `sudo dnf install python3 cmake ninja-build clang lld llvm curl 7zip`
   - Debian / Ubuntu: `sudo apt install python3 python3-venv cmake ninja-build clang lld llvm curl 7zip` (LLVM 22 from [apt.llvm.org](https://apt.llvm.org) if your release has an older one)
2. Get the port (git clone or the source zip) into a folder with about 25 GB free, then run:
   ```
   ./setup_linux.sh --game "/path/to/Resistance Fall of Man [BCUS98107].iso"
   ```
   `--game` takes a decrypted .iso or a folder with `PS3_GAME` in it (for example from RPCS3's `games` folder). UDF disc images are unpacked with 7-Zip. Other options: `--jobs N` (fewer compile jobs if you have little RAM: 16 GB → 4, 8 GB → 2), `--check-only`, `--nopgo`; `./setup_linux.sh --help` lists them all.
3. Later rebuilds (after `git pull`): run `./setup_linux.sh` again (it regenerates the game code only when the code generator changed), or `./build_linux.sh` for a build only.

Steam Deck: SteamOS's system folders are read-only, so install the tools inside a [distrobox](https://distrobox.it/) container (for example Arch) and run `setup_linux.sh` there, or build on another Linux PC and copy the folder over. The build takes a long time on the Deck's 4 cores.

Not on Linux: NVIDIA DLSS / DLSS Frame Generation and Intel XeSS are not set up (Proton does not offer DLSS to the port; FSR 3.1 and FSR 3 Frame Generation are used), and the launcher's **Update now** is not offered under Proton (the updater is a Windows PowerShell script): update with `git pull` and `./setup_linux.sh`, or the new release's source.
