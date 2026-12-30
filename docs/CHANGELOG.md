# Changelog

Short, plain-language list of what changed in each release. The full technical notes (every switch, log line and measurement) are in [RELEASE_HISTORY.md](RELEASE_HISTORY.md).

Everything marked *(opt-in)* is off by default: the game looks and plays as before until you turn it on.

## Next release

- CE build: faster SPU math. The SPU job code now does its float math the way
  the PS3's SPUs do it (round toward zero), using the PC's own float
  instructions instead of emulating the rounding step by step. Checked
  bit-for-bit for every float operation in all 18 of the game's SPU programs.
  York: +4.8 fps on average (48.1 -> 52.9), 1% lows 14 -> 21 fps, won 3/3
  pairs. `SPU_FLOAT_RZ=0` = the old exact emulation.
- Build: the game exe now gets a linker map file next to it (symbols for
  profilers). `PORT_LINK_MAP=OFF` turns it off.
- CE build: the per-frame render bucket sort (the game's SPU bucketer job) can
  now run as native C++ on the PPU, byte-for-byte the same output as the SPU job
  (checked by a test over 72 cases). Off by default (York: slower than the SPU
  job in 3/3 pairs); `RFOM_NATIVE_BUCKETER=1` = native.
- CE build: the hottest sound-mixer SPU job loops (eC080 and eC400 filters, four
  loops) now run as native kernels by default, each tested bit-exact against the
  SPU code. `R1_NATIVE_JOBS=0` = the lifted SPU code.
- CE build: the two hot loops of the geometry cull/clip SPU job (igGeomCullClip:
  triangle cull and vertex clip codes, the main thread's longest SPU wait) can
  run as native kernels, tested bit-exact against the SPU code. They process
  several triangles / vertices per vector operation: in the test they're about
  2.3x (cull) and 1.7x (clip codes) faster than the lifted SPU code on long
  lists. Off by default because York showed no FPS gain yet; `R1_NATIVE_JOBS=707`
  turns them on.
- CE build, benchmark: the summary now lists, per native SPU kernel, how often
  the native and the lifted code ran, the cull/clip bulk passes (runs, skips by
  reason, loop iterations) and the SPU job time per frame for each job module
  (the cull/clip job marked). On during `RFOM_BENCH`; `R1_NJ_STATS=0` = off,
  `1` = also outside benchmarks.
- CE build: fewer sound cut-outs at low frame rates. The SPU lane that runs the
  game's sound list gets above-normal priority while it runs it, as in the old
  port, so a busy CPU no longer starves the mixer. `PORT_AUDIO_SPU_BOOST=0` = off,
  `2` = highest.
- Fixed a rare hang when walking through grass (about 1 in 10 walks in level 1).
  The effects SPU job freed a different buffer block from the one it used, so its
  buffers ran out. It now frees the right block, in both the old and CE builds.
  `RFOM_GRASS_FIX=0` = the original behaviour.
- Above 30 fps, swarmers (leapers) could start their leap inside the floor and
  fall through it (Grimsby Cathedral). The animation leftover the game carries into
  the leap is now the same as at 30 fps. At 30 fps or lower nothing changes.
  `RFOM_HIFPS_LEAP=0` = the original behaviour (`RFOM_HIFPS30=0` turns off every
  30 Hz fix). The cathedral assist stays as a safety net.
- Benchmark: the scripted benchmark could end the CE York test host before its
  frame-time CSV and history row were written. The report is now finished first.
- Benchmark summary (.txt) now lists how long the game waited on each SPU job list
  (caller, total and per-frame ms, longest wait), to find what holds the frame back.
  It also times the tagged wait functions (0xB7B8C, 0x70408, 0x10A530, 0x91CA0, 0x1C05C)
  and the RSX label waits (flip label 0x7F01C, report 0x91CA0, plus the PPU worker-job wait 0xD7570), split
  into the time until the FIFO walker caught up (`get` = `put`) and the rest.
  `RFOM_WAITSTAT=0` = off.
- CE build: the RSX now writes the label the game's next frame waits for (0x41)
  right after the flip, as on the PS3, instead of on the walker's next pass, so the
  main thread can start its next frame sooner. `GCM_FLIP_TRAILER=0` = the old order.
- CE build: the game no longer waits for the FIFO walker to reach its occlusion
  reports (0x91CA0) when the report's value is already final (the CE walker always
  writes 0xFFFF there). `RFOM_REPORT_NOWAIT=0` = always wait.
- Diagnostics (off by default): `RFOM_PROFILE=1` samples every game thread about 1000 times a
  second during a scripted benchmark and records thread states, so each millisecond of a frame
  can be traced to a thread and a function (files in the run folder; summarise with
  `project/tests/native_ce/r1_profile_sum.py`). `RFOM_DRAWCENSUS=1` lists every draw bucket
  (calls, CPU time, FIFO bytes, draws per frame). `RFOM_NATIVE_SHADOW=1` checks a native rebuild
  of the tie draw pass word by word against the game's own commands, without drawing anything.
- CE build: the sound-mixer job clears its newly allocated memory blocks natively
  instead of one 16-byte store at a time (same result, checked loop by loop).
  `RFOM_LS_FILL=0` = the original loop.
- CE build (Vulkan), FSR on: FSR's picture is now copied back over the game's
  scene without FSR's own alpha channel. The game keeps a mask in that alpha, and
  the old renderer showed only the HUD on black until it got the same fix. Turn
  it off with `RFOM_FSR_ALPHA=0`.
- CE build (Vulkan): motion blur `PORT_MBLUR=0..100` *(opt-in)*, the same blur as
  the old renderer: along each pixel's motion, at most 5% of the screen width, off
  on camera cuts. It needs FSR on. The old renderer kept the weapon and arms sharp
  with a mask; CE has no mask yet, so taps that move less are only weighted down
  (the old renderer did the same on frames without the mask).
- The F3 overlay in the CE build (Vulkan) shows the RSX line again (frames/s,
  draws per frame and CPU time per draw), and the built-in benchmark report fills
  in draws/frame and us/draw. It only measures while F3 or the benchmark is on.
  In CE, "us/draw" times the Vulkan encode of the draws, not the old renderer's
  record + replay, so the numbers are not directly comparable. The Reflex line
  stays off in CE until Reflex is ported.
- Smoother movies on VRR screens in the CE build (Vulkan): with v-sync off on a
  refresh rate such as 144 or 165 Hz, a movie frame that arrives early now waits
  for its slot (at most 40% of a frame), as in the old renderer, so the uneven
  hand-over from the game no longer shows as judder. `RFOM_MOVIE_PACE=0` turns it
  off. Each movie frame is also shown again halfway to the next one, as in the old
  renderer, so a 30 fps movie reaches the screen 60 times a second and stays inside
  the display's VRR range instead of flickering below it. `RFOM_MOVIE_LFC=N`
  forces N presents per frame, `RFOM_MOVIE_LFC=0` turns off the repeats and the
  wait, `RFOM_MOVIE_LFC_REPEATS=0` only the repeats.
- GPU frame timing in the CE build (Vulkan), as in the old renderer:
  `RFOM_GPU_TIMING=1` logs a `[gputime]` line every 5 seconds
  (`RFOM_GPU_TIMING_SEC` changes it) with the average GPU time per frame, the
  scene and upscaler parts, the slowest frame and how busy the GPU was. It is off
  by default and costs nothing then.
- Less waiting in the CE build (Vulkan): the renderer no longer counts the pixels
  of the game's visibility checks on the GPU and no longer stops to wait for those
  counts. The game reads its answers from its own memory, where the renderer has
  always written "visible" (as the old renderer did), so the counts were never
  used. `RFOM_QUERY_OLD=0` counts and waits again.

- Sharper shadows in the CE build (Vulkan): shadow maps are drawn at their own
  scale again, as in the old renderer (`RFOM_SHADOW_SCALE`, default the Render
  Scale up to 2x). Before, they followed the scene scale, which upscaling lowers
  (Render Scale 3 with Upscale 0.5 drew them at 1.5x instead of 2x). If a frame
  can't use two scales, the game logs `[SHADOWSCALE] off` and goes back to one.
  `R1_CE_SHADOW_SCALE=0` (or CMake `-DR1_CE_SHADOW_SCALE=OFF`) restores one scale.

- Faster SPU job pickup: when the game kicks a job list, an SPU lane that is
  napping while it polls that list now wakes at once instead of waiting for its
  nap timer to run out. York chains 7+ kick-and-wait steps per frame (draw sort,
  collision, solver, culling, animation). `SPU_POLL_KICK_WAKE=0` restores the
  timer-only nap.

- Faster SPU jobs in the CE build: CE ignored the old `SPU_LS_NO_DBG` switch, so
  every SPU image was built with local-store debug probes and stack cookies.
  They are now built without them, as in the old build (about 17% fewer
  instructions in the main job image). CMake `-DR1_CE_SPU_FAST=OFF` restores
  the probes.

- CE build renders at the same internal resolution as the old renderer when
  upscaling is set (`RSX_UPSCALE` below 1 with `RSX_FSR` on): with Render
  resolution 3840x2160 and DLSS Performance the 3D scene is now 1920x1080, as
  before, instead of the full 3840x2160 (4x the GPU work), and FSR now upscales it
  back to 3840x2160 like the old renderer (FSR Quality / Balanced / Performance
  picked from the share; any rest is taken off the render resolution).
  `R1_CE_FSR_UPSCALE=0` = no upscaling (the scene resolution becomes the output);
  `R1_CE_UPSCALE_FIT=0` keeps the full output resolution.

- CE build diagnostic (off by default): `R1_SPU_INTERP_CENSUS=1` lists at exit
  every place where SPU code fell back to the slow interpreter (job image, local
  store address, calls and interpreted instructions), so missing lifted entry
  points can be added.

- CE build: RSX records dropped past the per-frame limit are now reported in
  run.log (rate-limited, plus a total at exit). `RSX_REC_DROPS=0` silences it.

- Private York build only: `R1_CE_PHASE_A=ON` selects CE filesystem,
  save, system utility, stereo/5.1/7.1 audio and ATRAC adapters. The normal build
  is unchanged. Run `python runtime_inventory.py <build>` from
  `project\tests\native_ce` to audit the linked runtime; `--require-ce`
  rejects remaining old modules or unresolved archive members.
  Adding `R1_CE_SPU=ON` rebuilds all 18 SPU images against CE and switches
  SPURS, raw SPUs, workload dispatch, event flags and reservation tracking
  together. This mode uses CE scheduling, not `PORT_SPU_SCHED`.
  Phase A also uses CE for 18 additional services, including fonts,
  JPEG/GIF decoding, PAMF metadata and guest callbacks for media exports
  and user selection. The shared title interface registers the existing
  HD pack provider without enabling water or temporal processing.
  The next batch switches the private host to CE clock, display and speaker
  queries, guest dialogs, overlay size queries, synchronization, network
  control, matching, HTTP, trophies and SAIL playback. With `R1_CE_PORT_ROOT`
  pointing at the reviewed CE checkout, the shared online provider replaces
  the old one. Online play remains opt-in. Offline requests now return an
  offline result instead of generating a placeholder ticket.
  CE audio/video decoders retain R1's AC3 output and movie texture waits.
  CE memory allocation keeps R1's guest address ranges and releases video
  watches when guest pages are freed.
  `R1_CE_PPU_SYNC=ON` requires `R1_CE_SPU=ON` and switches PPU workers,
  timers, mutexes, conditions and semaphores together. The private build
  checks both PPU register layouts and retains R1's thread syscall slots.
  Set `R1_CE_SPU_RELIFT` to the reviewed staging directory to use the 18
  CE-generated SPU images and both registries instead of rebuilding the
  previous lifts. A checksum mismatch stops configuration.
  `R1_CE_HOST_RUNTIME=ON` selects CE ELF loading, HLE dispatch, PRX, VFS
  and network services in the private Phase A build. Requires CE PPU sync
  and the reviewed online provider. R1 retains its VM and callback stack
  layout, guest clock, exit handling, mod write protection and network policy.
  York fast boot now copies the staged profile into a private HDD1 cache.
  Mounting the cache preserves the frontend's profile handoff.
  `runtime_inventory.py <build> --require-ce` checks linked runtime objects,
  not the removal of all title-specific source code.

- Hybrid Vulkan host: fixed the black cloud that hid the aircraft explosion in York. The renderer now skips refraction when its screen copy is unavailable, as in the D3D12 port.

- *(opt-in, Chimera builds)* `R1_CHIMERA_GEOMETRY=1` loads `shadercache\geometry\levelNN.r1geo` or `levelNNN.r1geo` asynchronously and checks it against `game.psarc`. Finalized GPU-fetch triangle lists with up to 32,768 indices can reuse exact packed vertex and optional UV streams within a fenced batch. Above 2,048 indices only vertex streams can be reused; the index upload stays private. Missing, partial, changed or ambiguous streams use the existing draw path. No shader, transform or instance replacement.

- *(opt-in, Chimera builds)* `R1_CHIMERA_GPU_INDICES=1` skips duplicate index uploads for closed GPU-fetch draws within a single batch. Up to 32 exact ordered sequences of at most 2048 indices; longer chains spill to direct writes. Reservations, triangle phase and CPU joins stay unchanged. No cross-batch reuse.

- D3D12 now stops with a crash report rather than reusing buffers after a failed fence signal, wait, timeout or device removal. Event notifications alone no longer count as GPU completion.

- *(opt-in, Chimera builds)* `R1_CHIMERA_INDEX_SPANS=1` shares exact ordered relative indices between asynchronous CPU vertex jobs until the next completed drain. The 32-span arena falls back to private copies when full. Vertex data, conversions and outputs are never shared. This does not affect GPU-fetch draws.

- *(opt-in, Chimera builds)* `R1_CHIMERA_CONTENT=1` lets identical, tightly packed single-level BC1/BC2 textures at different guest addresses share an already-bound texture within one batch. The cache holds up to 32 snapshots of 64 KiB each and compares every source byte. No reuse across batches, HD replacements or texture packs.

- *(profiling only)* `R1_FIFO_ATTRIBUTION=ON` plus `R1_WALKER_METER=1` logs `[r1-ownership]` every five seconds, including after the eight timing samples. `fifo` counts method packets reaching dispatch (excluding semaphore/control paths); `words` counts declared payload words. `banks` splits into sparse, shadow and full fallback writes; byte counts cover shadowed banks only. `draws` counts replay-loop draws by submission window, not guest draws. `earlyDraws` is a subset of `split`; `workers` counts chunks claimed by workers, not successful draws. Serial draws include ineligible batches; fallback events, retries and dropped chunks are separate.

- *(opt-in)* `R1_CHIMERA_FIFO=1` dispatches complete incrementing texture and vertex state packets in the quick walker. Mixed packets, draws, labels, transfers and control flow keep their existing paths.
- *(opt-in, Chimera builds)* `R1_CHIMERA_TEXTURE_POOL=1` retains up to 64 evicted texture allocations (64 MiB total). Reuse requires a completed batch fence, matching dimensions, format, slices and mip count, and a full upload. Texture contents are never treated as a cache hit.

- *(opt-in)* `R1_CHIMERA_STREAM=1` with `RSX_MT_REPLAY=1` and `R1_CHIMERA_BATCHES=1` lets workers start recording long runs before a target change. Handoff happens after a complete draw, at 192 draws or the configured split threshold if higher. Barriers, clears and target changes stay on the render thread.

- *(opt-in, Chimera builds)* `R1_CHIMERA_UPLOADS=1` compares full vertex constant banks in the first 256 slots per ring segment against CPU copies (~6 MiB total). Only changed 4 KiB pages are written. Sparse writes invalidate the copy. Independent of worker replay.

- *(opt-in)* With `RSX_MT_REPLAY=1`, set `R1_CHIMERA_BATCHES=1` to give each D3D12 recording worker its own starting state and command range. This avoids replaying earlier chunks to recover state. No gameplay speedup has been measured.

- Hybrid profiling only: configure with `-DR1_FIFO_ATTRIBUTION=ON` and enable `R1_WALKER_METER=1` to split the first eight reported walker windows into exclusive FIFO costs (`[fifo-cost]`). Draw slots are preallocated: `capacity` measures room checks and `publish` measures slot advancement, not heap allocation. State excludes texture copies, vertex shader lookup and constants. Wait and drain scopes cover the walker, including active help, not just blocked time. The extra probes compile out by default.

- Hybrid diagnostics: `R1_CHIMERA_SRV_PROBE=1` logs cumulative `[R1-SRV]` totals after the first prepass and every 300 batches. Requires `RSX_SRV_REUSE` (normally on) for staged windows. `potentialWrites` and `potentialJobs` count exact nonadjacent repeats within a batch, not actual savings. Jobs include inline queue work. `preJoinMs` includes observation and checksum work; `srvFinishMs` includes producer help, waiting and reference release. No bindings change.

- `R1_CHIMERA_FUSED=1` tests direct AVX2 widening into the D3D12 index buffer in hybrid builds. Off by default: the York comparison did not show a consistent gain.

- **Experimental R1 hybrid build (opt-in, developers):** Set `R1_CHIMERA_ROOT` to a ChimeraEngine checkout before the first `build.bat nopause` configuration. For existing builds, set the CMake cache path in both `build` and `build_game` (clear it to disable). D3D12 still renders and presents. Chimera prepares 32-bit and eligible 16-bit GPU-fetch indices (AVX2, 16–256 entries), fresh array fans and swizzled texture block offsets. R1 keeps its restart, continuation, unsupported index and reference texture paths. `[R1-Chimera]` logs cumulative preparation counts and primary DXGI results, not completed GPU draws or displayed frames.

- **Menu frame rate no longer sticks during play (#55)**: with a menu frame rate set (e.g. 30), some play states (aiming down sights, vehicles, the weapon wheel) were taken for "a menu is up" and stayed at the menu rate. "Menu up" now means the player update itself has stopped running.
- **Shared shader list**: 2,445 more pipelines from a full playthrough (thanks popdaniel942), 5,019 in total, so fewer first-time shader hitches.

- **Free camera in photo mode** *(opt-in)*: with `RFOM_FREECAM=1` (launcher: *Photo mode free camera*) F7 freezes the world and lets you fly the camera (WASD, Q / E down / up, right mouse or arrow keys to look, Shift / Ctrl faster / slower); culling and level of detail follow the camera. F7 again returns to the player.
- **HD world textures** *(opt-in)*: `HDUIPack.exe --world` now makes AI-upscaled (2x) level textures from your own game files (all campaign and multiplayer levels, ~8,400 textures, about 2-3 hours on the CPU) into `textures_hd\world`; the game uses them with `RSX_TEXTURES_HD=1` (launcher: *HD world textures*). Every mipmapped level texture is matched; missing or damaged files fall back to the game's own textures.
- **Faster with DLSS / FSR / frame generation in busy scenes (level 50: about 54.6 -> 58.3 fps)**: the per-draw motion matching (~5 ms a frame there) now runs on its own thread while the game's draws are still being recorded, instead of on the command walker the game waits on. Match quality is unchanged. `R1_MM_THREAD=0` = old way (launcher: Advanced › Testing › *Motion matching on its own thread*).
- **A bit faster again with DLSS / FSR / frame generation in busy scenes (level 50: about 54.5 -> 59.5 fps)**: the motion matcher now gets only the shader constants that changed since the previous draw instead of a full copy for every draw. `R1_MM_DELTA=0` = old way.

- **Faster SPU jobs in busy levels (level 80: about 43 -> 49 fps)**: (1) every SPU job ends with a jump back to the job loop, ~14,000 a second; on Windows that jump walked back through every function in between (`SPU_FAST_HALT=0` = old way). (2) Tight SPU loops that end in a computed branch went back to the dispatcher and saved/reloaded all registers on every pass; a branch that stays in the same function is now a direct jump (the busiest job: 0.116 -> 0.090 ms a run; `SPU_SELFLOOP=0` = old way). (3) The busiest job image now also keeps registers in locals (lifter fix for hooked jobs).

- **Benchmark no longer measures scripted intros**: a level that opens with a scripted player walk ran the benchmark at that sequence's original 30 fps (level 72: 29 fps measured, 83 fps in play). The benchmark now waits for the sequence to end (`RFOM_BENCH_SCRIPT_WAIT`, default 60 s). `RSX_START_BACKGROUND=2`: fully invisible test window.

- **Start without taking the focus** (for testing while the PC is in use): `RSX_START_BACKGROUND=1` opens the game window behind the others without activating it; with `RSX_FOCUS_PAUSE=0` it keeps running there. Off by default.

- **Faster in busy scenes (about +7% in level 20)**: large vertex data the game hasn't changed is now copied to the GPU once and reused, instead of every frame (it checks exactly, through the memory write watch, that the game hasn't rewritten it). In level 20 at 1080p it saved about 1.5 GB of copies a second; 6 runs each: 69.7 -> 75.5 fps. `R1_VTX_REUSE=0` = copy every frame as before (Advanced › Testing › *Reuse unchanged vertex data*).

- **Launcher responds faster (hovering and scrolling the settings pages)**: every repaint took 20-55 ms, most of it in copying the finished picture to the window with GDI+; long pages like Advanced and Saves & tools felt sluggish. The picture is now drawn into a Windows bitmap and copied with BitBlt: 5-7 ms per repaint, same picture. `LAUNCHER_FAST_PAINT=0` = old copy.
- **Performance page tidied**: the six *Experimental* renderer switches (batched barriers, Resizable BAR uploads, pipeline memo, present clear skip, fast motion matching, cheaper water checks) are no longer listed. They never changed the picture, but an A/B in level 20 (3 runs each) showed no gain, so they stay Off; their `RSX_*` variables still work.
- **Updates and rebuilds show a progress window instead of a console window** (Resistance3Port#54): *Update now* / Auto-install and the rebuild after a RecompLauncher update now run hidden behind one small window with a progress bar, the current step and the time left (download, install, then the build's own estimate). If something fails it says why, with *Open log*. `PORT_UPDATE_CONSOLE=1` = the old console window.
- **Weapon field of view** (RecompLauncher request): Graphics › View and F9 › PC Options now have a separate FOV for the gun in your hands (50 = PS3, up to 80). The game draws the weapon with its own camera, so the Field of view slider never changed it; with a wide view the gun looked huge. Default unchanged. `RFOM_GUN_FOV=<degrees>`.
- **Build no longer stops with "\Microsoft was unexpected at this time."** (issue #57 in the R1 repo): a folder in the Windows PATH written with quotes around it (e.g. `"C:\Program Files (x86)\..."`) broke the build-tools setup before anything compiled. The quotes are now removed for the build (Windows doesn't need them).
- **Updates through RecompLauncher now rebuild the game**: RecompLauncher installs the new files but only runs Setup on the first install, so after an update the old build kept running (e.g. 5.1 / 7.1 audio missing). Playing from RecompLauncher now checks the build against the version and, when they differ, builds the update first in a window (a few minutes, once per update; log: `logs\setup_script.log`).
## 0.4.4-beta

Fewer shader hitches, surround sound fix, zoom while turning and an ultrawide pause menu fix.

- **The shared shader list is always used**: the option to turn it off is gone from the launcher, and an Off saved by an older version no longer counts. The list only holds shader identifiers; the shaders are built from your own game files.
- **Bigger shared shader list (issue #55)**: a player's full-game playthrough added 844 pipelines (1730 -> 2574), so fewer first-time shader hitches in every level.
- **5.1 / 7.1 surround no longer drops to stereo (issue #52)**: on some launches the game's mixer got an old stereo copy of its speaker setup just after switching to 5.1 / 7.1, so the whole session played from the front left and right speakers only. 0.4.2's fix for this didn't stop it (in tests it even made it more likely), so it is off now. Instead the port checks the mixer while you play and, if the surround setup was lost, runs the game's own speaker setup again within a fraction of a second (all forced 5.1 / 7.1 test launches ended in surround). `RFOM_SURROUND_WATCHDOG=0` = old.
- **Zoom works while turning (issue #37)**: the game ignores the zoom button while the right stick (or mouse look) is turning, so aiming down the sights didn't engage while rotating, and with hold-to-zoom letting go didn't zoom back out until you stopped turning. Each zoom press now centres the right stick for a few frames (about 0.1 s) so the game takes it; mouse turning keeps going. `PAD_AIM_CENTER=0` = old.
- **No stretched flash when opening the pause menu at ultrawide (issue #2)**: with 21:9 / custom aspect, the pause menu (and the documents book) showed stretched for about a quarter second, because the port only knew the menu was open once its text had loaded. It now switches to 16:9 as soon as Start / Select is pressed in play and the game stops. `RFOM_PAUSE_PRESS_ASPECT=0` = old.

## 0.4.3-beta

Louder, correctly placed sound on stereo speakers and headphones.

- **Louder, correctly placed sound on stereo speakers and headphones** (RecompLauncher report): with *Speaker layout* on Auto, a stereo output still got the game's 5.1 layout. The game then placed sounds for 5 speakers while only left and right reached the output, so everything was about 4 dB quieter and sounds from the centre and behind went missing. Auto now uses the game's own stereo mix on stereo, as a PS3 on a stereo TV does. 5.1 / 7.1 systems are unchanged. *Speaker layout: 5.1 surround* (`RFOM_SPEAKERS=6`) = old.

## 0.4.2-beta

Fixes for York's speed, the main menu, surround sound and video playback, cleaner frame generation, and new launcher extras.

- **Fewer false antivirus alarms**: the small helper that fixes files dated in the future before a build (zip time zones) was a PowerShell script, and Kaspersky's heuristics took it for a malware trick (it changes file times), which also flagged the release zip on VirusTotal and in RecompLauncher. It is now a CMake script (`tools\fix_timestamps.cmake`) doing exactly the same.
- **No more cream screen at the start of Path of Least Resistance**: the level's opening showed a flat cream / yellow screen for about 1.5 s before the sky. The port started the GPU's depth-clear value at "nearest" instead of the PS3's "farthest", so a clear before the game set its own value hid everything in 3D and only the background colour was left. It now starts where the PS3's does (`RSX_ZCLEAR_RESET=0` = old). The ~0.6 s still picture just before a movie starts is the game's own built-in half-second wait (the same on PS3), not a port stall.
- **Videos no longer stutter or jump back (most noticeable later in a video)**: the game copies each video picture into one of 3 buffers while showing the previous one. Now and then the copy came a frame late and the port drew the buffer before it was refilled, so the video jumped back 2 frames and on 4, up to 3 times a second near the end of long videos such as the York intro. The PS3's GPU ran a frame behind and never saw this; the draw now waits for the copy (305 of 305 cases caught in a 110 s test, at most 32 ms). Video frames also reach the screen evenly now on G-Sync / FreeSync screens (32-34.5 ms apart instead of 28-39 ms). `RFOM_MOVIE_TEX_WAIT=0` / `RFOM_MOVIE_PACE=0` = old.
- **York runs fast again (issue #53)**: 0.4.x lost up to ~25 fps in York compared with 0.3.2. The more accurate PS3 maths added in 0.4 (*SPU extended-range floats*) treated the game's "very far away" value as a rare case and took its slow, exact path all the time, about 14% of each SPU thread. That value is now handled as the ordinary number it is; the result stays bit for bit the same (checked on 16.8 million edge cases). York: 62-72 fps before, 88 fps after (same scene as 0.3.2's 81-97); the accurate maths now costs nothing measurable (fix on 73.4 vs maths off 74.4 fps in a fixed-spawn test). The HUD-edge check for ultrawide screens also no longer runs at 16:9 and reads the GPU buffer faster.
- **Frame generation: much less doubling while turning**: the camera movement sent to frame generation was wrong on about 1 in 3 frames while turning (some objects gave a camera that only matched far away, and the check only looked far away). It now checks at mid distances too, so those objects are left out: in a turn test the camera matched the real motion on 91-100% of the picture on every frame (before: 6 of 20 frames at 0-30%). `RFOM_DLSS_CAM_MIDZ=0` = old.
- **Less ghosting around grass, fences and branches (DLSS / FSR / XeSS and frame generation)**: the motion data the upscaler and frame generation use drew see-through plants and fences as solid cards, so invisible wedge and spike shapes in front of walls and the ground got the plant's motion, and the picture smeared or doubled there when you moved. Those shapes are gone: false motion on a still screen dropped from 4.7% of the picture to 0.5% (the rest is real grass sway). `RSX_FSR_MV_CUTZ=0` = old.
- **Zoom set to Hold: quick re-press no longer drops the zoom (issue #37)**: letting go and pressing again within about 0.1 s (more likely at 30 fps) reached the game as the press that ends the zoom, so you were un-zoomed while holding and had to press again. The press is now kept from the game while it is still zoomed. Tested in game at 30 and 60 fps.
- **Dynamic resolution (remaster option, off by default)**: Upscaling › *Dynamic resolution*. With FSR 3.1, DLSS or XeSS and Upscaling below Native, the render share steps down when the GPU can't hold your frame rate and back up when there is room, by moving the corner the scene draws into, so nothing is rebuilt and the upscaler keeps its history (no hitch). *Dynamic resolution floor* sets how low it may go (75% of your share by default). Most PCs never need it in this game: the 3D scene is only ~2 ms of GPU time at 4K with DLSS Quality.
- **Main menu flicker and slowdown fixed (issue #50)**: with *GPU upload* left Off (the default) the main menu ran at ~4 fps and flickered. The menu's button-picture atlas is uploaded again every frame, and checking it read back from slow graphics-upload memory (~220 ms per frame). It now reads the game's own copy instead: the menu runs at its normal 30 fps on every setting.
- **Surround no longer turns into stereo at random (issues #39, #52)**: on some launches (about 1 in 3 when the CPU was busy) 5.1 / 7.1 played only from the front left and right speakers for the whole session. The game's sound engine starts in stereo for a moment before it switches to your speaker layout, and a stale copy of that stereo state could overwrite the switch. With a surround layout it now starts in surround right away (`RFOM_SURROUND_INIT_FIX=0` = old).
- **Pause menu no longer flips from stretched to normal (issue #2)**: with a stretched or custom aspect, opening the pause menu used to show it stretched for a moment before it snapped back. It now goes straight to the normal shape and stays there until you resume.
- **Taskbar progress**: while the launcher builds shaders or the HD UI pack, its taskbar button shows the progress too, so you can see it from another window.
- **Bug reports include launcher settings**: the "Make bug report" zip now also has settings.ini, so I can see every launcher option you picked.
- **Sound fades when you alt-tab**: when the game mutes in the background it now fades out and back in over 150 ms instead of cutting (`PORT_AUDIO_FADE=0` = old).
- **Soften high sounds (accessibility, off by default)**: Audio › PC remaster › *Soften high sounds* gently cuts sharp high sounds (above 8 kHz or 5 kHz) for tinnitus or sensitive hearing.
- **Last weapon key**: Q (rebindable on the Controls page) swaps back to the weapon you held before. New or reset key layouts get it; existing ones can add it with "Restore default controls".
- **Settings share code** (launcher, Extras page): *Copy settings code* puts every option you changed on the clipboard as one line of text, to post for others or use on another PC; *Paste settings code* applies one (only the options in the code change, `settings.ini` is backed up first). Your monitor, language, save and game folders are never included.
- **Add to Steam** (launcher, Extras page): adds the game to your Steam library as a non-Steam game, with the game's own PS3 artwork as the library picture and background, so it starts from Steam, Big Picture or Steam Input. Close Steam first; Steam's list is backed up (`shortcuts.vdf.bak_port`) and is left alone if it can't be read. Windows only (on Linux / Steam Deck add it by hand, see INSTALL).
- **Fewer antivirus false alarms**: Setup no longer includes a prebuilt `RFoMSwitch.exe` (the small black-screen helper for level loads). Several antivirus programs, Microsoft Defender among them, guessed it was malware. Setup still builds it on your PC together with the game, so nothing changes in play.

## 0.4.1-beta

A small hotfix and extras update.

- **Compendium**: Setup now builds a local page of the game's weapons, enemies and intel (text, pictures and stats) from *your own* game files. Open it from the launcher's new **Extras** page. Nothing from the game is shipped or downloaded.
- **Clearer Setup**: the first-install time estimate now depends on your CPU, and Setup prints it at the start.
- **Fewer antivirus false alarms**: developer-only scripts are no longer in the player zip, and the launcher and installer now carry proper version information.

## 0.4.0-beta

### Highlights

- **Smoother frame rate**, especially at 60 fps and below, with fewer stutters and short freezes while playing.
- **Fewer shader stutters on first play:** the game now pre-builds a shared list of shaders recorded in a full playthrough before you start.
- **Grimsby Cathedral softlock fixed** with a safety net (GitHub #47), plus fixes for Hale walking into walls in level openings and scripted walks with the mouse.
- **New PC remaster options (all opt-in):** motion blur, colour grading (LUTs), headphone 3D audio, full dynamic range, Sixaxis tilt / shake, DualSense adaptive triggers.
- **Modern aiming for controllers** (GitHub #36) and a Lynx (jeep) you can drive with W / S.
- **More accurate picture:** many small fixes to how the renderer copies the PS3 graphics chip, and a fix for flickering shadows.
- **New launcher look:** a Home page with a big Play button and no debug / test options, plus *Verify game files* and *Export discovered shader pipelines*.
- **Automatic updates are now on by default:** the launcher downloads a new version, rebuilds only what changed and keeps your settings, saves and game copy.

### Performance

- Smoother frame pacing at 60 fps and below: the game no longer waits for each picture to reach the screen before starting the next one (GitHub #41).
- The frame limiter now holds an exact 60 fps instead of drifting slightly below.
- Fixed-refresh screens (no G-Sync / FreeSync): no more picture freezes, V-Sync on the title screen, and the game never runs faster than your frame-rate setting (GitHub #38, #41, #42, #43).
- A PC that can't hold 60 fps on a 60 Hz screen now settles at a steady 30 instead of jumping around.
- Fewer 50-70 ms hitches: level data is now read ahead instead of on the game's main thread.
- Heavy stutter at the first Stalker fixed (level42).
- Fewer rare 2-second freezes when a frame is shown.
- Less CPU work on the game thread: faster vector maths, faster game locks and a better function-call cache.
- Fixes taken from upstream ps3recomp: fewer rare hangs and crashes at level changes and loading, and shorter stalls.
- Many small renderer speed-ups (render-target lookups, end-of-frame check, texture change check, gentler waits on the SPU jobs).
- Laptops with two graphics chips now use the fast (discrete) GPU automatically.
- Several renderer speed experiments you can try *(opt-in)*: Resizable BAR uploads, cheaper pipeline lookups, batched barriers, no extra clear before present, faster motion matching, and keeping compiled shaders after an update.

### Graphics & DLSS / FSR

- FSR sky ghosting: FSR now uses fixed exposure like DLSS.
- DLSS / FSR: the sky keeps moving when the camera is briefly lost, which eases ghosting.
- Frame Generation: steadier camera in turns, the gun is recognised correctly, and it pauses cleanly when the HUD disappears.
- Texture sharpening is now applied only to the upscaled 3D scene, not to the HUD.
- Renderer accuracy pass, closer to RPCS3's most accurate settings: shader precision, vertex decoding, texture changes, mirrored textures, cube maps, shadow-map edges, alpha test, clip planes, and a guard against broken (NaN) pixels.
- Ultrawide: the HUD and menus are kept in a centred 16:9 area at their normal shape instead of stretched.

### Fixes

**Visual**

- Shadow flicker: shadow-map edges are now read the way the game expects.
- Cream / white screen (GitHub #46): not reproduced yet, but the game now detects it and writes a report to the log.
- Auger see-through shimmer: a fix exists but is **off** for now, because it made the screen flicker in testing.

**Crashes and hangs**

- Fewer rare hangs and crashes at level changes and while loading (upstream ps3recomp fixes).

**Gameplay**

- Grimsby Cathedral: the Steelheads now break through the boarded door even if a Leaper gets stuck out of reach (GitHub #47).
- Hale no longer walks into walls during the level-opening walks (Bracknell).
- Scripted walks work correctly with mouse look (GitHub #38).
- Aim assist no longer stays off for good after playing with keyboard and mouse.
- Enemy AI thinks at the PS3 pace at 60 fps and above.
- Infinite ammo cheat now works (GitHub #40).
- Zoom set to *Hold* follows the game's own zoom state (GitHub #37).
- Reapers (dual pistols): right click fires the left gun.
- Sound no longer cuts out when the frame rate is low.
- Less audio crackle in loud scenes (smoother volume limiter).
- More exact CPU and SPU maths, closer to a real PS3.
- Frame-time and statistics reports no longer count loading screens, menus or pauses as stutter, and are written on every exit.

### Remaster options (all opt-in)

All of these are off by default. In game, the F10 / F9 menu lists them, with an **Original PS3 look** switch that turns them all off at once.

- **Motion blur** (25-100%), with the weapon and arms kept sharp.
- **Colour grading (LUT):** put your own `.cube` file in the new `luts` folder.
- **Headphone 3D audio** through Windows Spatial Sound.
- **Full dynamic range** audio (no volume limiter).
- **Sixaxis motion:** tilt / shake prompts work with a motion controller.
- **DualSense adaptive triggers** on a PS5 controller.
- **Handheld 800p preset** next to the Steam Deck preset.
- **Benchmark:** runs now save a results folder (and optional screenshots), and a tool compares two runs.
- **Discord** status now shows the difficulty.

### Controls & audio

- **Modern aiming for controllers** (GitHub #36) *(opt-in)*: smoother, round stick aiming with curve and deadzone settings.
- **Lynx (jeep):** W = gas, S = brake / reverse, A / D steer.
- No more Windows *Sticky Keys* pop-up when you press Shift five times.
- Alt no longer opens the hidden window menu in windowed mode.
- New switch to let the PC sleep while the game runs (the PC stays awake by default, as before).
- **Unlock all extras** cheat *(opt-in)*: opens Superhuman, the skins and all Extras rewards. Trophies are off until you restart the game, and anything the game saves while it is on stays in that save, so use a separate save slot.

### Launcher & setup

- **New launcher look:** a Home page with a big Play button; the debug and test options are no longer shown.
- **Automatic updates are now on by default:** when a new version is out, the launcher downloads it, rebuilds only what changed and keeps your settings, saves and game copy. If anything fails, the old files are put back. Set *Updates* to *Notify* (or *Off*) to be asked first.
- **Verify game files** (Saves & tools): checks every game file and lists any that need copying again.
- **Export discovered shader pipelines** (Saves & tools): see *Shaders* below.
- Testing and diagnostic options are no longer shown: every new fix is on, every log is off. Testers can still set any switch in a `user.bat` next to `run.bat` (see [SETTINGS.md](SETTINGS.md)).
- Texture-view cache is now simply On (19 million self-checks found no difference), saving CPU time per draw.
- PC remaster options grouped on the Graphics, Audio and Controls pages.
- Tool for building a faster, profile-optimised game automatically (advanced).
- Automatic checks on GitHub for new contributions (thanks to undecuple, PRs #32-#35).

### Shaders

- **Shared shader list:** the shaders seen in a full playthrough (1,732 pipelines) now ship with the port and are built while *Compiling shaders* shows at start, so far fewer stutters the first time you reach a level. The list holds only identifiers, no game data: the shaders are built from **your own** game files.
- **shaderscan updated** (the tool Setup downloads to prepare shaders from your game files): it now covers almost the whole shared list (about 85% → over 99%).
- **Help grow the list:** after playing, click **Export discovered shader pipelines** in Saves & tools and send me the file it makes (`shadercache\my_pso_seed_r1.txt`). Nothing is uploaded automatically.
- After this update all shaders are compiled once more (the shader format changed).

### For testers / technical

Switch names for the items above (details in [RELEASE_HISTORY.md](RELEASE_HISTORY.md) and [SETTINGS.md](SETTINGS.md)):

- Frame rate: `RFOM_LIMITER_DEADLINE`, `RFOM_AI_RATE30`, `RFOM_VBLANK_LOCK` (opt-in), `RSX_DISP_SCAN_REV`, `PPU_ICALL_2WAY`, `SPU_LOCKLINE_SLEEP`.
- Shaders: `PORT_SHADER_PRELOAD`, `PORT_SHADER_SEED`, `PORT_SHADER_RECORD`, `RSX_PSO_LIB_ANY_BUILD`, `RSX_FP_FINITE`.
- Renderer: `RSX_FSR_AUTOEXP`, `RFOM_CAM_FILL_DECAY`, `RSX_LOD_BIAS_SCENE`, `R1_RT_READSTAMP`, `RSX_MIRROR_HW`, `RSX_CUBE_FACE_EXACT`, `RSX_SHADOW_BORDER`, `RSX_ALPHA_FLOAT_RT`, `RSX_CLIP_OUTMASK`, `RSX_TEX_WRITEWATCH`, `RFOM_SHADOW_TAPS`, `R1_RT_BLIT` (off), `R1_RT_BLIT_SAFE`, `R1_MV_MRT`, `RSX_GPU_UPLOAD`, `RSX_PSO_MEMO`, `RSX_BARRIER_BATCH`, `RSX_PRESENT_NOCLEAR`, `RSX_FSR_FASTMATCH`, `RSX_RTVTX_FAST`, `RSX_SRV_CACHE`.
- Gameplay: `RFOM_CATHEDRAL_ASSIST`, `R1_CREAM_PROBE`, `PORT_CHEAT_UNLOCK`.
- Remaster: `PORT_MBLUR`, `PORT_MBLUR_WEAPON_MASK`, `RFOM_LUT`, `PORT_SPATIAL_AUDIO`, `PORT_AUDIO_FULL_RANGE`, `PAD_SIXAXIS`, `PAD_ADAPTIVE_TRIGGERS`, `PORT_PAD_MODERN_AIM`.
- Windows: `WIN_ACCESS_HOTKEYS_FIX`, `WIN_ALT_MENU_FIX`.
- New diagnostic logs (off by default): `PORT_PPU_SAMPLE`, `R1_WALKER_METER`, `PORT_HITCH_LOG`, `RSX_RECPROF`, `SPU_JOB_TIMING`.
- The game's code has to be generated again for this update (Setup does it), so updating takes longer than usual.

## Older versions

The notes for 0.3.2-beta and earlier are in [RELEASE_HISTORY.md](RELEASE_HISTORY.md).
