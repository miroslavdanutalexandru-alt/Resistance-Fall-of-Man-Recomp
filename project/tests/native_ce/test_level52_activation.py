"""Synthetic contract tests only. These are not guest observations."""
import unittest

from level52_activation import check_warp


class WarpFixture(unittest.TestCase):
    def test_checkpoint_discrimination(self):
        xyz = (739.74347, 139.034, 72.13441)
        chain = [(0x26830C, 52, 0x1034F3E0, 1),
                 (0x237D34, 0x534C, 459, 1, 1), (0x237D40, 0x534C, 0x538C),
                 (0x242144, 0x538C, 355, 1, 45), (0x226450, 0x538C, 45, 123),
                 (0x242734, 0x538C, 0x10000, xyz), (0x2AA3B4, 0x13E80, xyz)]
        check_warp(chain)
        for i, wrong in [(0, (0x26830C, 52, 0x1034F3E0, 0)),
                         (1, (0x237D34, 0x534C, 459, 1, 0)),
                         (2, (0x237D54, 0x534C, 0)),
                         (3, (0x242144, 0x74BC, 355, 1, 46)),
                         (4, (0x226450, 0x538C, 45, 135)),
                         (6, (0x2AA3B4, 0x23E80, xyz)),
                         (6, (0x2AA3B4, 0x13E80, (661.79529, 138.74055, 85.50153)))]:
            with self.subTest(index=i, event=wrong), self.assertRaises(ValueError):
                check_warp(chain[:i] + [wrong] + chain[i+1:])
        with self.assertRaises(ValueError):
            check_warp(chain[:-1])

    def test_second_warp_is_not_checkpoint_one(self):
        xyz = (662.89264, 138.741, 87.95993)
        chain = [(0x26830C, 52, 0x1034F3E0, 2),
                 (0x237D34, 0x7428, 459, 2, 2), (0x237D40, 0x7428, 0x7468),
                 (0x242144, 0x74BC, 355, 1, 46), (0x226450, 0x74BC, 46, 136),
                 (0x242734, 0x74BC, 0x10000, xyz), (0x2AA3B4, 0x13E80, xyz)]
        check_warp(chain, checkpoint=2)
        with self.assertRaises(ValueError):
            check_warp(chain)
