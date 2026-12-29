"""Private York fast boot. Only --play starts the window; default is read-only."""
import argparse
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
HAND = r"logs\exitspawn_data.bin"
REVIEW = ("7E145385E12CFD87F68FACA887F3F4CEF274CA22E3F84DFD5A05FA6F6D235ABC",
          "C78C277D94034C2751D5CFBCA2AF66F875C79B7BA468C068BC6E660001AD6E8D")


def check_path(path):
    if path.resolve() != path or path.lstat().st_file_attributes & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise RuntimeError(f"Redirected path: {path}")
    if path.is_file() and path.stat().st_nlink != 1:
        raise RuntimeError(f"Shared file: {path}")


def inputs():
    if REVIEW is None:
        raise RuntimeError("Play executable and map not reviewed")
    files = {HOST: (BUILD / "r1_ce_play.exe", REVIEW[0]), "play.map": (BUILD / "play.map", REVIEW[1])}
    files.update({name: item for name, item in capture.INPUTS.items()
                  if name in (ELF, HAND) or name.endswith(".dll")})
    for source, pin in files.values():
        if not source.is_file() or capture.digest(source).upper() != pin:
            raise RuntimeError(f"Changed play input: {source}")
    if not (capture.VFS / r"PS3_GAME\USRDIR\packed\levels\level20").is_dir():
        raise RuntimeError("Missing York level20")
    capture.verify_saves(capture.ORIGINAL)
    return files


def stage_files(files):
    check_path(STAGE.parent)
    if not STAGE.exists():
        STAGE.mkdir()
        for folder in ("build_game", "game", "logs", "cache"):
            (STAGE / folder).mkdir()
        for name, (source, _) in files.items():
            shutil.copyfile(source, STAGE / name)
        shutil.copytree(capture.ORIGINAL, STAGE / "saves")
        capture.verify_saves(STAGE / "saves")
    check_path(STAGE)
    for path in STAGE.rglob("*"):
        check_path(path)
    for folder in ("saves", "logs", "cache"):
        if not (STAGE / folder).is_dir():
            raise RuntimeError(f"Missing private {folder}")
    for name, (_, pin) in files.items():
        if capture.digest(STAGE / name).upper() != pin:
            raise RuntimeError(f"Changed staged input: {name}")
    for path in (r"build\ResistanceFoM.exe", r"build_game\ResistanceFoM.exe",
                 r"build_game\ResistanceFoMGame.exe", r"logs\aimtest.now"):
        if (STAGE / path).exists():
            raise RuntimeError(f"Unexpected play file: {path}")
    hand = bytearray((STAGE / HAND).read_bytes())
    if len(hand) < 0x15:
        raise RuntimeError("Truncated level handoff")
    # Clear Continue and select York without overriding the guest checkpoint.
    hand[0x10:0x15] = bytes([0]) + (20).to_bytes(4, "big")
    (STAGE / r"logs\play.bin").write_bytes(hand)
    # Direct boot skips the frontend that normally populates the HDD1 handoff.
    profile = STAGE / r"saves\dev_hdd0\home\00000001\savedata\BCUS98107_PROFILE\PROFILE.SAV"
    cache = STAGE / r"hdd1\cache\BCUS98107"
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


