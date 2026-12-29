"""Run the standalone GPU probe in fresh private directories, never the title."""
import os
from pathlib import Path
import subprocess
import tempfile


def check(mode):
    root = Path(tempfile.mkdtemp(prefix=f"trace-{mode}-", dir=Path.cwd()))
    logs = root / "logs"
    logs.mkdir()
    (root / "cache").mkdir()
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("PS3RECOMP_", "RSX_", "NV3089_"))}
    env.update(PS3RECOMP_VULKAN_HEADLESS="1", PS3RECOMP_SPIRV_CACHE=str(root / "cache"),
               PS3RECOMP_FRAME_GRAB=str(logs / "fixture"))
    args = [] if mode == "depth" else ["--trace", mode]
    if mode == "immediate":
        env["RSX_ASYNC_SHADERS"] = "0"
        args = ["--immediate"]
    with (root / "gpu.log").open("wb") as output:
        subprocess.run([Path.cwd() / "depth_gpu.exe", *args], env=env, cwd=root,
                       stdout=output, stderr=subprocess.STDOUT, timeout=45, check=True)
    if mode == "immediate":
        report = (root / "gpu.log").read_text()
        for method in ("1884", "1508", "1c0c"):
            for bulk in (0, 1):
                assert f"method={method} bulk={bulk} snapshots=3 UV=(0,1),(2,1),(0,-1) OK-fixed" in report
        return
    image = logs / "r1-pass.rgba"
    trace = logs / "r1-pass.txt"
    if mode in ("nv1", "nv2", "nv3"):
        display = int(mode[-1])
        offset = 0x3a0000 if display == 2 else 0
        header, *events = trace.read_text().splitlines()
        empty, guest = [i for i, row in enumerate(events) if row.startswith("guest ")]
        for start, reason in ((empty, "no-packets"), (guest, "topology")):
            assert events[start+1].startswith("program ")
            assert events[start+2].split()[0::3] == [reason, "0"]
        assert "draws=0 " in header
        assert (f"selection 2 0 {0x1200000}" if display == 3 else f"selection 1 0 {offset}") in events
        assert f"buffer={display} " in header and f"offset={offset:08x} " in header
        handle = int(dict(item.split("=") for item in header.split())["handle"])
        groups = [events[i:i+8] for i, row in enumerate(events) if row.startswith("nv3089 ")]
        full, partial, unrelated, skipped = groups
        assert full[0] == f"nv3089 {0x740000} {offset} 512"
        assert full[2:6] == ["pitch 10240 5120 10", "size 47188480 47187200 3",
                             "scale 2097152 1048576 0", "clip 0 0 47187200"]
        _, src, dst, mask = full[6].split()
        assert int(src) and src != dst and int(dst) == handle and int(mask) == (4 if offset else 2)
        assert f"clear {src} 0 0" in events[:events.index(full[0])]
        assert partial[3] == "size 47188480 262176 3" and partial[5] == "clip 64 0 47187200"
        assert unrelated[6] == "owners 0 0 0"
        assert skipped[0] == f"nv3089 {0x740000} {offset} 64"
        assert events[-1].endswith("blits=4")
        assert image.read_bytes() == bytes.fromhex("0000ffff") * (1280 * 720)
        return
    if mode != "depth":
        assert (logs / "fixture.ppm").read_bytes() == b"P6\n16 8\n255\n" + b"\0\0\xff" * 128
    if mode in ("loss", "unsupported", "mismatch"):
        assert not image.exists() and not trace.exists()
        assert b"[r1-pass] incomplete" in (root / "gpu.log").read_bytes()
        return
    header, *events = trace.read_text().splitlines()
    assert header.startswith("frame=42 buffer=2 target=3 loc=0 offset=003a0000 ")
    assert header.endswith("lost=0 skipped=0")
    dst = dict(item.split("=") for item in header.split())["handle"]
    assert events[-1].startswith("end ")
    present = next(row.split() for row in events if row.startswith("present "))
    assert present[1] == dst
    pixels = {row.split()[1]: row.split()[4:] for row in events if row.startswith("pixels ")}
    if mode == "depth":
        assert image.read_bytes() == (bytes(24) + bytes.fromhex("ffff00ff") * 10) * 8
        return
    expected = "00ff00ff" if mode == "draw" else "000000ff"
    assert image.read_bytes() == bytes.fromhex(expected) * 128
    assert pixels[present[2]] == [expected] * 9
    assert f"clear {dst} 0 0" in events
    if mode == "clear":
        assert "draws=0 " in header and not any(row.startswith("draw ") for row in events)
        return
    assert "draws=2 " in header
    src = next(row.split()[3] for row in events if row.startswith("rt 1 0 "))
    assert src != dst
    bind = next(row for row in events if row.startswith("bind 0 "))
    assert bind.split()[2] != src and bind.split()[3] == src
    writer = next(row for row in events if row.startswith(f"color {src} "))
    assert pixels[writer.split()[2]] == ["ff0000ff"] * 9
    assert events.index(writer) < events.index(f"rt 2 0 {dst}") < events.index(bind) < events.index(" ".join(present))


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Assertions required")
    if "R1_CE_IMMEDIATE:BOOL=ON" in Path("CMakeCache.txt").read_text():
        check("immediate")
        print("immediate passed")
    for case in ("depth", "draw", "clear", "loss", "unsupported", "mismatch", "nv1", "nv2", "nv3"):
        check(case)
        print(case, "passed")
