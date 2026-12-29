"""Run with python -B tools\\test_r1_geometry_loader.py <path-to-cli>."""

import hashlib
import json
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import r1_geometry as geo
from test_r1_geometry import fixture


def large_fixture(triangles=2049):
    main, verts, tex = fixture()
    indices = struct.pack(">3H", 2, 0, 1) * triangles
    count = len(indices) // 2
    main[192 + 16] = 0  # Match the rigid Moby's single vertex stream.
    struct.pack_into(">H", main, 192 + 8, count)
    struct.pack_into(">H", main, 480 + 4, count)
    struct.pack_into(">I", main, 224 + 4, count)  # Shrub follows the Tie.
    verts[272:278] = indices
    struct.pack_into(">I", verts, 16, len(verts))
    struct.pack_into(">I", verts, 48 + 12, len(verts) - 272)
    tex[66:] = indices
    struct.pack_into(">H", tex, len(tex) - 2, 2)
    return main, verts, tex


def main(exe):
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as tmp:
        pack = Path(tmp) / "level.r1geo"
        sources = [Path(tmp) / name for name in geo.FILES]
        inputs = fixture()
        for path, data in zip(sources, inputs, strict=True):
            path.write_bytes(data)
        geo.build(pack, inputs)
        raw = pack.read_bytes()
        magic, version, offset, digest = geo.HEADER.unpack_from(raw)
        payload = raw[geo.HEADER.size:offset]
        metadata = raw[offset:]
        tie = json.loads(metadata)["entries"][0]

        def run(case, expected=None):
            result = subprocess.run([exe, pack, *sources], capture_output=True, timeout=15)
            if result.returncode < 0 or result.returncode >= 0x80000000:
                raise AssertionError(f"{case}: CLI crashed ({result.returncode})")
            if expected is None:
                if result.returncode != 1 or result.stdout:
                    raise AssertionError(f"{case}: expected clean rejection, got {result.returncode}")
            elif result.returncode or result.stdout != expected:
                raise AssertionError(f"{case}: exit {result.returncode}, got {len(result.stdout)} "
                                     f"bytes, expected {len(expected)} identical bytes; {result.stderr!r}")

        def reject(case, streams=payload, manifest=metadata):
            body = streams + manifest
            header = geo.HEADER.pack(magic, version, geo.HEADER.size + len(streams),
                                     hashlib.sha256(body).digest())
            pack.write_bytes(header + body)
            run(case)

        run("valid pack", payload)
        for path, data in zip(sources, inputs, strict=True):
            stale = bytearray(data)
            stale[-1] ^= 1
            path.write_bytes(stale)
            run(f"stale {path.name}")
            path.write_bytes(data)

        pack.write_bytes(geo.HEADER.pack(magic, version + 1, offset, digest) + payload + metadata)
        run("unsupported version")
        corrupt = bytearray(raw)
        corrupt[tie["vb"]] ^= 1
        pack.write_bytes(corrupt)
        run("corrupt payload")

        for case, field, value in (
            ("out-of-range vertex buffer", "vb", offset),
            ("overlapping UV buffer", "uv", tie["vb"]),
            ("wrong stride", "stride", geo.SHRUB.size),
            ("unknown kind", "kind", "invalid"),
            ("wrong scale length", "scale", [1.0]),
            ("misaligned class pointer", "owner", tie["owner"] + 1),
            ("primitive outside table", "primitive", 0),
            ("index past section", "source_index", 10),
            ("vertex past section", "source_vertex", 90),
            ("UV past section", "source_uv", 136),
        ):
            manifest = json.loads(metadata)
            manifest["entries"][0][field] = value
            reject(case, manifest=json.dumps(manifest, separators=(",", ":"), sort_keys=True).encode())
        reject("truncated manifest", manifest=metadata[:-1])
        streams = bytearray(payload)
        struct.pack_into("<I", streams, tie["ib"] - geo.HEADER.size, tie["vertices"])
        reject("index equal to vertex count", streams=streams)
        struct.pack_into("<I", streams, tie["ib"] - geo.HEADER.size, 1)
        reject("valid index not from source", streams=streams)
        for field in ("vb", "uv"):
            streams = bytearray(payload)
            streams[tie[field] - geo.HEADER.size] ^= 1
            reject("modified " + field, streams=streams)

        def mapping(summary, coverage=None):
            geo.build(pack, inputs)
            data = b"".join(struct.pack("<I", len(src)) + src for src in inputs)
            result = subprocess.run([exe, pack, "--mapping"], input=data, capture_output=True,
                                    timeout=15, check=True)
            guest = subprocess.run([exe, pack, "--guest-mapping"], input=data, capture_output=True,
                                   timeout=15, check=True)
            if guest.stdout != result.stdout:
                raise AssertionError("guest-order mapping differs from decoded pack")
            if result.stdout.splitlines()[-1] != summary:
                raise AssertionError(result.stdout)
            if coverage and coverage not in result.stdout.splitlines():
                raise AssertionError(result.stdout)

        mapping(b"unique=3 ambiguous=0")
        # Give the Tie and Moby identical bytes without sharing their IDs.
        inputs[0][192 + 16] = 0
        inputs[2][66:72] = inputs[1][272:278]
        mapping(b"unique=1 ambiguous=2")

        inputs = large_fixture()
        mapping(b"unique=3 ambiguous=0", b"index-cap=1->3 unique-within-cap=1->3")
        for path, data in zip(sources, inputs, strict=True):
            path.write_bytes(data)
        large = pack.read_bytes()
        _, _, end, _ = geo.HEADER.unpack_from(large)
        manifest = large[end:]
        streams = bytearray(large[geo.HEADER.size:end])
        run("large streams", streams)
        row = json.loads(manifest)["entries"][0]
        last = row["ib"] - geo.HEADER.size + 4 * (row["indices"] - 1)
        struct.pack_into("<I", streams, last, 2)
        reject("in-range final Tie index not from source", streams, manifest)

        struct.pack_into(">H", inputs[2], len(inputs[2]) - 2, 1)
        mapping(b"unique=1 ambiguous=2", b"index-cap=1->3 unique-within-cap=1->1")

        # The last 256-word chunk must spill the staged prefix to direct output.
        inputs = large_fixture(11008)
        mapping(b"unique=3 ambiguous=0", b"index-cap=1->1 unique-within-cap=1->1")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit(f"usage: {sys.argv[0]} <path-to-cli>")
    main(Path(sys.argv[1]).resolve())
