"""Private York fast boot or --menu. Only --play starts the window; default is read-only."""
import argparse
import hashlib
import math
import os
import re
from pathlib import Path
import shutil
import stat
import subprocess

import capture


BUILD = capture.ROOT / "play-host-11"
STAGE = capture.ROOT / "user-play-11"
HOST = r"build_game\r1_ce_play.exe"
ELF = r"game\game.elf"
EBOOT = r"game\EBOOT.elf"
MENU_REVIEW = ("50BB53240F3470481037A9A03E608A6082DF1BA9B7F8E03B614C937CE25C99F8",
               "A9365CFFEC2CE579789327C361A895C1B8AFF84CFBCD76B3ABFF6DE72B739A17",
               "59F560D221ACB946F325627317E983D8B81A0DB721A9B25280D8FBD277776177")
HAND = r"logs\exitspawn_data.bin"
YORK_SEED_SHA256 = "ac70a2a7103f74bc370c728e21b40a68fb83f3f31fac7b637192e5cd00234bae"
REVIEW = ("7E145385E12CFD87F68FACA887F3F4CEF274CA22E3F84DFD5A05FA6F6D235ABC",
          "C78C277D94034C2751D5CFBCA2AF66F875C79B7BA468C068BC6E660001AD6E8D")


def check_path(path):
    if path.resolve() != path or path.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise RuntimeError(f"Redirected path: {path}")
    if path.is_file() and path.stat().st_nlink != 1:
        raise RuntimeError(f"Shared file: {path}")


def inputs(menu=False, direct=False, *, training=False):
    build, pins = (capture.ROOT / "phase-b-session" / "host", MENU_REVIEW) if menu else (BUILD, REVIEW)
    if training:
        if not (menu and direct):
            raise RuntimeError("Training requires direct Level 40 boot")
        build = build.with_name("host-fair-training")
        pins = ("B9CD8850C4A0EB434E868D30643B6F79E8D91064A15AC50C76423762EC9C2AEF",
                "6B8FD8C3E2147B9389FD52575A986F9BE486D50F79F0ABE1836353F9C44F1068",
                MENU_REVIEW[2])
    if pins is None:
        raise RuntimeError("Play executable and map not reviewed")
    files = {HOST: (build / "r1_ce_play.exe", pins[0]), "play.map": (build / "play.map", pins[1])}
    if menu:
        files[EBOOT] = capture.PORT / EBOOT, pins[2]
    files.update({name: item for name, item in capture.INPUTS.items()
                  if name == ELF or ((direct or not menu) and name == HAND) or name.endswith(".dll")})
    for source, pin in files.values():
        if not source.is_file() or capture.digest(source).upper() != pin:
            raise RuntimeError(f"Changed play input: {source}")
    level = "level40" if training else "level20"
    if not (capture.VFS / r"PS3_GAME\USRDIR\packed\levels" / level).is_dir():
        raise RuntimeError(f"Missing {level}")
    capture.verify_saves(capture.ORIGINAL)
    return files


def stage_files(files, stage=None):
    stage = stage or STAGE
    check_path(stage.parent)
    if not stage.exists():
        stage.mkdir()
        for folder in ("build_game", "game", "logs", "cache"):
            (stage / folder).mkdir()
        for name, (source, _) in files.items():
            shutil.copyfile(source, stage / name)
        shutil.copytree(capture.ORIGINAL, stage / "saves")
        capture.verify_saves(stage / "saves")
    check_path(stage)
    for path in stage.rglob("*"):
        check_path(path)
    for folder in ("saves", "logs", "cache"):
        if not (stage / folder).is_dir():
            raise RuntimeError(f"Missing private {folder}")
    for name, (_, pin) in files.items():
        if name == HAND and EBOOT in files and not (stage / HAND).exists():
            with (stage / HAND).open("xb") as stream:
                stream.write(files[HAND][0].read_bytes())
        if capture.digest(stage / name).upper() != pin:
            raise RuntimeError(f"Changed staged input: {name}")
    for path in (r"build\ResistanceFoM.exe", r"build_game\ResistanceFoM.exe",
                 r"build_game\ResistanceFoMGame.exe", r"logs\aimtest.now"):
        if (stage / path).exists():
            raise RuntimeError(f"Unexpected play file: {path}")
    seed = capture.ROOT / "phase-b-york-independent" / "vk_pipelines.bin"
    pipelines = stage / "cache" / "vk_pipelines.bin"
    if seed.is_file() and not pipelines.exists():
        data = seed.read_bytes()
        if hashlib.sha256(data).hexdigest() != YORK_SEED_SHA256:
            raise RuntimeError("Changed York pipeline seed")
        with pipelines.open("xb") as stream:
            stream.write(data)
    # RFOM_LUT reads luts\<name>.cube from the working directory (the stage); a staged one is kept.
    luts = Path(__file__).resolve().parents[3] / "luts"
    for cube in sorted(luts.glob("*.cube")) if luts.is_dir() else ():
        (stage / "luts").mkdir(exist_ok=True)
        if not (stage / "luts" / cube.name).exists():
            with (stage / "luts" / cube.name).open("xb") as stream:
                stream.write(cube.read_bytes())
    if EBOOT in files and HAND not in files:
        (stage / "hdd1").mkdir(exist_ok=True)
        return
    if EBOOT not in files:
        hand = bytearray((stage / HAND).read_bytes())
        if len(hand) < 0x15:
            raise RuntimeError("Truncated level handoff")
        hand[0x10:0x15] = bytes([0]) + (20).to_bytes(4, "big")
        (stage / r"logs\play.bin").write_bytes(hand)
    # Direct boot skips the frontend that normally populates the HDD1 handoff.
    profile = stage / r"saves\dev_hdd0\home\00000001\savedata\BCUS98107_PROFILE\PROFILE.SAV"
    cache = stage / r"hdd1\cache\BCUS98107"
    cache.mkdir(parents=True, exist_ok=True)
    handoff = cache / "PROFILE.SAV"
    if profile.is_file():
        shutil.copyfile(profile, handoff)
    else:
        handoff.unlink(missing_ok=True)


