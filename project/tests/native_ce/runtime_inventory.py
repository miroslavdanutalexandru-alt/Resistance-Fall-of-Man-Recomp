"""Resolve linked runtime archive members against the Phase A source manifest."""
import argparse
from pathlib import Path
import re


def inventory(build):
    cache = (build / "CMakeCache.txt").read_text()
    ce = Path(re.search(r"^R1_CE_ROOT:PATH=(.+)$", cache, re.M)[1])
    port_root = re.search(r"^R1_CE_PORT_ROOT:PATH=(.+)$", cache, re.M)
    port = Path(port_root[1]) if port_root else None
    sdk = Path(__file__).resolve().parents[3] / "ps3recomp"
    sources = {}
    for line in (build / "runtime-sources.txt").read_text().splitlines():
        path = Path(line)
        sources.setdefault(path.name, set()).add(path)
    with (build / "build.ninja").open() as stream:
        link = next(line for line in stream if line.startswith("build r1_ce_play.exe: "))
    direct = {}
    for obj in link.split(" |", 1)[0].replace("$ ", "\0").split():
        obj = obj.replace("\0", " ").replace("\\", "/").replace("$:", ":")
        if not obj.endswith(".obj") or "/runtime/" not in obj:
            continue
        # CMake encodes absolute source drives as D_ inside object paths.
        path = re.sub(r"(?<=/)([A-Za-z])_/", r"\1:/", "/" + obj).casefold()
        origin = "unknown"
        for root, kind in ((ce, "CE"), (sdk, "OLD")):
            if f"/{root.as_posix()}/runtime/".casefold() in path:
                origin = kind
                break
        name = Path(obj).name.removesuffix(".obj")
        if (obj.endswith(f"/ce_host/runtime/ppu/{name}.obj") and
                name in {"ppu_loader.cpp", "ppu_hle.cpp", "ppu_fs.cpp", "ppu_sysprx.cpp"} and
                (build / "ce_host" / "runtime" / "ppu" / name).is_file()):
            origin = "adapted CE"
        direct.setdefault(name, set()).add(origin)
    members = set()
    port_members = set()
    linked_direct = set()
    with (build / "play.map").open(errors="replace") as stream:
        for line in stream:
            match = re.search(r"\bps3recomp_runtime:(\S+)\.obj\s*$", line)
            if match:
                members.add(match[1])
            elif match := re.search(r"\bce_port_online:(\S+)\.obj\s*$", line):
                port_members.add(match[1])
            elif line.rstrip().endswith(".obj"):
                name = line.split()[-1].removesuffix(".obj")
                if name in direct:
                    linked_direct.add(name)
    if not members:
        raise ValueError("No runtime members in play.map")
    groups = {"CE": [], "adapted CE": [], "title": [], "OLD": [], "unknown": []}
    for name in sorted(port_members):
        groups["CE" if port and name == "port_online.c" else "unknown"].append(name)
    if port and "port_online.c" not in port_members:
        groups["unknown"].append("missing ce_port_online")
    for name in sorted(linked_direct):
        origins = direct[name]
        groups[next(iter(origins)) if len(origins) == 1 else "unknown"].append(name)
    for member in sorted(members):
        paths = sources.get(member, set())
        origin = "unknown"
        if len(paths) == 1:
            path, = paths
            if path.is_relative_to(ce) or (port and path == port / "libs/network/sceNp.c"):
                origin = "CE"
            elif path.parent == Path(__file__).resolve().parent and path.name in {
                    "ce_spu_trace.c", "ce_ovis_bridge.c", "ce_np_bridge.c"}:
                origin = "title"
            elif path.parent in (build / "ce_audio", build / "r1_ce_filesystem", build / "ce_spu",
                                 build / "ce_av", build / "ce_clock", build / "ce_netctl",
                                 build / "ce_trophy", build / "ce_adec", build / "ce_vdec",
                                 build / "ce_memory", build / "ce_threads", build / "ce_timer",
                                 build / "ce_network", build / "ce_host/runtime/syscalls",
                                 build / "ce_host/libs/system"):
                origin = "adapted CE"
            elif path.is_relative_to(sdk) or path == build / "ps3recomp" / "spu_workload.c":
                origin = "OLD"
        groups[origin].append(member)
    return groups


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--require-ce", action="store_true")
    args = parser.parse_args()
    result = inventory(args.build.resolve())
    for name, files in result.items():
        print(f"{name} ({len(files)}):", " ".join(files))
    raise SystemExit(int(bool(result["unknown"] or (args.require_ce and result["OLD"]))))
