"""Offline by default. Only the slot coordinator may supply --capture with reviewed SHA256s."""
import argparse
import ctypes
from ctypes import wintypes
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import shutil
import struct
import tempfile
import desktop


PORT = Path(__file__).resolve().parents[3]
ROOT = Path(r"D:\Games\tmp\r1-scan-cf22")
BUILD = ROOT / "title-native"
ORIGINAL = Path.home() / "Saved Games" / "Resistance Fall of Man"
VFS = Path(r"D:\Games\ResistancePort\gamefiles")
SLOT = r"Global\ResistanceGameSlot"
SAVE_HASH = "2dc5c2c6893675a48aa94ab8e04822fd4d2a33f13c2ab7373b56ae2a88ba5471"
INPUTS = {
    r"build_game\ResistanceFoMGame.exe": (BUILD / "r1_native_ce_game.exe", "C972B9DBBF9197B8F4CF96FCCE65E2E6AAE4C0122FF1A96AE8907DAD5FC03B3E"),
    "game.map": (BUILD / "game.map", "9391DC53190E0495FD8BFA7FBFD195F642E30482C486BEC07D3E641B12D76264"),
    r"game\game.elf": (PORT / r"game\game.elf", "2E007861B0C515AB4212D031E8533114FC75EE221FFBD840D0E9FF168DD3BD37"),
    r"tools\bench_level.ps1": (PORT / r"tools\bench_level.ps1", "E1ED30CBD31FCDDE415602A8C6A35F8756AB85977204D42DCB71D85E84334584"),
    r"logs\exitspawn_data.bin": (PORT / r"logs\exitspawn_data.bin", "900A8B311C789E9D0E4C6A94A782EEF388E1F8B108410DE669E0C13E0FC4B125"),
    r"build_game\avcodec-61.dll": (PORT / r"build_game\avcodec-61.dll", "30EC40E6210E592D02E626589A9997E3F793E83DAC078AAA3ED410FCBDB20723"),
    r"build_game\avutil-59.dll": (PORT / r"build_game\avutil-59.dll", "99CB38DCB14027A74651EAE812D9DD992EC4D0E66D19C2FC55C24AF6C66E9A54"),
    r"build_game\swresample-5.dll": (PORT / r"build_game\swresample-5.dll", "3906FAC6B66139BD1A526F83CFCFD81CDB047A0EA9FC97B5761B7E7BF2722EB0"),
}


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def verify_saves(root):
    entries = []
    for path in [root, *sorted(root.rglob("*"))]:
        if path.is_symlink() or path.is_junction():
            raise RuntimeError(f"Linked save path: {path}")
        if path.is_file():
            entries.append(f"{path.relative_to(root)}:{digest(path)}\n")
    if len(entries) != 75 or hashlib.sha256("".join(entries).encode()).hexdigest() != SAVE_HASH:
        raise RuntimeError(f"Save manifest mismatch: {root}")


def preflight(stage=None):
    if digest(Path(desktop.__file__)).upper() != "34EA3E962AE346C3FD444DB9F680D4FABC0D0944CE59E13FB795404C4445F2F8":
        raise RuntimeError("Desktop runner changed")
    for name, (source, expected) in INPUTS.items():
        if digest(stage / name if stage else source).upper() != expected:
            raise RuntimeError(f"SHA256 mismatch: {name}")
    if not (VFS / r"PS3_GAME\USRDIR\packed\levels\level40").is_dir():
        raise RuntimeError("Level 40 unavailable")
    verify_saves(ORIGINAL)


@contextmanager
def exclusive_slot():
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.argtypes = [wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR]
    kernel.CreateMutexW.restype = wintypes.HANDLE
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.ReleaseMutex.argtypes = kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.CreateMutexW(None, False, SLOT)
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        status = kernel.WaitForSingleObject(handle, 0)
        if status not in (0, 0x80):
            raise RuntimeError(f"Game slot unavailable: {status}")
        try:
            if status == 0x80:
                raise RuntimeError("Abandoned slot; check for orphan processes")
            yield
        finally:
            kernel.ReleaseMutex(handle)
    finally:
        kernel.CloseHandle(handle)


