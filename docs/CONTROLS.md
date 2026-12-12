# Controls, local co-op and online

> The detailed part of the old README, moved here unchanged. Where the text says *see Section*, that section is on this page or on another one: [Install](INSTALL.md) · [Controls](CONTROLS.md) · [Features](FEATURES.md) · [Settings](SETTINGS.md) · [Technical](TECHNICAL.md) · [FAQ & known issues](FAQ.md) · [Changelog](CHANGELOG.md). Back to the [README](../README.md).

## Controls

Keyboard and mouse, Xbox controllers, PlayStation pads (DualShock 4, DualSense, DualShock 3 with its driver) and Switch Pro / Joy-Con all work, and you can switch between them at any time. Controllers are read through SDL3 (built in, no extra DLL), over USB or Bluetooth, so **DSX, DS4Windows and Steam Input are not needed**, and work best closed: they can hide the real controller from other programs (HidHide) and show only their virtual Xbox pad. If they run anyway and the port sees both the real controller and the tool's virtual copy, the copy is recognised by its mirrored input and ignored, so it doesn't become a ghost player 2 (with local co-op off, the default, a second controller never becomes player 2 anyway). If SDL3 can't start, the port falls back to XInput (`logs\run.log`: `[cellPad] controllers: SDL3` or `SDL3 could not start`; a build made without SDL3 says `controllers: XInput only`). If a controller isn't seen, `logs\run.log` lists every controller SDL3 found (`[pad-sdl3] controller 1: ...`), controllers it can't use, and notes when HidHide or a Steam setting may be hiding one.

