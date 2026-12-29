"""Run from an empty private output directory in an x64 VS developer prompt:
python path\\to\\verify.py path\\to\\phase-a13 path\\to\\vk_pipelines.bin
Requires the existing clang-cl/Ninja CE build, clang-cl and lld-link.
"""
import argparse
from pathlib import Path
import shlex
import shutil
import subprocess


def build(root):
    ninja = (root / "build.ninja").read_text(encoding="utf-8")
    rule = next(block for block in ninja.split("\n\n")
                if "rsx_vulkan_engine.c.obj: C_COMPILER__r1_native_ce_video" in block)
    flags = []
    for line in rule.splitlines():
        if line.startswith(("  DEFINES = ", "  INCLUDES = ", "  FLAGS = ")):
            flags.extend(token.replace('\\"', '"') for token in
                         shlex.split(line.split(" = ", 1)[1], posix=False))
    video = root / "CMakeFiles" / "r1_native_ce_video.dir"
    glslang = root / "_deps" / "chimera_glslang-build" / "glslang"
    subprocess.run(["clang-cl", "/I" + str(root / "r1_native_ce_video"), *flags,
                    "/c", Path(__file__).with_name("verify.c")], check=True)
    subprocess.run(["lld-link", "/out:verify.exe", "/opt:ref", "/stack:67108864", "verify.obj",
                    next(video.rglob("rsx_shader_spirv.cpp.obj")),
                    next(video.rglob("rsx_hdr_display.c.obj")),
                    glslang / "glslang.lib", glslang / "glslang-default-resource-limits.lib",
                    "user32.lib", "gdi32.lib", "dxgi.lib"], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("capture", type=Path)
    args = parser.parse_args()
    if any(Path.cwd().iterdir()):
        parser.error("use an empty private output directory")
    build(args.build.resolve())
    cache = Path.cwd() / "cache"
    cache.mkdir()
    staged = cache / "vk_pipelines.bin"
    shutil.copyfile(args.capture, staged)
    result = subprocess.run([Path.cwd() / "verify.exe", cache])
    if staged.read_bytes() != args.capture.read_bytes():
        parser.error("CE repaired or replaced the staged capture; results invalid")
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