def run_harness(stage):
    # Pass a literal hashtable so bench_level selects Hidden and overrides CHILD_*.
    command = r"""
    $ErrorActionPreference = 'Stop'
    & .\tools\bench_level.ps1 -Level 40 -Checkpoint 2 -Settle 3 -Seconds 6 -TimeoutSec 100 -Env @{
        PS3_VFS_ROOT=$env:R1_VFS; RFOM_SAVE_DIR="$pwd\saves"; PS3_MUTE='1'; PORT_VOLUME='0'
        RSX_START_BACKGROUND='1'; RSX_CLAIM_FOREGROUND='0'; RSX_DISPLAY='windowed'; RSX_FOCUS_PAUSE='0'
        RFOM_DISCORD='0'; FREEZE_RELAUNCH=''; RFOM_BENCH_SHOTS='off'; PS3RECOMP_VULKAN_HEADLESS='1'
        RSX_BACKEND='vulkan'; PS3RECOMP_SPIRV_CACHE="$pwd\cache"; PS3RECOMP_GUEST_DIR="$pwd\cache"
        PS3RECOMP_GUEST_LIST='1'; PS3RECOMP_PSO_LIST='1'; RSX_ASYNC_SHADERS='1'
        RSX_ASYNC_OPAQUE_WAIT='1'; RSX_PIPE_LOG='1'
    }
    exit $LASTEXITCODE
    """
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(
        ("PS3", "RFOM_", "RSX_", "PORT_", "CHILD_", "FREEZE_RELAUNCH"))}
    env["R1_VFS"] = str(VFS)
    shell = Path(os.environ["SystemRoot"]) / r"System32\WindowsPowerShell\v1.0\powershell.exe"
    desktop.run_isolated([shell, "-NoProfile", "-NonInteractive", "-WindowStyle", "Hidden",
                          "-Command", command], cwd=stage, env=env)


def verify_capture(stage):
    cache = stage / "cache"
    data = (cache / "vk_pipelines.bin").read_bytes()
    if len(data) < 16 or data[:8] != b"RSXVKPL\1":
        raise RuntimeError("Invalid CE Vulkan pipeline list")
    words, = struct.unpack_from("<I", data, 8)
    offset, tags = 16, set()
    while offset < len(data):
        tag, length = struct.unpack_from("<II", data, offset)
        offset += 8 + length
        if offset > len(data) or not ((tag == 0x54 and length > 12) or
                                      (tag == 0x50 and length == (words + 15) * 4)):
            raise RuntimeError("Incomplete Vulkan pipeline record")
        tags.add(tag)
    if tags != {0x54, 0x50}:
        raise RuntimeError("Expected shader text and pipeline records")
    for name in ("guest_programs.bin", "guest_pipelines.txt"):
        if not (cache / name).stat().st_size:
            raise RuntimeError(f"Empty {name}")
    blobs = list(cache.glob("*.spv"))
    if not blobs:
        raise RuntimeError("Missing SPIR-V cache")
    for path in blobs:
        blob = path.read_bytes()
        key, count = struct.unpack_from("<II", blob, 44)
        if (blob[:8] != b"RSPV\1\0\0\0" or len(blob) != 52 + key + count * 4 or
                blob[52 + key:56 + key] != b"\x03\x02\x23\x07"):
            raise RuntimeError(f"Invalid CE SPIR-V cache entry: {path}")
    log = (stage / r"logs\run.log").read_bytes()
    if not all(marker in log for marker in (b"[RSX vulkan] headless", b"[rfx] level: level40",
                                            b"[native-ce] isolated desktop verified, PS3_MUTE set")):
        raise RuntimeError("Isolated Vulkan level 40 not confirmed")


def capture(approved):
    if [s.upper() for s in approved] != [h for _, h in INPUTS.values()][:4]:
        raise RuntimeError("Expected reviewed host/map/ELF/harness hashes in order")
    with exclusive_slot():
        preflight()
        stage = Path(tempfile.mkdtemp(prefix="ce-capture-", dir=ROOT))
        print(f"Private capture: {stage}", flush=True)
        backup, saves = stage / "backup", stage / "saves"
        for name, (source, _) in INPUTS.items():
            (stage / name).parent.mkdir(exist_ok=True)
            shutil.copyfile(source, stage / name)
        (stage / "cache").mkdir()
        shutil.copytree(ORIGINAL, backup)
        verify_saves(backup)
        shutil.copytree(backup, saves)
        verify_saves(saves)
        preflight(stage)
        try:
            run_harness(stage)
            verify_capture(stage)
        finally:
            try:
                verify_saves(backup)
                if saves.exists():
                    saves.rename(stage / "saves-after-run")
                shutil.copytree(backup, saves)
                verify_saves(saves)
            finally:
                verify_saves(ORIGINAL)
                print("Original saves unchanged: 75/75")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture", nargs=4, metavar=("HOST", "MAP", "ELF", "HARNESS"))
    args = parser.parse_args()
    if args.capture is None:
        preflight()
        print("Offline preflight passed: pinned inputs and 75 saves. No launch.")
    else:
        capture(args.capture)