def environment(soft_shadows=False, window="1920x1080"):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(
        ("PS3", "RFOM_", "RSX_", "PORT_", "CHILD_", "PAD_", "YDKJ_", "R1_", "FREEZE_",
         "SPU_", "SPURS_", "GCM_", "PPU_"))}
    env.update(PS3_MUTE="1", PORT_VOLUME="0", PS3_VFS_ROOT=str(capture.VFS), RFOM_SAVE_DIR=str(STAGE / "saves"),
               PS3_GAMEDATA_ROOT=str(STAGE / "saves"), PS3_HDD1_ROOT=str(STAGE / "hdd1"),
               PS3_BOOT_PATH="/dev_bdvd/PS3_GAME/USRDIR/game.self",
               PS3_EXITSPAWN_DATA=str(STAGE / r"logs\play.bin"), PS3_ARGV="-nomovies",
               PS3RECOMP_VULKAN_HEADLESS="0", RSX_DISPLAY="windowed", RSX_BACKEND="vulkan",
               RSX_WINDOW=window_size(window), RSX_SCALE="1.5", RSX_SHADOW_SCALE="0",
               RSX_SHADOW_PCF="3" if soft_shadows else "1",
               RSX_FP_ROUND_HALF="1", PS3RECOMP_VK_CACHE_DIR=str(STAGE / "cache"),
               PS3RECOMP_SPIRV_CACHE=str(STAGE / "cache"), PS3RECOMP_GUEST_DIR=str(STAGE / "cache"),
               RSX_ASYNC_SHADERS="1", RSX_ASYNC_OPAQUE_WAIT="1", RFOM_FPS="60",
               RFOM_DISCORD="0", RFOM_BENCH_KEY="off", SCREEN_AS_TEX="0", RSX_ACCUM_FRAME="1",
               SPURS_PM_YIELD="0", SPU_JOB_INTERP="0", RSX_MIDFLUSH="1")
    for key in ("RFOM_LIMITER_DEADLINE", "RFOM_WAITFLIP_FREE", "RFOM_AI_RATE30"):
        value = os.environ.get(key)
        if value in ("0", "1"):
            env[key] = value
    for key in ("RFOM_ASPECT", "RFOM_MENU_ASPECT", "RFOM_PAUSE_PRESS_ASPECT",
                "RSX_AUGER_FX", "RSX_RT_COLOUR", "RSX_HD_UI_CACHE_MB"):
        if os.environ.get(key):
            env[key] = os.environ[key]
    for key, folder in (("RSX_HD_UI", r"mods\hd_ui"), ("RSX_TEXTURES_HD", r"textures_hd\world")):
        value = os.environ.get(key, "")
        if value.lower() not in ("", "0", "off"):
            path = Path(folder) if value.lower() in ("1", "on") else Path(value)
            env[key] = str(capture.VFS.parent / path)
    scale = os.environ.get("RFOM_SHADOW_SCALE")
    if scale:
        try:
            value = min(float(env["RSX_SCALE"]), max(1.0, float(scale)))
        except ValueError:
            value = 1.0
        env["RSX_SHADOW_SCALE"] = f"{value:g}"
    for suffix, key in (("HDR", "RSX_HDR"), ("HDR_PAPER", "RSX_HDR_WHITE"), ("HDR_PEAK", "RSX_HDR_PEAK")):
        value = os.environ.get("RFOM_" + suffix) or os.environ.get("PORT_" + suffix)
        if suffix == "HDR":
            if value and value.lower() in ("1", "auto", "hdr10", "scrgb"):
                env[key] = "1"
        elif value and re.fullmatch(r"[0-9]{1,5}", value) and 0 < int(value) <= 10000:
            env[key] = value
    return env


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--play", action="store_true")
    mode.add_argument("--prepare", action="store_true")
    parser.add_argument("--soft-shadows", action="store_true")
    parser.add_argument("--window", type=window_size, default="1920x1080")
    args = parser.parse_args(argv)
    if not (args.play or args.prepare):
        inputs()
        print("Play inputs verified. No launch.")
        return
    with capture.exclusive_slot():
        files = inputs()
        try:
            stage_files(files)
            if args.prepare:
                print(f"York staged at {STAGE}. No launch.")
                return
            with (STAGE / r"logs\play.log").open("wb") as log:
                subprocess.run([STAGE / HOST, STAGE / ELF], cwd=STAGE, env=environment(args.soft_shadows, args.window),
                               stdout=log, stderr=subprocess.STDOUT, check=True)
        finally:
            capture.verify_saves(capture.ORIGINAL)


if __name__ == "__main__":
    main()
