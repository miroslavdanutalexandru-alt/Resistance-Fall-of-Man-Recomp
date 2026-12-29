import math
import unittest
from unittest.mock import patch

import response
import test_capture


def fixture(mode, motion=True, reverse=True):
    rows = [mode]
    yaw = 3.1
    x = z = 0
    for i in range(241):
        rx = ly = 128 if i else 0
        if mode == "script":
            if 31 <= i <= 60:
                rx = 224
            if 91 <= i <= 120:
                rx = 32
            if 151 <= i <= 210:
                ly = 16
            if i and motion:
                step = (rx - 128) / 4800
                yaw = math.remainder(yaw + (step if reverse else abs(step)), math.tau)
                if ly == 16:
                    x += .03 * math.sin(yaw)
                    z += .03 * math.cos(yaw)
        rows.append(f"{i},{1000+16*i},42,{int(i>0)},{rx},{ly},{yaw},{x},10,{z}")
    return "\n".join(rows)


class ResponseTests(unittest.TestCase):
    def test_wrapped_yaw_and_motion(self):
        turns, distance = response.compare(*(response.samples(fixture(m), m) for m in response.MODES))
        self.assertAlmostEqual(turns[0], .6)
        self.assertAlmostEqual(turns[1], -.6)
        self.assertAlmostEqual(distance, 1.8)

    def test_no_response_or_one_direction(self):
        base = response.samples(fixture("neutral"), "neutral")
        for data in (fixture("script", motion=False), fixture("script", reverse=False)):
            with self.assertRaises(RuntimeError):
                response.compare(base, response.samples(data, "script"))
        active = response.samples(fixture("script"), "script")
        for bad in (active[:151] + [active[150]] * 90, active[:210] + [active[150]] * 31):
            with self.assertRaises(RuntimeError):
                response.compare(base, bad)
        with self.assertRaises(RuntimeError):
            response.compare(active, active)

    def test_incomplete_or_corrupt_report(self):
        data = fixture("script")
        for bad in (data.rsplit("\n", 1)[0], data.replace(",1,224,", ",0,224,", 1),
                    data.replace(",1,224,", ",1,128,", 1), data.replace(",42,", ",43,", 1),
                    data.replace(",10,", ",nan,", 1), data.replace("31,1496,", "31,1480,", 1)):
            with self.assertRaises(RuntimeError):
                response.samples(bad, "script")

    def test_no_unapproved_pair(self):
        with patch.object(response, "arm") as arm:
            with self.assertRaises(RuntimeError):
                response.capture_pair(["0" * 64] * 4)
            arm.assert_not_called()

    def test_failure_restores_private_saves(self):
        fake = test_capture.CaptureTests()
        self.addCleanup(fake.doCleanups)
        fake.setUp()
        def fail(argv, **kwargs):
            self.assertIn('RFOM_SAVE_DIR="$pwd\\saves"', argv[-1])
            self.assertEqual(kwargs["env"]["R1_RESPONSE"], "neutral")
            (kwargs["cwd"] / "saves" / "slot00").write_bytes(b"changed")
            raise RuntimeError("mock timeout")

        fake.child.side_effect = fail
        with patch.object(response, "INPUTS", response.gate.INPUTS), patch.object(response, "preflight"):
            with self.assertRaisesRegex(RuntimeError, "mock timeout"):
                response.capture_pair(fake.approved)
        fake.child.assert_called_once()
        stage, = fake.root.glob("ce-response-*")
        for path in (stage / "saves", stage / "backup", fake.original):
            response.gate.verify_saves(path)
