# PC remaster options

The port plays like the PS3 game by default. The **PC remaster** options add things the PS3 version didn't have. Every one of them is **off by default**. You'll find them in the launcher under *Graphics / Controls / Audio › PC remaster*, and in game in the F10 / F9 extras menu. There, **Original PS3 look** turns them all off at once.

## Available now

| Option | Where | Setting | What it does |
|---|---|---|---|
| Motion blur | Graphics › PC remaster | `PORT_MBLUR` | Camera and object motion blur. The weapon is masked out (`PORT_MBLUR_WEAPON_MASK`). |
| Colour grading (LUT) | Graphics › PC remaster | `RFOM_LUT` + strength | Grades the picture with a `.cube` file from the `luts` folder. |
| Handheld 800p preset | Graphics › *Recommended for your PC* | (button) | 1280 x 800, low quality tier, made for handheld PCs. |
| Headphone 3D audio | Audio › PC remaster | `PORT_SPATIAL_AUDIO` | 3D sound on headphones through Windows Spatial Sound. |
| Full dynamic range | Audio › PC remaster | `PORT_AUDIO_FULL_RANGE` | No PS3 loudness compression. |
| Sixaxis motion | Controls › PC remaster | `PAD_SIXAXIS` | Uses the controller's real motion sensors for the game's tilt / shake prompts. |
| DualSense adaptive triggers | Controls › PC remaster | `PAD_ADAPTIVE_TRIGGERS` | R2 resistance wall and light L2 resistance during play (PS5 controller). |
| **Number keys pick weapons** (new) | Controls › PC remaster | `RFOM_WEAPON_KEYS` | Keys 1-9 pick the 1st-9th weapon you carry, through the game's own weapon switch (normal animation and rules). Other bindings on 1-9 are dropped while it's on, so give *Find partner* (key 1 by default) a new key. See [CONTROLS.md](CONTROLS.md). |
| Benchmark comparison | Saves & tools | `RFOM_BENCH` | Scripted benchmark with run folders and `tools\bench_compare.ps1`. |
| Discord status | Interface & Notifications › Photo mode and Discord | `RFOM_DISCORD` | Shows "Playing the campaign" and the difficulty. |

## Looked at, not possible yet

These were researched in the game code. Each one is blocked for the reason given. If that changes, it will come back as an opt-in option.

| Idea | Why not yet |
|---|---|
| Free-camera photo mode | F7 photo mode pauses the game and hides the HUD. A free camera needs the game's camera position and matrices, which haven't been decoded. Moving the view in the renderer alone would break culling and the fog / lighting the game computes for its own camera. |
| Chapter name in the Discord status | All chapter titles sit in one global text table. Nothing found so far says which one is current, and the level files don't map one-to-one to chapters. |
| Longer-lasting shell casings and bullet holes | Their lifetime comes from fixed-size pools (the oldest are reused), not from a timer. Making the pools bigger means moving game memory, which isn't safe. |
| Subtitle background box, recolouring the game's own reticle | The renderer sees the HUD as anonymous textured quads, so subtitles and the reticle can't be told apart reliably. The port's own crosshair options do have colours. |
| Contact shadows, volumetric fog, god rays | They need the sun / main light direction, and the game doesn't keep one in a readable place. |
| Full-rate animation for distant characters | No distance-based animation slow-down was found in the game code, so there's nothing to switch off. |
| No letterbox bars in cutscenes | The bars are part of the pre-rendered movies and the cutscene camera. |
| Higher-precision depth (reversed-Z), skin shading | Both change how every surface is drawn. Without the game's material data they cause visible errors, so they're not safe. |
| Ray-traced shadows and reflections | A research project of several months, not an option. |
| Two-monitor split-screen | Local split-screen works on one screen. Two windows would need a second full render of the game. |
| Online co-op | Needs community servers (PS Rewired / RPCN). Online custom games are in the launcher as an experiment. |

See also [ROADMAP.md](ROADMAP.md).