def window_size(value):
    match = re.fullmatch(r"([0-9]{3,5})[xX]([0-9]{3,5})", value)
    if match:
        width, height = map(int, match.groups())
        if 320 <= width <= 16384 and 240 <= height <= 16384:
            return f"{width}x{height}"
    raise argparse.ArgumentTypeError("Expected WIDTHxHEIGHT between 320x240 and 16384x16384")


def environment(soft_shadows=False, window="1920x1080", *, stage=None, menu=False):
    stage = stage or STAGE
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(
        ("PS3", "RFOM_", "RSX_", "PORT_", "CHILD_", "PAD_", "YDKJ_", "R1_", "FREEZE_",
         "SPU_", "SPURS_", "GCM_", "PPU_"))}
    env.update(PS3_MUTE="1", PORT_VOLUME="0", PS3_VFS_ROOT=str(capture.VFS), RFOM_SAVE_DIR=str(stage / "saves"),
               PS3_GAMEDATA_ROOT=str(stage / "saves"), PS3_HDD1_ROOT=str(stage / "hdd1"),
               PS3RECOMP_VULKAN_HEADLESS="0", RSX_DISPLAY="windowed", RSX_BACKEND="vulkan",
               RSX_WINDOW=window_size(window), RSX_SCALE="1.5", RSX_SHADOW_SCALE="0",
               RSX_SHADOW_PCF="3" if soft_shadows else "1",
               RSX_FP_ROUND_HALF="1", PS3RECOMP_VK_CACHE_DIR=str(stage / "cache"),
               PS3RECOMP_SPIRV_CACHE=str(stage / "cache"), PS3RECOMP_GUEST_DIR=str(stage / "cache"),
               RSX_ASYNC_SHADERS="1", RSX_ASYNC_OPAQUE_WAIT="1", RFOM_FPS="60",
               RFOM_DISCORD="0", RFOM_BENCH_KEY="off", SCREEN_AS_TEX="0", RSX_ACCUM_FRAME="1",
               SPURS_PM_YIELD="0", SPU_JOB_INTERP="0", RSX_MIDFLUSH="1")
    if menu:
        env.update(RSX_CLAIM_FOREGROUND="0", RSX_FOCUS_PAUSE="0",
                   RFOM_SKIP_INTRO="1" if os.environ.get("RFOM_SKIP_INTRO") == "1" else "0")
    else:
        env.update(PS3_BOOT_PATH="/dev_bdvd/PS3_GAME/USRDIR/game.self",
                   PS3_EXITSPAWN_DATA=str(stage / r"logs\play.bin"))
    for key in ("R1_CHIMERA_QUICK_RUNS", "R1_CHIMERA_INDEX_PACKETS", "PS3RECOMP_PSO_WAIT",
                "RFOM_LIMITER_DEADLINE", "RFOM_WAITFLIP_FREE", "RFOM_AI_RATE30"):
        value = os.environ.get(key)
        if value in ("0", "1"):
            env[key] = value
    for key in ("RFOM_ASPECT", "RFOM_MENU_ASPECT", "RFOM_PAUSE_PRESS_ASPECT",
                "RSX_AUGER_FX", "RSX_RT_COLOUR", "RSX_HD_UI_CACHE_MB"):
        if os.environ.get(key):
            env[key] = os.environ[key]
    # V20 window (OLD v133/v200): borderless|fullscreen|1 start borderless (test runs stay windowed),
    # monitor, resize frame, Alt+Enter and window_pos.txt switches
    display = os.environ.get("RSX_DISPLAY", "")
    if not menu and (display.lower() in ("borderless", "fullscreen") or display == "1"):
        env["RSX_DISPLAY"] = "borderless"
    for key, pattern in (("RSX_MONITOR", r"[0-9]{1,2}"), ("RSX_RESIZABLE", r"[01]"),
                         ("RSX_ALT_ENTER", r"[01]"), ("RSX_WINDOW_REMEMBER", r"[01]")):
        value = os.environ.get(key, "")
        if re.fullmatch(pattern, value):
            env[key] = value
    # present grade (r1_pc_grade.h): start-up sharpen / gamma / LUT (no settings.bat here) and the pass off switches
    for key, pattern in (("PS3_DISPLAY_GAMMA", r"[0-9]{1,2}(\.[0-9]{1,4})?"), ("RFOM_LUT_MIX", r"[0-9]{1,3}"),
                         ("RFOM_LUT", r"[A-Za-z0-9_-]{1,64}(\.cube)?"),
                         ("RSX_SHARPEN", r"[0-9](\.[0-9]{1,4})?"), ("RFOM_SHARPEN_PASS", r"[01]"),
                         ("RFOM_GAMMA_PASS", r"[01]"), ("RFOM_CVD_PASS", r"[01]"),
                         # V17 guest mip chain (0 = level 0 only), V12 texture LOD bias (OLD RSX_LOD_BIAS rules)
                         ("RSX_TEX_MIPS", r"[0-9]{1,2}"), ("RSX_LOD_BIAS", r"-?[0-9](\.[0-9]{1,4})?|auto"),
                         ("PORT_UPSCALE_LOD_BIAS", r"off|auto|nv|auto-1|output|output-1|-?[0-9](\.[0-9]{1,4})?"),
                         # C8 fixed-refresh pacing (r1_display_sync.h; default auto)
                         ("RFOM_DISPLAY_SYNC", r"(?i)auto|vrr|g-?sync|freesync|fixed|vsync|on|off|0|1"), ("PORT_DISPLAY_SYNC", r"(?i)auto|vrr|g-?sync|freesync|fixed|vsync|on|off|0|1"),
                         ("PORT_PACING_ADAPT", r"(?i)0|1|on|off|no|yes|true|false"), ("PORT_PACING_REFRESH_TOL", r"[01]"),
                         # P1 shader precompile before play (r1_pso_preload.h; default on)
                         ("PORT_SHADER_PRELOAD", r"(?i)0|1|on|off|no|yes|true|false"),
                         ("RSX_PSO_PRECOMPILE", r"(?i)[0-9]{1,3}|on|off|no|yes|true|false"),
                         ("RSX_PSO_PRECOMPILE_THREADS", r"[0-9]{1,3}"),
                         ("PORT_SHADER_PRELOAD_BUDGET", r"[0-9]{1,6}"), ("RSX_PSO_PRECOMPILE_BUDGET", r"[0-9]{1,6}"),
                         # D2 frame-time readout (r1_frametime.h): title stats on, "[present]" lines and the csv opt-in
                         ("RSX_TITLE_STATS", r"[01]"), ("RSX_FRAMETIME_CSV", r"[01]"), ("RSX_STATS_SKIP_PAUSE", r"[01]"),
                         ("PORT_STATS_LOG", r"[01]"), ("PORT_DIAG", r"[01]")):
        value = os.environ.get(key, "")
        if re.fullmatch(pattern, value):
            env[key] = value
    for key, folder in (("RSX_HD_UI", r"mods\hd_ui"), ("RSX_TEXTURES_HD", r"textures_hd\world"),
                        ("RSX_TEXPACK", r"mods\textures"), ("RSX_TEXDUMP", "texdump")):   # V15 (OLD rsx_texpack.inc)
        value = os.environ.get(key, "")
        if value.lower() not in ("", "0", "off"):
            path = Path(folder) if value.lower() in ("1", "on") else Path(value)
            env[key] = str(capture.VFS.parent / path)
    res = os.environ.get("RSX_RES_SCALE")   # V5: OLD internal resolution (atof, not >= 1 -> 1, max 4)
    if res is not None:
        number = _c_number(res)
        number = number if number is not None and number >= 1.0 else 1.0
        env["RSX_SCALE"] = f"{min(4.0, number):g}"
    scale = os.environ.get("RFOM_SHADOW_SCALE")
    if scale:
        try:
            value = min(float(env["RSX_SCALE"]), max(1.0, float(scale)))
        except ValueError:
            value = 1.0
        env["RSX_SHADOW_SCALE"] = f"{value:g}"
    # OLD HDR rules (rsx_d3d12_backend.c hdr_env / hdr_envf): RFOM_x, else PORT_x; numbers may use a decimal comma
    hdr = {suffix: os.environ.get("RFOM_" + suffix) or os.environ.get("PORT_" + suffix)
           for suffix in ("HDR", "HDR_PAPER", "HDR_PEAK", "HDR_SAT")}
    if hdr["HDR"] and hdr["HDR"].lower() in ("1", "2", "on", "auto", "hdr10", "scrgb"):
        env["RSX_HDR"] = "1"
    paper, peak, sat = (_old_hdr_number(hdr[k]) for k in ("HDR_PAPER", "HDR_PEAK", "HDR_SAT"))
    if paper is not None and paper > 0:
        env["RSX_HDR_WHITE"] = f"{min(500.0, max(80.0, paper)):g}"
    if peak is not None and 0 < peak < math.inf:
        env["RSX_HDR_PEAK"] = f"{peak:g}"
    if hdr["HDR_SAT"]:
        env["RFOM_HDR_SAT"] = f"{min(2.0, sat):g}" if sat is not None else "1"
    return env


