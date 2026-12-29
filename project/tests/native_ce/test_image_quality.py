"""Synthetic, in-memory tests; no capture gate or game needed."""
from contextlib import redirect_stdout
import io
import json
from pathlib import Path
import unittest
from unittest.mock import patch

import image_quality as quality


def ppm(levels):
    return b"P6\n10 10\n255\n" + b"".join(bytes([y]) * 3 for y in levels)


class ImageQualityTests(unittest.TestCase):
    def test_dark_but_nonuniform(self):
        result = quality.classify(ppm([0, 20] * 50))
        self.assertEqual(result["reasons"], ["near-black"])
        self.assertEqual(result["verdict"], "reject")

    def test_sparse_highlights_despite_wide_contrast(self):
        result = quality.classify(ppm([0] * 92 + [255] * 8))
        self.assertEqual(result["reasons"], ["sparse-bright"])
        self.assertEqual(result["pixels_above_16"], 8)

    def test_flat_bright_and_outliers(self):
        for levels in ([255] * 100, [0] + [125, 128] * 49 + [255]):
            self.assertEqual(quality.classify(ppm(levels))["reasons"], ["flat"])

    def test_review_candidate_preserves_whitespace_pixel(self):
        result = quality.classify(ppm([10, 200] * 50))
        self.assertEqual(result["mean_luma"], 105)
        self.assertEqual(result["verdict"], "review")

    def test_batch_distinguishes_invalid_from_valid_black(self):
        black = ppm([0] * 100)
        output = io.StringIO()
        with patch.object(Path, "read_bytes", side_effect=[black[:-1], black, black + b"x"]):
            with redirect_stdout(output):
                status = quality.main(["short", "black", "long"])
        self.assertEqual(status, 2)
        rows = [json.loads(line) for line in output.getvalue().splitlines()]
        self.assertEqual([row["verdict"] for row in rows],
                         ["input-error", "reject", "input-error"])
        self.assertIn("near-black", rows[1]["reasons"])


if __name__ == "__main__":
    unittest.main()
