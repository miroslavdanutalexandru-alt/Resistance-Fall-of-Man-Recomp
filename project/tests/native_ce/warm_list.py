"""Join CE guest and Vulkan captures; never interpret D3D12 hashes as CE keys."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile


HEADER = struct.pack("<8sII", b"RSXVKPL\x01", 35, 0)
FIELDS = """alpha_test_enable alpha_func alpha_ref_raw alpha_ref_format
blend_enable sf_rgb df_rgb sf_a df_a eq_rgb eq_a depth_test depth_write depth_func
cull_enable cull_face front_face color_mask color_mask_mrt blend_mrt rt_fp16
stencil_enable stencil_two_sided depth_bounds_test depth_clamp s_func s_func_mask
s_write_mask s_fail s_zfail s_zpass bs_func bs_fail bs_zfail bs_zpass""".split()


def fnv(data, stage=0):
    key = 1469598103934665603 ^ stage
    for value in data:
        key = ((key ^ value) * 1099511628211) & 0xffffffffffffffff
    return key


def insert(table, key, value):
    if table.setdefault(key, value) != value:
        raise ValueError(f"Conflicting capture for {key}")


def programs(path):
    data = path.read_bytes()
    result = {}
    pos = 0
    while pos < len(data):
        magic, size, key = struct.unpack_from("<IIQ", data, pos)
        kind, size = chr(size >> 24), size & 0xffffff
        pos += 16
        raw = data[pos:pos + size]
        if (magic != 0x47505247 or kind not in ("V", "F") or not size or
                len(raw) != size or fnv(raw) != key):
            raise ValueError(f"Invalid guest program at {pos - 16}")
        insert(result, (kind, key), raw)
        pos += size
    return result


def pipelines(data):
    if data[:16] != HEADER:
        raise ValueError("Unexpected CE pipeline ABI")
    texts, builds = {}, {}
    pos = 16
    while pos < len(data):
        tag, size = struct.unpack_from("<II", data, pos)
        pos += 8
        chunk = data[pos:pos + size]
        if len(chunk) != size:
            raise ValueError("Truncated chunk")
        if tag == 84 and size > 12:
            key, stage = struct.unpack_from("<QI", chunk)
            if stage > 1 or b"\0" in chunk[12:] or fnv(chunk[12:], stage) != key:
                raise ValueError("Invalid CE shader text")
            insert(texts, key, chunk)
        elif tag == 80 and size == 200:
            key, flags = chunk[:-4], int.from_bytes(chunk[-4:], "little")
            if not flags or flags & ~0xfff:
                raise ValueError("Unknown pipeline variant")
            builds[key] = builds.get(key, 0) | flags
        else:
            raise ValueError("Unexpected pipeline chunk")
        pos += size
    return texts, builds


def guest_key(line, raw, shaders):
    _, _, *parts = line.split()
    fields = dict(item.split("=", 1) for item in parts)
    for name, kind, scale in (("vp", "V", 16), ("fp", "F", 1)):
        key, count, *_ = fields[name].split(":")
        if len(raw[kind, int(key, 16)]) != int(count) * scale:
            raise ValueError("Wrong guest program length")
    vs = shaders.get((0, int(fields["vs"], 16)))
    ps = shaders.get((1, int(fields["ps"], 16)))
    if vs is None or ps is None:
        return None
    rs = dict(item.split("=") for item in fields["rs"].split(","))
    if set(rs) - set(FIELDS):
        raise ValueError("Unknown render state")
    for field in ("depth_bounds_test", "depth_clamp"):
        rs.setdefault(field, "0")
    layout, attrs = fields["layout"].split(":")
    mask, stride, count = layout.split(",")
    attrs = bytes(int(x) for x in attrs.split(",") if x)
    if len(attrs) != int(count) or len(attrs) > 16 or any(a >= 16 for a in attrs):
        raise ValueError("Invalid vertex layout")
    fmt, targets = map(int, fields["rt"].split(","))
    return struct.pack("<QQ35I3I16s3I", vs, ps, *(int(rs[k], 16) for k in FIELDS),
                       int(mask, 16), int(stride), len(attrs), attrs, int(stride), fmt, targets)


def capture(folder):
    raw = programs(folder / "guest_programs.bin")
    texts, builds = pipelines((folder / "vk_pipelines.bin").read_bytes())
    shaders, rows = {}, {}
    for key, chunk in texts.items():
        insert(shaders, (chunk[8], fnv(chunk[12:])), key)
    for line in (folder / "guest_pipelines.txt").read_text().splitlines():
        if line.startswith("P "):
            key = guest_key(line, raw, shaders)
            if key in builds:
                rows.setdefault(key, line)
    return raw, texts, builds, rows


def translate(exe, raw, rows, builds):
    texts, current, variants = {}, {}, {}
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        write_guest(folder, raw, rows)
        subprocess.run([exe.resolve(), folder], cwd=folder, check=True)
        # Synchronous callbacks must agree with CE's independent old/new text log.
        changes = []
        with (folder / "translated.bin").open("rb") as stream:
            for old, line in rows.items():
                lengths = struct.unpack("<II", stream.read(8))
                pair = []
                remap = []
                for stage, length in enumerate(lengths):
                    if not 0 < length < 256 * 1024:
                        raise ValueError("Invalid CE translation length")
                    text = stream.read(length)
                    if len(text) != length:
                        raise ValueError("Incomplete CE translation")
                    key = fnv(text, stage)
                    pair.append(key)
                    insert(texts, key, struct.pack("<QI", key, stage) + text)
                    name = ("vs=", "ps=")[stage]
                    prefix, value = line.split(" " + name)
                    previous, rest = value.split(" ", 1)
                    updated = fnv(text)
                    remap.extend((int(previous, 16), updated))
                    line = f"{prefix} {name}{updated:016x} {rest}"
                if remap[::2] != remap[1::2]:
                    changes.append(remap)
                new = struct.pack("<QQ", *pair) + old[16:]
                current.setdefault(new, line)
                variants[new] = variants.get(new, 0) | builds[old]
            if stream.read(1):
                raise ValueError("Extra CE translation")
        recorded = [[int(word, 16) for word in line.split()]
                    for line in (folder / "guest_remap.txt").read_text().splitlines()]
        if changes != recorded:
            raise ValueError("Shader callbacks disagree with CE guest remap")
    return texts, current, variants


def write_guest(out, raw, rows):
    (out / "guest_pipelines.txt").write_text("".join(line + "\n" for line in rows.values()))
    with (out / "guest_programs.bin").open("wb") as stream:
        for (kind, key), value in raw.items():
            stream.write(struct.pack("<IIQ", 0x47505247, ord(kind) << 24 | len(value), key))
            stream.write(value)


def merge(inputs, holdout, out, translator=None):
    raw, texts, builds, rows = {}, {}, {}, {}
    for folder in inputs:
        if folder.samefile(holdout):
            raise ValueError("Holdout must not be an input")
        programs_in, texts_in, builds_in, rows_in = capture(folder)
        for k, v in programs_in.items():
            insert(raw, k, v)
        for k, v in rows_in.items():
            rows.setdefault(k, v)
            builds[k] = builds.get(k, 0) | builds_in[k]
            for shader in struct.unpack_from("<QQ", k):
                insert(texts, shader, texts_in[shader])
        print(folder.parent.name, "guest-backed", len(rows_in), "of", len(builds_in))
    if translator:
        texts, rows, builds = translate(translator, raw, rows, builds)
    if not builds or len(builds) >= 3072 or len(texts) >= 8192:
        raise ValueError("Empty or over CE prewarm budget")
    data = bytearray(HEADER)
    for text in texts.values():
        data += struct.pack("<II", 84, len(text)) + text
    for key, flags in builds.items():
        data += struct.pack("<II", 80, 200) + key + struct.pack("<I", flags)
    if pipelines(bytes(data)) != (texts, builds):
        raise ValueError("Warm list did not round-trip")
    _, _, replay, matched = capture(holdout)
    if not replay or len(matched) != len(replay):
        raise ValueError("Holdout must contain complete guest-backed pipelines")
    hits = sum((builds.get(k, 0) & flags) == flags for k, flags in replay.items())
    out.mkdir(parents=True, exist_ok=False)
    (out / "vk_pipelines.bin").write_bytes(data)
    write_guest(out, raw, rows)
    print(f"{len(texts)} shaders, {len(builds)} pipelines; holdout {hits} hits, {len(replay)-hits} misses")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inputs", nargs="+", type=Path)
    parser.add_argument("--holdout", required=True, type=Path)
    parser.add_argument("--out", required=True, type=Path)
    parser.add_argument("--translator", type=Path)
    args = parser.parse_args()
    merge(args.inputs, args.holdout, args.out, args.translator)