def _c_number(value):
    """C strtod/atof (UCRT) of the leading number; None when there is none."""
    match = re.match(r"\s*([+-]?)(?:(0[xX](?:[0-9a-fA-F]+\.?[0-9a-fA-F]*|\.[0-9a-fA-F]+)(?:[pP][+-]?[0-9]+)?)"
                     r"|(inf(?:inity)?|nan(?:\([0-9A-Za-z_]*\))?|(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][+-]?[0-9]+)?))",
                     value, re.IGNORECASE)
    if not match:
        return None
    sign = -1.0 if match.group(1) == "-" else 1.0
    if match.group(2):
        text = match.group(2)
        return sign * float.fromhex(text if re.search(r"[pP]", text) else text + "p0")
    return sign * float(re.sub(r"\(.*", "", match.group(3)))


def _old_hdr_number(value):
    """OLD hdr_envf: strtod of the leading number (',' read as '.'); None when unset, not a number or below 0."""
    if not value:
        return None
    number = _c_number(value[:31].replace(",", "."))
    return number if number is not None and number >= 0 else None


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--play", action="store_true")
    mode.add_argument("--prepare", action="store_true")
    boot = parser.add_mutually_exclusive_group()
    boot.add_argument("--menu", action="store_true", help="Use the dual-image CE host")
    boot.add_argument("--york", action="store_true", help="Direct York on the movie-enabled CE host")
    parser.add_argument("--sound", action="store_true", help="Enable audio for interactive --menu or --york only")
    parser.add_argument("--soft-shadows", action="store_true")
    parser.add_argument("--window", type=window_size, default="1920x1080")
    args = parser.parse_args(argv)
    dual = args.menu or args.york
    if args.sound and not (args.play and dual):
        parser.error("--sound requires --play and --menu or --york")
    if not (args.play or args.prepare):
        inputs(dual, args.york)
        print("Play inputs verified. No launch.")
        return
    stage = capture.ROOT / "phase-b-session" / "user-play-11-phase-a-spu" if dual else STAGE
    with capture.exclusive_slot():
        files = inputs(dual, args.york)
        try:
            stage_files(files, stage)
            if args.prepare:
                print(f"{'Menu' if args.menu else 'York'} staged at {stage}. No launch.")
                return
            env = environment(args.soft_shadows, args.window, stage=stage, menu=dual)
            if args.sound:
                del env["PS3_MUTE"], env["PORT_VOLUME"]
                env["R1_CE_INTERACTIVE_AUDIO"] = "1"
            target = "--menu" if args.menu else "--york" if args.york else stage / ELF
            with (stage / r"logs\play.log").open("wb") as log:
                subprocess.run([stage / HOST, target], cwd=stage, env=env,
                               stdout=log, stderr=subprocess.STDOUT, check=True)
        finally:
            capture.verify_saves(capture.ORIGINAL)


if __name__ == "__main__":
    main()
