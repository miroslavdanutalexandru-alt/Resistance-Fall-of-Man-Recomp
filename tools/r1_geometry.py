"""Translate RFOM V1 static mesh streams into a source-bound little-endian pack.

Format references: PredatorCZ/InsomniaToolset, levelmain/extract.cpp and
common/include/insomnia/{classes/{tie,shrub,moby,resource},internal/vertex}.hpp.
No transforms, instancing, skinning, material translation or runtime binding.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import tempfile
from collections import Counter


MAGIC = b"R1GEO\0\0\0"
VERSION = 1
HEADER = struct.Struct("<8sII32s")
FILES = ("ps3levelmain.dat", "ps3levelverts.dat", "ps3leveltexs.dat")
VERTEX = struct.Struct(">4h2H2I")
SHRUB = struct.Struct(">4h4B2H")
UV = struct.Struct(">2H")
INDEX = struct.Struct(">H")


def span(data, offset, length):
    if offset < 0 or length < 0 or offset + length > len(data):
        raise ValueError("out-of-range geometry span")
    return memoryview(data)[offset:offset + length]


def sections(data, layouts):
    magic, version, count, start, end = struct.unpack_from(">4s4I", span(data, 0, 32))
    if magic != b"IGHW" or version != 0x10001 or not 32 + count * 16 <= start <= end <= len(data):
        raise ValueError("not a supported RFOM V1 section table")
    result = {}
    for tag, offset, flags, size in struct.iter_unpack(">4I", span(data, 32, count * 16)):
        if tag not in layouts:
            continue
        stride = layouts[tag]
        if tag in result or offset < start or offset + (flags & 0x0fffffff) * size > end:
            raise ValueError(f"invalid or duplicate section {tag:x}")
        if stride and (size != stride or flags >> 28 != 1):
            raise ValueError(f"unexpected record layout {tag:x}")
        if not stride and flags != 1:
            raise ValueError(f"unexpected stream layout {tag:x}")
        result[tag] = (offset, (flags & 0x0fffffff) * size)
    return result


def records(data, section, stride, ptr=None, count=None):
    base, length = section
    if ptr is None:
        ptr, count = base, length // stride
    if not count:
        return
    if ptr < base or (ptr - base) % stride or ptr + count * stride > base + length:
        raise ValueError("invalid primitive reference")
    for i in range(count):
        yield ptr + i * stride, span(data, ptr + i * stride, stride)


def translate(main, verts, texs, output=None, *, scenery_only=False):
    meta = sections(main, {0x3400: 64, 0x3300: 32, 0xc700: 48, 0xd100: 192,
                           0xd600: 0, 0xdd00: 32})
    streams = sections(verts, {0x9000: 0, 0x9100: 0})
    vb, ib = (span(verts, *streams[tag]) for tag in (0x9000, 0x9100))
    stats = Counter()
    entries = []

    def emit(kind, owner, prim, obj, material, scale, vertices, vo, nv, indices, io, ni, uv=None):
        if not ni or ni % 3:
            stats[kind + "_nontriangle"] += 1
            return
        raw = span(indices, io, ni * 2)
        top = max(x[0] for x in INDEX.iter_unpack(raw))
        if nv is None:
            nv = top + 1
        if top == 65535 or top >= nv:
            stats[kind + "_unsupported_indices"] += 1
            return
        if not all(map(math.isfinite, scale)):
            raise ValueError("non-finite scale")
        fmt = SHRUB if kind == "shrub" else VERTEX
        source = span(vertices, vo, nv * fmt.size)
        second = span(vertices, uv, nv * UV.size) if uv is not None else None
        stats[kind] += 1
        stats[kind + "_vertices"] += nv
        stats[kind + "_indices"] += ni
        if output is None:
            return
        entry = dict(kind=kind, owner=owner, primitive=prim, id=obj, material=material,
                     scale=scale, vertices=nv, indices=ni, stride=fmt.size,
                     source_vertex=vo, source_index=io, source_uv=uv)
        # Preserve half, packed normal and tangent bits; color is four bytes.
        for name, src, decoder, target in (
            ("vb", source, fmt, struct.Struct("<" + fmt.format[1:])),
            ("uv", second, UV, struct.Struct("<2H")),
            ("ib", raw, INDEX, struct.Struct("<I")),
        ):
            if src is None:
                continue
            entry[name] = output.tell()
            output.write(b"".join(target.pack(*v) for v in decoder.iter_unpack(src)))
        entries.append(entry)

    for addr, tie in records(main, meta.get(0x3400, (0, 0)), 64):
        ptr, n, base, secondary, obj = struct.unpack_from(">I4xH6xIIH", tie)
        scale = struct.unpack_from(">3f", tie, 32)
        for pos, p in records(main, meta[0x3300], 32, ptr, n):
            mat, ix, ni, nv, v, u, use = struct.unpack_from(">H2xI4HB", p)
            emit("tie", addr, pos, obj, mat, scale, vb, base + v * 20, nv, ib,
                 ix * 2, ni, secondary + u * 4 if use else None)
    for obj, (addr, shrub) in enumerate(records(main, meta.get(0xc700, (0, 0)), 48)):
        vo, ix, ni, mat = struct.unpack_from(">III20xH", shrub)
        emit("shrub", addr, addr, obj, mat, (), vb, vo, None, ib, ix * 2, ni)
    for addr, moby in records(main, meta.get(0xd100, (0, 0)), 192):
        if scenery_only:
            stats["moby_objects_excluded"] += 1
            continue
        bones, anim, n, obj, extra, meshes, base_i, base_v, scale = struct.unpack_from(
            ">4H2xB9xI8xIif", moby, 20)
        if extra > 1:
            raise ValueError("unsupported mesh set count")
        for _, mesh in records(main, meta[0xd600], 8, meshes, n * (1 + extra)):
            ptr, count = struct.unpack(">II", mesh)
            for pos, p in records(main, meta[0xdd00], 32, ptr, count):
                mat, nv, ni, joints, fmt, ix, vo = struct.unpack_from(">3HBBII", p)
                if bones != 1 or anim or joints != 1 or fmt != 0:
                    stats["moby_nonrigid_or_animated"] += 1
                    continue
                emit("moby", addr, pos, obj, mat, (scale,), texs, base_v + vo, nv,
                     texs, base_i + ix * 2, ni)
    return dict(stats), entries


def identity(inputs):
    return {name: hashlib.sha256(data).hexdigest() for name, data in zip(FILES, inputs, strict=True)}


def payload_digest(f):
    digest = hashlib.sha256()
    for chunk in iter(lambda: f.read(1 << 20), b""):
        digest.update(chunk)
    return digest.digest()


def build(path, inputs, *, scenery_only=False):
    path = Path(path)
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
        temp = Path(f.name)
    try:
        with temp.open("w+b") as f:
            f.write(bytes(HEADER.size))
            stats, entries = translate(*inputs, output=f, scenery_only=scenery_only)
            meta = json.dumps(dict(sources=identity(inputs), stats=stats, entries=entries),
                              separators=(",", ":"), sort_keys=True).encode()
            offset = f.tell()
            f.write(meta)
            f.seek(HEADER.size)
            digest = payload_digest(f)
            f.seek(0)
            f.write(HEADER.pack(MAGIC, VERSION, offset, digest))
        verify(temp, inputs)
        os.replace(temp, path)
        return stats
    finally:
        temp.unlink(missing_ok=True)


def verify(path, inputs):
    with Path(path).open("rb") as f:
        magic, version, offset, digest = HEADER.unpack(span(f.read(HEADER.size), 0, HEADER.size))
        if magic != MAGIC or version != VERSION or offset < HEADER.size:
            raise ValueError("unsupported geometry pack")
        if payload_digest(f) != digest:
            raise ValueError("corrupt geometry pack")
        f.seek(offset)
        manifest = json.load(f)
    if manifest["sources"] != identity(inputs):
        raise ValueError("stale geometry pack")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="level directory or game.psarc")
    parser.add_argument("--level", type=int, help="archive level number")
    parser.add_argument("--scenery-only", action="store_true",
                        help="translate only Tie and Shrub streams when Moby layouts are unsupported")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--build", type=Path)
    mode.add_argument("--verify", type=Path)
    args = parser.parse_args()
    if args.verify and args.scenery_only:
        parser.error("--scenery-only is for inventory or build, not verification")
    if args.source.is_dir():
        files = [args.source / name for name in FILES]
        inputs = tuple(p.read_bytes() for p in files)
    else:
        if args.level is None:
            parser.error("--level is required for game.psarc")
        from compendium.common import Psarc
        files = [args.source]
        archive = Psarc(args.source)
        try:
            inputs = tuple(archive.read(f"packed/levels/level{args.level}/{name}") for name in FILES)
        finally:
            archive.f.close()
    if args.build:
        if args.build.resolve() in {p.resolve() for p in files}:
            parser.error("pack must not overwrite a source file")
        stats = build(args.build, inputs, scenery_only=args.scenery_only)
    elif args.verify:
        stats = verify(args.verify, inputs)["stats"]
    else:
        stats, _ = translate(*inputs, scenery_only=args.scenery_only)
    print(json.dumps(stats, sort_keys=True))


if __name__ == "__main__":
    main()
