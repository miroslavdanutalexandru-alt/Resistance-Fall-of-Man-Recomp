"""Offline Windows port comparison. Run with python run.py; requires LLVM and Windows SDK."""
from pathlib import Path
import os
import subprocess

here = Path(__file__).resolve().parent
env = dict(os.environ, TMP=str(here), TEMP=str(here))
clang = Path(os.environ["ProgramFiles"]) / "LLVM" / "bin" / "clang.exe"


def probe(root):
    audio = root / "libs" / "audio"
    src = (audio / "cellAudio.c").read_bytes().replace(b"\r\n", b"\n")
    # Compile original functions verbatim, excluding all backend and thread code.
    marker = b"#if AUDIO_BACKEND_SDL2"
    unit = src[:src.index(marker, src.index(b"s_audio_mutex;"))]
    for name in (b"PortOpen", b"PortClose", b"PortStart", b"PortStop",
                 b"GetPortConfig", b"GetPortBlockTag"):
        start = src.index(b"\ns32 cellAudio" + name + b"(")
        unit += src[start:src.index(b"\n}", start) + 2]
    unit += b"\n" + (here / "ports.c").read_bytes()
    exe = here / f"ports-{os.getpid()}.exe"
    try:
        subprocess.run([clang, "-O2", "-ffunction-sections", "-fdata-sections",
                        "-Wl,/opt:ref", "-D_CRT_SECURE_NO_WARNINGS", "-I", root,
                        "-I", root / "include", "-I", root / "runtime", "-I", audio,
                        "-x", "c", "-", "-o", exe], cwd=here, env=env, input=unit, check=True)
        result = subprocess.run([exe], cwd=here, env=env, capture_output=True,
                                timeout=10, text=True)
        if result.returncode:
            raise SystemExit(f"Probe failed ({result.returncode}): {result.stderr}")
        rows = [s for s in result.stdout.splitlines() if s.startswith("PORT ")]
        if len(rows) != 2:
            raise SystemExit("Incomplete port report")
        print(root, *rows, sep="\n")
        return rows
    finally:
        exe.unlink(missing_ok=True)


if __name__ == "__main__":
    old = probe(here.parents[3] / "ps3recomp")
    ce = probe(Path(r"D:\Games\ps3recomp-ce"))
    if [s.split(" attr=")[0] for s in old] != [s.split(" attr=")[0] for s in ce]:
        raise SystemExit("Guest config differs")
    print("PASS: guest configs and lifecycle checks; internal level state",
          "matches" if old == ce else "differs")
