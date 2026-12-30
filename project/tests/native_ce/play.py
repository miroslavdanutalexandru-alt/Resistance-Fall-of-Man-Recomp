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
from settings_keys import KEYS as SETTINGS_KEYS


BUILD = capture.ROOT / "play-host-11"
STAGE = capture.ROOT / "user-play-11"
HOST = r"build_game\r1_ce_play.exe"
ELF = r"game\game.elf"
EBOOT = r"game\EBOOT.elf"
MENU_REVIEW = ("50BB53240F3470481037A9A03E608A6082DF1BA9B7F8E03B614C937CE25C99F8",
               "A9365CFFEC2CE579789327C361A895C1B8AFF84CFBCD76B3ABFF6DE72B739A17",
               "59F560D221ACB946F325627317E983D8B81A0DB721A9B25280D8FBD277776177")
HAND = r"logs\exitspawn_data.bin"
# V1: FSR 3.1's Vulkan backend beside the exe (r1_fsr_vk.inc r1f_load; tools\ffx_vk\PROVENANCE.txt)
FFX_VK = r"build_game\amd_fidelityfx_vk.dll"
FFX_VK_SOURCE = capture.PORT / r"tools\ffx_vk\amd_fidelityfx_vk.dll"
FFX_VK_SHA256 = "A1624CC4238FEF046F30C4D80CE3F47BE63FC5F5373F49E3EE9EDB9960F54C78"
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
    files[FFX_VK] = FFX_VK_SOURCE, FFX_VK_SHA256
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
    if FFX_VK in files and not (stage / FFX_VK).exists():   # a stage made before V1
        with (stage / FFX_VK).open("xb") as stream:
            stream.write(files[FFX_VK][0].read_bytes())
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


# S1: OLD run.bat calls settings.bat (Launcher.exe) after its own defaults. Keys the stage owns or CE does not
# have yet stay out (game files, saves, online, V1 upscaler: RSX_FSR maps to FSR below, RSX_UPSCALE <1 not on CE);
# R1_* is the CE switch namespace.
SETTINGS_EXCLUDE = frozenset({"PORT_GAMEFILES", "RFOM_SAVE_DIR", "PSNR_SERVER", "PS3_NP_ONLINE_ID", "PS3_NET_ONLINE",
                              "PS3_NET_TRACE", "RSX_FSR", "RSX_UPSCALE"})
# CE's upscaler switches (rsx_dlss.cpp cfg_load); play.py sets them from OLD's RSX_FSR / RSX_FSR_SHARP
UPSCALER_KEYS = ("UPSCALER", "DLSS", "DLSS_MODE", "FSR", "FSR_MODE", "FSR_SHARPNESS")
SETTINGS_OVER = frozenset({"RFOM_FPS"})   # base keys settings.bat overrides (OLD CHILD_RFOM_FPS)
# CE reads RSX_VSYNC as on/off (OLD: swap interval 1-3) and RSX_ANISO 0 as unset (OLD 0 = trilinear = CE 1)
SETTINGS_MAP = {"RSX_VSYNC": {"2": "1", "3": "1"}, "RSX_ANISO": {"0": "1"}}


class _Reads(dict):
    """The settings source; remembers which keys the special handlers below read."""
    def __init__(self, *args):
        super().__init__(*args)
        self.read = set()

    def get(self, key, default=None):
        self.read.add(key)
        return super().get(key, default)


def _setting_kind(key):
    return SETTINGS_KEYS.get(key) or SETTINGS_KEYS.get("CHILD_" + key)


def _setting_ok(key, value):
    kind = _setting_kind(key)
    if key in SETTINGS_EXCLUDE or key.startswith("R1_") or kind is None:
        return False
    if kind == "int":
        return re.fullmatch(r"-?[0-9]{1,4}", value) is not None
    return not isinstance(kind, str) and value in kind


def old_settings(root=None):
    """settings.bat as OLD run.bat applies it: set "KEY=value" lines in order ("KEY=" unsets), CHILD_KEY -> KEY in the
    game (stubs.cpp), the Saved Games copy when the folder has none (run.bat robocopy, not with portable.txt).
    Only keys Launcher.exe writes; values with % or ! (batch expansion) are dropped. R1_CE_SETTINGS_BAT=0: none."""
    if os.environ.get("R1_CE_SETTINGS_BAT") == "0":
        return {}
    root = Path(root) if root else capture.VFS.parent
    path = root / "settings.bat"
    if not path.is_file() and not (root / "portable.txt").exists():
        path = Path(os.environ.get("USERPROFILE", "")) / r"Saved Games\Resistance Fall of Man\config\settings.bat"
    if not path.is_file():
        return {}
    values, ignored = {}, []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        match = re.fullmatch(r'\s*set\s+"([A-Za-z0-9_]+)=([^"]*)"\s*', line, re.IGNORECASE)
        if not match:
            continue
        key, value = match.group(1).upper(), match.group(2)
        if key not in SETTINGS_KEYS or re.search(r"[%!]", value):
            ignored.append(key)
            continue
        key = key[6:] if key.startswith("CHILD_") else key
        if value:
            values[key] = value
        else:
            values.pop(key, None)
    print(f"[settings] {len(values)} keys from {path}" + (f" (ignored: {' '.join(ignored)})" if ignored else ""))
    return values


