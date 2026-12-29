"""Run with python run.py on Windows with LLVM and MSVC installed."""
import os
from pathlib import Path
import subprocess

here = Path(__file__).resolve().parent
roots = {"OLD": here.parents[3] / "ps3recomp", "CE": Path(r"D:\Games\ps3recomp-ce")}
env = {k: v for k, v in os.environ.items() if not k.startswith(("SPU_", "PS3_", "LBP_", "R1_"))}
env.update(TMP=str(here), TEMP=str(here), TMPDIR=str(here))
results = {}
for name, root in roots.items():
    spu = root / "runtime" / "spu"
    exe = here / f"dma_{name}.exe"
    try:
        subprocess.run([r"C:\Program Files\LLVM\bin\clang.exe", "-std=gnu17", "-O2",
                        "-I", root / "include", "-I", spu, "-I", root / "runtime" / "platform",
                        "-D_CRT_SECURE_NO_WARNINGS", "-ffunction-sections",
                        "dma.c", "-o", exe], cwd=here, env=env, check=True)
        result = subprocess.run([exe], cwd=here, env=env, stdout=subprocess.PIPE, timeout=10)
        results[name] = result.stdout
        if result.returncode:
            print(name, "failed after", len(result.stdout), "bytes")
            result.check_returncode()
    finally:
        exe.unlink(missing_ok=True)
if len(results["OLD"]) != 2 * (1+2+4+8+16+128+16384) or results["OLD"] != results["CE"]:
    raise SystemExit("DMA payload mismatch or incomplete transfer")
print("PASS OLD vs CE:", len(results["OLD"]), "bytes, 14 transfers, full LS and guest checked")
