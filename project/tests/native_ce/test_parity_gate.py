import unittest

import parity_gate as parity


class ParityTests(unittest.TestCase):
    def test_progression_requires_contiguous_frames_and_checkpoint(self):
        log = ('[ppu] argv[2] @0x10 = "-checkpoint"\n[ppu] argv[3] @0x20 = "2"\n'
               '[rfx] benchmark: measuring for 6 s\n[rfx] level: level40\n[rfx] benchmark (scripted):')
        summary = "mode scripted\nlevel Playing (level40) - Medium\nseconds 6.0\nframes 3\n"
        frames = "frame,t_ms,frame_ms\n0,2000.000,2000.000\n1,4000.000,2000.000\n2,6000.000,2000.000\n"
        self.assertEqual(parity.progression(log, summary, frames), 3)
        for old, new in (('"2"', '"1"'), ("level40", "level30"), ("scripted", "hotkey"),
                         ("frames 3", "frames 4"), ("1,4000", "2,4000"),
                         ("6000.000", "5999.000"), ("4000.000", "NaN")):
            with self.subTest(old=old), self.assertRaises(RuntimeError):
                parity.progression(*(s.replace(old, new) for s in (log, summary, frames)))

    def test_reference_requires_scene_before_all_hud_quads(self):
        def quad(fp, tex):
            return ["immediate 6276 4 4", f"guest 0 {0x3a0000} 1",
                    f"program {fp} {tex} 1", "issued 363 1 0"]

        scene = quad(0x1643041, 0x740000)
        hud = quad(0x1640001, 0x1291900)
        chain = scene + hud * 68
        parity.immediate_chain(chain)
        for bad in (chain[:-4], hud * 68 + scene, ["immediate 5384 4 4"] + chain[1:],
                    ["immediate 6276 4 0"] + chain[1:], chain[:-1] + ["pending 363 1 0"]):
            with self.assertRaises(RuntimeError):
                parity.immediate_chain(bad)