def environment(soft_shadows=False, window=None, *, stage=None, menu=False, settings=None):
    """settings: OLD settings.bat values (old_settings(); S1), under the ambient environment like OLD user.bat."""
    stage = stage or STAGE
    src = _Reads({**(settings or {}), **os.environ})
    if window is None:
        try:
            window = window_size((settings or {}).get("RSX_WINDOW") or "1920x1080")
        except argparse.ArgumentTypeError:
            window = "1920x1080"
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(
        ("PS3", "RFOM_", "RSX_", "PORT_", "CHILD_", "PAD_", "YDKJ_", "R1_", "FREEZE_",
         "SPU_", "SPURS_", "GCM_", "PPU_")) and k.upper() not in UPSCALER_KEYS}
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
                   RFOM_SKIP_INTRO="1" if src.get("RFOM_SKIP_INTRO") == "1" else "0")
    else:
        env.update(PS3_BOOT_PATH="/dev_bdvd/PS3_GAME/USRDIR/game.self",
                   PS3_EXITSPAWN_DATA=str(stage / r"logs\play.bin"))
    for key in ("R1_CHIMERA_QUICK_RUNS", "R1_CHIMERA_INDEX_PACKETS", "PS3RECOMP_PSO_WAIT",
                "RFOM_LIMITER_DEADLINE", "RFOM_WAITFLIP_FREE", "RFOM_AI_RATE30"):
        value = src.get(key)
        if value in ("0", "1"):
            env[key] = value
    for key in ("RFOM_ASPECT", "RFOM_MENU_ASPECT", "RFOM_PAUSE_PRESS_ASPECT",
                "RSX_AUGER_FX", "RSX_RT_COLOUR", "RSX_HD_UI_CACHE_MB"):
        if src.get(key):
            env[key] = src[key]
    # V20 window (OLD v133/v200): borderless|fullscreen|1 start borderless (test runs stay windowed),
    # monitor, resize frame, Alt+Enter and window_pos.txt switches
    display = src.get("RSX_DISPLAY", "")
    if not menu and (display.lower() in ("borderless", "fullscreen") or display == "1"):
        env["RSX_DISPLAY"] = "borderless"
    for key, pattern in (("RSX_MONITOR", r"[0-9]{1,2}"), ("RSX_RESIZABLE", r"[01]"),
                         ("RSX_ALT_ENTER", r"[01]"), ("RSX_WINDOW_REMEMBER", r"[01]")):
        value = src.get(key, "")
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
                         ("PORT_STATS_LOG", r"[01]"), ("PORT_DIAG", r"[01]"),
                         # V14 motion blur (OLD fsr_mblur, 0..100, with FSR) and the V1 merge's alpha switch
                         ("PORT_MBLUR", r"[0-9]{1,3}"), ("RFOM_FSR_ALPHA", r"[01]")):
        value = src.get(key, "")
        if re.fullmatch(pattern, value):
            env[key] = value
    for key, folder in (("RSX_HD_UI", r"mods\hd_ui"), ("RSX_TEXTURES_HD", r"textures_hd\world"),
                        ("RSX_TEXPACK", r"mods\textures"), ("RSX_TEXDUMP", "texdump")):   # V15 (OLD rsx_texpack.inc)
        value = src.get(key, "")
        if value.lower() not in ("", "0", "off"):
            path = Path(folder) if value.lower() in ("1", "on") else Path(value)
            env[key] = str(capture.VFS.parent / path)
    # V1 anti-aliasing (OLD rsx_fsr.inc; Launcher/autoconfig default 1): 0 off, 1 FSR 3.1 native AA; 2 DLAA / 3 XeSS
    # are not on CE's Vulkan engine yet and take OLD's fallback, FSR 3.1. RSX_FSR_SHARP: RCAS (OLD atof, default 0.25).
    aa = src.get("RSX_FSR") or "1"   # OLD atoi, < 1 = off
    aa = re.match(r"[ \t\n\v\f\r]*([+-]?[0-9]+)", aa)
    if not aa or int(aa.group(1)) <= 0:
        env["FSR"] = "0"
    else:
        env["FSR"] = "1"   # FSR_MODE unset = native
        sharp = src.get("RSX_FSR_SHARP")
        sharp = (_c_number(sharp) or 0.0) if sharp else 0.25   # OLD atof (no number = 0), clamped 0..1
        env["FSR_SHARPNESS"] = f"{min(1.0, max(0.0, sharp)):g}"   # max(0.0, nan) = 0.0 like OLD's nan > 0 test
    res = src.get("RSX_RES_SCALE")   # V5: OLD internal resolution (atof, not >= 1 -> 1, max 4)
    if res is not None:
        number = _c_number(res)
        number = number if number is not None and number >= 1.0 else 1.0
        env["RSX_SCALE"] = f"{min(4.0, number):g}"
    # V11: OLD aux_scale (rsx_d3d12_backend.c): RFOM_SHADOW_SCALE (atof) or min(RSX_RES_SCALE, 2), not >= 1 -> 1,
    # at most the OLD scale; taken before the upscale fit (OLD draws the light-space maps at it whatever the share).
    scale = src.get("RFOM_SHADOW_SCALE")
    if scale or res is not None:
        old = float(env["RSX_SCALE"])
        value = (_c_number(scale) or 0.0) if scale else min(old, 2.0)
        value = value if value >= 1.0 else 1.0
        env["RSX_SHADOW_SCALE"] = f"{min(value, old):g}"
    # OLD RSX_UPSCALE (rsx_fsr.inc up_cfg: atof, not in (0, 1] -> 1, min 0.33; only with an upscaler) draws the scene
    # at RSX_RES_SCALE x share and upscales it to RSX_RES_SCALE. V1 phase 6a: CE upscales in fixed steps (FSR_MODE
    # quality 1/1.5, balanced 1/1.7, performance 1/2), so the share takes the smallest step at or above it and the rest
    # (share / step) is folded into RSX_SCALE: OLD's scene resolution and GPU cost, at OLD's output size when the share
    # is a step (settings.bat 3 / 0.5 = performance at 3x). R1_CE_FSR_UPSCALE=0: no CE upscaling, the whole share
    # folded into RSX_SCALE (native AA, 1080p-sharp at 3 / 0.5); R1_CE_UPSCALE_FIT=0 keeps the output scale, native.
    share = src.get("RSX_UPSCALE")
    share = _c_number(share) if share else None
    if share is not None and 0.0 < share < 1.0 and env["FSR"] == "1" and src.get("R1_CE_UPSCALE_FIT") != "0":
        share = max(0.33, share)
        step, mode = 1.0, None
        if src.get("R1_CE_FSR_UPSCALE") != "0":
            for ratio, name in ((1.0 / 1.5, "quality"), (1.0 / 1.7, "balanced"), (0.5, "performance")):
                if ratio + 0.005 >= share:
                    step, mode = ratio, name
            if mode is None and share < 0.5:
                step, mode = 0.5, "performance"
        if mode:
            env["FSR_MODE"] = mode
        env["RSX_SCALE"] = f"{max(1.0, float(env['RSX_SCALE']) * min(1.0, share / step)):g}"
    # OLD audio buffer (cellAudio.c audio_buffer_ms: atoi, clamped 20..500); CE reads it as AUDIO_BUF_MS.
    # Unset keeps CE's own default, which belongs to CE's WASAPI path rather than OLD's SoundTouch stage.
    buf = src.get("PORT_AUDIO_BUFFER_MS")
    if buf:
        ms = re.match(r"[ \t\n\v\f\r]*([+-]?[0-9]+)", buf)
        env["AUDIO_BUF_MS"] = str(min(500, max(20, int(ms.group(1)) if ms else 0)))
    # OLD HDR rules (rsx_d3d12_backend.c hdr_env / hdr_envf): RFOM_x, else PORT_x; numbers may use a decimal comma
    hdr = {suffix: src.get("RFOM_" + suffix) or src.get("PORT_" + suffix)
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
    for key in settings or ():   # S1: the rest of settings.bat, where CE reads the key as OLD did
        value = SETTINGS_MAP.get(key, {}).get(src[key], src[key])
        if key not in src.read and (key not in env or key in SETTINGS_OVER) and _setting_ok(key, src[key]):
            env[key] = value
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
    parser.add_argument("--window", type=window_size, help="Default: settings.bat RSX_WINDOW, else 1920x1080")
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
            settings = old_settings()
            env = environment(args.soft_shadows, args.window, stage=stage, menu=dual, settings=settings)
            if args.sound:
                del env["PS3_MUTE"], env["PORT_VOLUME"]
                if settings.get("PORT_VOLUME") and _setting_ok("PORT_VOLUME", settings["PORT_VOLUME"]):
                    env["PORT_VOLUME"] = settings["PORT_VOLUME"]
                env["R1_CE_INTERACTIVE_AUDIO"] = "1"
            target = "--menu" if args.menu else "--york" if args.york else stage / ELF
            with (stage / r"logs\play.log").open("wb") as log:
                subprocess.run([stage / HOST, target], cwd=stage, env=env,
                               stdout=log, stderr=subprocess.STDOUT, check=True)
        finally:
            capture.verify_saves(capture.ORIGINAL)


if __name__ == "__main__":
    main()
