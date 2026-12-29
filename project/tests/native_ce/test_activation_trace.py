"""Parser fixtures only, not evidence from a guest."""
import struct
import unittest

from activation_trace import decode


def fixture():
    x, y, z = struct.unpack(">3I", struct.pack(">3f", 739.74347, 139.034, 72.13441))
    address = 0x1034F3E0
    selected = 65536 + 123 * 144
    return [
        f"store 52 52 {address} 1",
        f"compare 100 {address} 1 1 100 200 300",
        "match 100 200",
        "position 200 1 45",
        f"select 200 268 2 {selected}",
        f"apply 200 {selected} 65536 8192 4096 {x} {y} {z}",
        f"preground 8192 4096 {x} {y} {z}",
        f"adjusted 8192 4096 {x} {y+1} {z}",
        f"returned 200 8192 {x} {y+1} {z}",
        f"compare 300 {address} 2 1 100 200 300",
    ]


def trace(rows):
    return "\n".join(f"[warp] {tag} AAA0 {values}" for tag, values in
                     (row.split(" ", 1) for row in rows))


class Association(unittest.TestCase):
    def test_height_is_separate(self):
        record = decode(trace(fixture()))[8192]
        self.assertNotEqual(record["preground"], record["adjusted"])
        self.assertEqual(record["adjusted"], record["returned"])

    def test_cross_associations_and_missing_events(self):
        rows = fixture()
        raw = trace(rows)
        for old, new in [("52 52", "52 51"), ("match AAA0", "match BBB0"),
                         ("100 200 300", "100 201 300"), ("position AAA0 200 1 45", "position AAA0 200 1 46"),
                         ("268 2", "268 1"), ("8192 4096", "8192 4100"),
                         ("returned AAA0 200 8192", "returned AAA0 200 8196"),
                         ("preground", "adjusted")]:
            with self.subTest(old=old), self.assertRaises(ValueError):
                decode(raw.replace(old, new, 1))
        for i in range(9):
            with self.subTest(missing=i), self.assertRaises(ValueError):
                decode(trace(rows[:i] + rows[i+1:]))
        for extra in ([rows[0]], [rows[2]], rows[4:9]):
            with self.assertRaises(ValueError):
                decode(trace(rows[:9] + extra + rows[9:]))
