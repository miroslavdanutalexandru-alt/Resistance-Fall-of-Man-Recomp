"""Offline screen for native CE P6 captures. Passing warrants review, not proof.

Run: python image_quality.py control-1.ppm control-2.ppm control-3.ppm
Exit 0 for review candidates only, 1 for rejected imagery, 2 for input errors.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import re


def classify(data):
    """Accept only the capture writer's exact P6 format, then assess its pixels."""
    header = re.match(rb"P6\n(\d+) (\d+)\n255\n", data)
    if not header:
        raise ValueError("invalid native P6 header")
    width, height = map(int, header.groups())
    count = width * height
    if not count or len(data) - header.end() != count * 3:
        raise ValueError("invalid dimensions or raster length")

    rgb = iter(memoryview(data)[header.end():])
    # Rounded BT.601 luma. Percentiles keep isolated highlights from
    # manufacturing contrast on an otherwise uniform background.
    hist = Counter((299*r + 587*g + 114*b + 500) // 1000
                   for r, g, b in zip(rgb, rgb, rgb))

    def percentile(percent):
        seen = 0
        for level in sorted(hist):
            seen += hist[level]
            if seen * 100 >= count * percent:
                return level

    mean = sum(y * n for y, n in hist.items()) / count
    visible = sum(n for y, n in hist.items() if y > 16)
    low, high = percentile(5), percentile(95)
    reasons = []
    if mean < 12:
        reasons.append("near-black")
    if visible * 10 < count:
        reasons.append("sparse-bright" if visible else "no-visible-pixels")
    if high - low < 16:
        reasons.append("flat")
    return dict(width=width, height=height, mean_luma=mean, p05=low, p95=high,
                max_luma=max(hist), pixels_above_16=visible,
                visible_fraction=visible / count, reasons=reasons,
                verdict="reject" if reasons else "review")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("images", nargs="+", type=Path)
    status = 0
    for path in parser.parse_args(argv).images:
        try:
            result = classify(path.read_bytes())
        except (OSError, ValueError) as exc:
            result = dict(verdict="input-error", error=str(exc))
            status = 2
        else:
            if result["reasons"]:
                status = max(status, 1)
        print(json.dumps(dict(path=str(path), **result)))
    return status


if __name__ == "__main__":
    raise SystemExit(main())
