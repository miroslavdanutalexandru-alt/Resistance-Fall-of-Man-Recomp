"""Run python run.py on Windows with LLVM and MSVC installed."""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

here = Path(__file__).resolve().parent
roots = {"OLD": here.parents[3] / "ps3recomp", "CE": Path(r"D:\Games\ps3recomp-ce")}
clang = r"C:\Program Files\LLVM\bin\clang.exe"


def run(name, root):
    print(name, root, flush=True)
    with TemporaryDirectory(dir=here, prefix=name) as folder:
        work = Path(folder)
        (work / "sample.bin").write_bytes(b"\x00\xff\x1a\r\nB")
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith("PS3_")}
        env.update(TMP=folder, TEMP=folder, TMPDIR=folder)
        fs = root / "libs" / "filesystem"
        exe = work / "fixture.exe"
        subprocess.run([clang, "-std=gnu17", "-O1", "-fuse-ld=lld",
                        "-D_CRT_SECURE_NO_WARNINGS",
                        "-I", root / "include", "-I", fs, here / "fixture.c",
                        fs / "cellFs.c", "-Wl,/OPT:REF", "-o", exe],
                       cwd=work, env=env, check=True, timeout=60)
        subprocess.run([exe, work.as_posix()], cwd=work, check=True, timeout=10,
                       env={"SystemRoot": os.environ["SystemRoot"], "TEMP": folder, "TMP": folder})


if __name__ == "__main__":
    failed = False
    for name, root in roots.items():
        try:
            run(name, root)
        except subprocess.CalledProcessError as error:
            print(name, "failed:", error.returncode)
            failed = True
    raise SystemExit(int(failed))
