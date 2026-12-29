import struct
import tempfile
import unittest
from pathlib import Path

import r1_geometry as geo


def container(size, sections):
    data = bytearray(size)
    struct.pack_into(">4s4I", data, 0, b"IGHW", 0x10001, len(sections), 128, size)
    for i, row in enumerate(sections):
        struct.pack_into(">4I", data, 32 + 16*i, *row)
    return data


def fixture():
    one = 0x10000001
    main = container(512, [(0x3400, 128, one, 64), (0x3300, 192, one, 32),
                           (0xc700, 224, one, 48), (0xd100, 272, one, 192),
                           (0xd600, 464, 1, 8), (0xdd00, 480, one, 32)])
    struct.pack_into(">I4xH6xIIH", main, 128, 192, 1, 0, 80, 29)
    struct.pack_into(">3f", main, 160, 1, 2, 3)
    struct.pack_into(">H2xI4HB", main, 192, 7, 0, 3, 3, 1, 1, 1)
    struct.pack_into(">III20xH", main, 224, 96, 3, 3, 8)
    struct.pack_into(">4H2xB9xI8xIif", main, 292, 1, 0, 1, 31, 0, 464, 64, 2, 0.5)
    struct.pack_into(">II", main, 464, 480, 1)
    struct.pack_into(">3HBBII", main, 480, 9, 3, 3, 1, 0, 1, 2)
    verts = container(284, [(0x9000, 128, 1, 144), (0x9100, 272, 1, 12)])
    struct.pack_into(">6H", verts, 272, 2, 0, 1, 1, 2, 0)
    struct.pack_into(">2H", verts, 212, 0x3c00, 0x8000)
    struct.pack_into(">4h4B2H", verts, 224, -1, 2, 3, 4, 5, 6, 7, 8, 9, 10)
    tex = bytearray(72)
    struct.pack_into(">3H", tex, 66, 0, 2, 1)
    for data, start in ((verts, 148), (tex, 4)):
        struct.pack_into(">4h2H2I", data, start, -2, 1, 0, 3, 0x7e01, 0x8000, 0x11223344, 5)
    return main, verts, tex


class Geometry(unittest.TestCase):
    def test_unsupported_moby_layout_requires_explicit_scenery_mode(self):
        inputs = fixture()
        inputs[0][302] = 2
        with self.assertRaisesRegex(ValueError, "mesh set count"):
            geo.translate(*inputs)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "scenery.r1geo"
            stats = geo.build(path, inputs, scenery_only=True)
            self.assertEqual(stats["moby_objects_excluded"], 1)
            entries = geo.verify(path, inputs)["entries"]
            self.assertEqual([row["kind"] for row in entries], ["tie", "shrub"])

    def test_streams(self):
        inputs = fixture()
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "level.r1geo"
            stats = geo.build(path, inputs)
            manifest = geo.verify(path, inputs)
            self.assertEqual(manifest["stats"], stats)
            tie, shrub, moby = manifest["entries"]
            raw = path.read_bytes()
            for row, indices in zip((tie, shrub, moby), [(2, 0, 1), (1, 2, 0), (0, 2, 1)]):
                self.assertEqual(struct.unpack_from("<3I", raw, row["ib"]), indices)
            self.assertEqual(tie["scale"], [1, 2, 3])
            self.assertEqual(moby["scale"], [0.5])
            for row in (tie, moby):
                self.assertEqual(raw[row["vb"]:row["vb"]+20],
                                 bytes.fromhex("feff010000000300017e00804433221105000000"))
            self.assertEqual(raw[tie["uv"]:tie["uv"]+4], b"\0\x3c\0\x80")
            self.assertEqual(raw[shrub["vb"]:shrub["vb"]+16],
                             bytes.fromhex("ffff0200030004000506070809000a00"))
            for data in inputs:
                data[-1] ^= 1
                with self.assertRaisesRegex(ValueError, "stale"):
                    geo.verify(path, inputs)
                data[-1] ^= 1
            for offset in (8, tie["vb"]):
                changed = bytearray(raw)
                changed[offset] ^= 1
                path.write_bytes(changed)
                with self.assertRaises(ValueError):
                    geo.verify(path, inputs)

    def test_skip_and_invalid_ranges(self):
        main, verts, tex = fixture()
        main[487] = 1
        verts[272:274] = b"\xff\xff"
        stats, _ = geo.translate(main, verts, tex)
        self.assertEqual(stats["moby_nonrigid_or_animated"], 1)
        self.assertEqual(stats["tie_unsupported_indices"], 1)
        self.assertEqual(stats["shrub"], 1)
        struct.pack_into(">I", main, 128, 193)
        with self.assertRaisesRegex(ValueError, "primitive"):
            geo.translate(main, verts, tex)
        with self.assertRaises(ValueError):
            geo.translate(main, verts[:-1], tex)