- **Button prompts follow the last device you used.** On keyboard and mouse the game shows your key bindings. On an Xbox / XInput controller it shows Xbox buttons that match the real mapping: Cross = **A**, Circle = **B**, Square = **X**, Triangle = **Y**, L1/R1 = **LB/RB**, L2/R2 = **LT/RT**, L3/R3 = **LS/RS**, Select = **View**, Start = **Menu**. The Xbox glyphs are drawn by the port (coloured circles with letters); no Microsoft artwork is used. A PlayStation controller (by its SDL3 type, or with XInput by its USB / Bluetooth ID) keeps the PlayStation symbols. Switch controllers are read by button position (bottom = Cross) and show PlayStation symbols; with *Nintendo button layout = Nintendo style* A (right) confirms and B cancels, and the prompts show the Xbox-style letters. `RFOM_PAD_GLYPHS=auto|xbox|ps` overrides the choice (default `auto`; use it under Steam Input if the real controller type isn't reported).
- **Controller hot-plug:** controllers are polled every few milliseconds, so plugging one in or pulling it out works at any time without a restart. The log shows `[cellPad] controller N connected` / `disconnected`.
- **Mouse look is native.** Raw mouse movement (Windows raw input) turns the player's camera directly, 1:1 on foot; it is not converted into an analog stick. Scoped weapons scale it by their zoom.
- Melee and interact are split onto separate keys (on the PS3 they shared a button).
- Bindings are edited in the launcher (Controls page) or by hand in `controls.txt` (`KEY = ACTION`, one per line; the header of the file lists every key and action name).

Mouse and controller options in `controls.txt`:

| Option | Default | What it does |
|---|---|---|
| `mouse_look` | `direct` | `direct`: raw mouse deltas turn the camera. `stick`: the old analog-stick emulation. |
| `mouse_sensitivity` | `2.00` | Overall mouse speed (also multiplied by the game's own Look Sensitivity). |
| `mouse_degrees_per_count` | `0.050` | Degrees turned per mouse count in direct mode, before `mouse_sensitivity`. |
| `mouse_invert_y` | `0` | `1` inverts vertical look. |
| `mouse_deadzone`, `mouse_smoothing` | `0.28`, `0.03` | The stick the mouse feeds where it doesn't turn the camera directly (vehicles, turrets; everywhere with `mouse_look = stick`). The deflection starts past this deadzone, and fractions of a stick step carry over to the next frame. |
| `mouse_tank_sensitivity` | `1.0` | Tank turret (Ice and Iron): moving the mouse turns the turret by a set angle, the same as on-foot look (`mouse_degrees_per_count` × `mouse_sensitivity` × the game's Look Sensitivity), times this value (0.05–10). The turret no longer speeds up slowly from a stick deflection. `RFOM_TANK_MOUSE=0` turns this off. |
| `mouse_release_key` | `F8` | Frees / recaptures the mouse cursor. |
| `pad_interact` | `NONE` | A controller button that only uses things (doors, switches, vehicles); the Action button then only melees. `NONE` = as on PS3. |

More input options (launcher → Controls page, written to `settings.bat`; log line at start: `[controls] PC options: vertical mouse x.., stick deadzone .., curve .., zoom hold|toggle (game)`):

| Launcher setting | Choices (default) | Environment variable | What it does |
|---|---|---|---|
| Vertical sensitivity | 50%, 75%, **Same as horizontal**, 125%, 150%, 200% | `PAD_MOUSE_SENS_Y=0.1..4` | Up/down mouse speed relative to left/right (direct and stick mouse look). |
| Zoomed sensitivity | 50%, 75%, **Same**, 125%, 150% | `RFOM_ADS_SENS=0.1..3` | Extra mouse multiplier while zoomed or scoped, on top of the automatic zoom matching (`RFOM_ZOOM_SENS`). |
| Zoom | **Toggle** (PS3), Hold | `PAD_AIM_HOLD=1` | Hold: zoomed only while the zoom key / R3 is held. The game's zoom is a toggle, so the port presses zoom again when you let go (keyboard, mouse and the first controller), timed in game frames; whenever the key is up and the game is zoomed (it ignored a press, zoomed again by itself, a long pause, a keyboard / controller switch) it is pressed again until the zoom ends. Pressing again right after letting go keeps the zoom on (the game is still zoomed, so the press is not passed on as the toggle that ends it). `PAD_AIM_HOLD_OLD=1`: the old one-shot press; `PAD_AIM_TEST="<press ms>:<release ms>,..."` (diagnostics) plays that schedule on the zoom key once `logs\aimtest.now` exists and logs every frame (`[aimtest]`). |
| Stick deadzone | **Default** (24%, per axis, as on PS3), 5-30% | `PAD_DEADZONE=0..0.9` | A radial deadzone for both controller sticks, rescaled so the full range stays usable. Raise it if the view drifts. |
| Stick response curve | **Linear**, Fast, Precise, Very precise | `PAD_CURVE=0.5..3` (exponent; 1 = linear) | Above 1: small movements are slower for fine aiming; below 1: quicker. A curve other than 1 also switches the sticks to a radial 24% deadzone when none is chosen. |
| Stick outer deadzone | **Off**, 5, 10, 15% | `PAD_OUTER_DEADZONE=0..50` | The outermost part of the stick's travel already counts as full deflection (worn sticks reach full turn speed). |
| Stick anti-deadzone | **Off**, 10, 20, 30% | `PAD_ANTI_DEADZONE=0..50` | The smallest movement outside the deadzone already starts at this much deflection, skipping the game's own dead zone. |
| Trigger deadzone | **Off**, 10, 20, 30% | `PAD_TRIGGER_DEADZONE=0..50` | L2 / R2 only count once pulled this far. |
| Turn boost | **Off**, 90, 180, 270 deg/s | `PAD_TURN_BOOST=0..720` | Look acceleration: the right stick held at the edge ramps up extra turn speed (not while zoomed). |
| Modern aiming | **Off**, On | `PORT_PAD_MODERN_AIM=1`; `PORT_PAD_MODERN_CURVE=classic|linear|<exponent 0.5..4>` (default classic); `PORT_PAD_MODERN_DZ=<0..50 %>` (default 24) | Issue #36. Round (radial, Halo MCC-style) right-stick aiming: the game turns each look axis separately with a roughly squared response, so diagonals are slow and pulled toward straight lines. On: scaled round deadzone, no squircle, your chosen response curve, and each axis pre-shaped so the game's own curve turns the view in the direction you push, as fast diagonally as straight. The outer and anti-deadzone settings above also apply. Launcher rows *Modern aiming*, *Modern aiming curve*, *Modern aiming deadzone*; also in F9 (live). The move stick is unchanged. |
| (no launcher option) | **On**, Off, Left stick only | `PORT_KBM_WHEEL=0\|left` | Weapon wheel on keyboard & mouse: while the wheel key (E) is held, moving the mouse toward a slot (or WASD, diagonals full length) picks it, and the choice stays until you let go; the view holds still meanwhile. The direction goes to the left stick and, with direct mouse look, the right stick. `0` = old behaviour; `left` = left stick only. |
| Crouch | **As the game**, Toggle, Hold | `PAD_CROUCH_MODE=toggle\|hold` | Experimental. Toggle / hold for the crouch button (L2, C). L2 is sprint in some layouts, so it follows the same mode. |
| Vibration | **100%**, 75, 50, 25%, Off | `PAD_RUMBLE=0..100\|off` | Rumble strength of every controller (both motors scaled). |
| Confirm button | **Cross**, Circle | `PS3_ENTER_BUTTON=circle` | The console's "enter button" setting (Japanese layout: Circle confirms). Keyboard Enter / Esc keep meaning confirm / back in menus. Experimental: the game may keep its own layout. |
| Controller in the background | **Auto**, On, Off | `PAD_BACKGROUND_INPUT=1\|0` | Auto: controllers keep working while another window has focus only when *In the background* is *Keep running* or *Mute only* (the game keeps running). |

"Restore default controls" also resets these.

**Controllers (SDL3), gyro and light bar** (launcher → Controls page, and in game *More PC Options*; written to `settings.bat`). Rumble works on every pad that has it, DualSense included. **Gyro aiming** (DualShock 4, DualSense, Switch Pro, Joy-Con; off by default) turns the camera directly like the mouse (smooth, not limited by the stick; with `mouse_look = stick` it drives the right stick instead). Leave the controller still for about a second after it connects so its resting drift is calibrated.

| Launcher setting | Choices (default) | Environment variable | What it does |
|---|---|---|---|
| Controller support | **SDL3**, XInput | `PAD_BACKEND=sdl3\|xinput` | XInput = the old path (Xbox pads and wrappers only, up to four, no gyro / light bar). `sdl2` is accepted and uses SDL3. Restart to change. |
| Gyro aiming | **Off**, On, While zoomed | `PAD_GYRO=0\|1\|aim` | `aim`: only while zoomed in / scoped. |
| Gyro sensitivity | **2x**, 0.5x-6x | `PAD_GYRO_SENS=0.05..20` | View degrees per controller degree. |
| Gyro vertical | **Normal**, Inverted | `PAD_GYRO_INVERT_Y=1` | On top of the game's own invert setting. |
| Gyro turning axis | **Controller**, Player | `PAD_GYRO_SPACE=local\|player` | Player: yaw follows gravity, so it works with the controller flat or upright. |
| Gyro calibration | **On connect**, Off | `PAD_GYRO_CALIBRATE=0` | Off: no 1 s still-calibration. |
| Sixaxis motion (remaster) | **Off**, On | `PAD_SIXAXIS=1` | Launcher *Controls › PC remaster*. The pad's real accelerometer / gyro go to the game's Sixaxis words (tilt / shake prompts); SDL3 controllers only. |
| DualSense adaptive triggers (remaster) | **Off**, On | `PAD_ADAPTIVE_TRIGGERS=1` | Launcher *Controls › PC remaster*. PS5 controller only: R2 resistance wall, light L2 during play; cleared in menus / pause / exit |
| Number keys pick weapons (remaster) | **Off**, On | `RFOM_WEAPON_KEYS=1` | Launcher *Controls › PC remaster*. Keys 1-9 pick the 1st-9th weapon you carry (in inventory order) through the game's own weapon switch, so the normal switch animation and rules apply. Other bindings on 1-9 are dropped while it is on: the default *Find partner* key 1 needs a new key in *Key bindings*. `WEAPON1`..`WEAPON9` can also be bound in `controls.txt`. |
| Last weapon key | **Q** (rebind in *Controls › Key bindings*) | `controls.txt`: `Q = WEAPON_LAST` | Swaps back to the weapon you held before, through the game's own weapon switch (it waits for a reload or throw to finish). Remembered per player; if that weapon is no longer carried nothing happens. Older `controls.txt` files don't have it: bind it in the launcher or *Restore default controls*. |
| Light bar | **Player colour** (blue), Off | `PAD_LIGHTBAR=0` | DualShock 4 / DualSense light bar. |
| Nintendo button layout | **By position**, Nintendo style | `PAD_NINTENDO_SWAP=1` | Switch controllers: A confirms, B cancels. |
| (none) | **Automatic** (the one used last) | `PAD_P1_CONTROLLER=1..8` | Which controller (SDL3: in connection order) is the player's while it is connected; otherwise the controller used last (SDL3; with XInput or local co-op on, the first connected one). |
| (none) | **On** | `PAD_DEDUP=0` | Keep virtual duplicates (DSX / Steam Input / DS4Windows / ViGEm) as separate controllers. With it on, a controller that connects while another one is playing joins once it is used on its own; one that copies several different inputs of the other controller is ignored until several different buttons are pressed on it while the other controller is untouched (and is still watched after that). |
| (none) | **360** | `PAD_GYRO_STICK_DPS=deg/s` | Gyro speed equal to a full right stick (only when gyro drives the stick). |

### Keys that always work

| Key | What it does |
|---|---|
| **Alt + Enter** | Switch between borderless fullscreen and a window. |
| **F8** | Free / capture the mouse cursor (changeable with `mouse_release_key`). |
| **F10**, or hold **Esc** for 1 s, or hold **Start / Menu** for 1.5 s | **PC menu**: Resume / PC Options / Quit to Desktop (see *Window, focus and quitting*). It always opens on Resume (the mouse takes over the highlight only once moved). The game is paused and muted while it is up, and its SPU threads idle instead of spinning. |
| **F12** or **PrtScn** | Screenshot: a PNG in the `screenshots` folder (`RFOM_YYYYMMDD_HHMMSS_mmm.png`); a "Screenshot saved" toast shows briefly. |
| **F3** | Performance overlay (see *Performance overlay*). |
| **Alt + F4** / the window's close button | Also quits cleanly (waits for a save in progress). |

## Local co-op
Two players on one PC, split-screen, as on PS3. In the launcher, Controls page, set **Local co-op (split-screen)** to **On** (it is off by default, so a second controller, or a virtual copy of your controller made by DSX / DS4Windows / Steam Input, can't start split-screen by itself). Then main menu → the co-op / split-screen option, and press **START on the second controller** to join. Each controller is a player; the keyboard and mouse belong to player 1.

- With local co-op off (the default): one player. Player 1 = the keyboard and mouse plus **the controller you used last**: pick up any connected controller and press a button, and it takes over (Controller support = SDL3, the default; with XInput it is the first controller). The game never sees a second controller.
- With local co-op on: player 1 = the keyboard and mouse plus the first controller found.
- `logs\run.log` shows the choice: `[cellPad] local co-op: off ...` / `on, player 2 = ...`, and `[cellPad] player 1 <- controller N (used last)` when another controller takes over.
- **A real second controller is ignored?** Unplug it and plug it back in; `PAD_DEDUP=0` turns the duplicate check off.

| Option | Values | Variable |
|---|---|---|
| Local co-op (split-screen) | **Off**, On | `PAD_COOP=1`: a second controller can join as player 2. Off (`PAD_COOP=0` or unset): the game sees only player 1, and extra controllers (or duplicate virtual pads from DSX / Steam Input / DS4Windows) can't join. *Player 2 controller* applies when it is On (outside the launcher, with `PAD_COOP` not set at all, setting `PAD_P2_CONTROLLER` turns it on) |
| Player 1 controller | **Automatic**, Controller 1-8 | `PAD_P1_CONTROLLER=<1..8>`: the controller that is player 1 (needs Controller support = SDL3, numbered in the order they were connected). Automatic = the controller used last (co-op off) or the first one found (co-op on) |
| Player 2 controller | **Automatic**, Controller 1-8 | `PAD_P2_CONTROLLER=<1..8>`: the controller that is player 2 when Local co-op is On (numbered as above; needs Controller support = SDL3) |

In co-op the mouse turns only player 1's camera, at the same speed as in single player (`RFOM_COOP_ML`). There is no *Player 2 uses keyboard and mouse* option in Resistance: Fall of Man: the port's mouse look writes straight into player 1's camera, so the keyboard can't be player 2. W/S/A/D drive the Lynx from its driver seat (`RFOM_KBM_DRIVE`); Space / C (the game's gas / brake buttons) work too. Online play (PS3: 40 players on Sony's servers, now closed) is optional: see *Multiplayer* under the launcher pages (community server, off by default); an older RPCN / PS Rewired path is described under Online (experimental) below.

## Online (experimental)

Off by default; single player is the same with it off. `PORT_ONLINE=1` turns on real network sockets, signs in to RPCN with your own existing account and points the game's server names at a community server such as PS Rewired (psrewired.com). Copy `online.ini.example` to `online.ini` next to `run.bat`, then fill in `rpcn_user` / `rpcn_password` and uncomment the PS Rewired lines. `online.ini` keeps the password in plain text and is never committed; the port sends RPCN only the derived hash, as RPCS3 does. Untested against the live server: the port is game version 1.00, and the server may expect the last patch. Levels load in a second process, which signs in again and drops any open connection. Details: `ps3recomp/docs/ONLINE.md`.
