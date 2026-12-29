#!/usr/bin/env python3
"""Report complete FIFO windows from a single York scripted run.log, as JSON."""
import argparse
import json
import math
import re
from pathlib import Path


FIELDS = ('capacity', 'publish', 'state', 'texCopy', 'vsLookup', 'constants',
          'recOther', 'vertexDrain', 'rtWait', 'gpuWait')
COST = re.compile(r'\[fifo-cost\] window=(\d+) frames=(\d+) slots=(\d+) checks=(\d+) ms/frame: '
                  + ' '.join(name + r'=(\d+\.\d+)' for name in FIELDS))
WALKER = re.compile(
    r'\[walker\] ([\d.]+) s, (\d+) frames \([\d.]+ fps\), (\d+) guest draws/frame '
    r'\| ms/frame: busy ([\d.]+) = decode ([\d.]+) \+ texture binds ([\d.]+)'
    r' \+ draw record ([\d.]+) \+ constants ([\d.]+) \+ motion match ([\d.]+)'
    r' \+ vertex copy ([\d.]+) \([\d.]+ records\) \+ label flush ([\d.]+)'
    r' \+ present ([\d.]+) \+ frame end ([\d.]+) \+ vertex-convert wait ([\d.]+)'
    r' \+ render-thread wait ([\d.]+) \+ GPU wait ([\d.]+) \| outside walker ')
START = re.compile(r'\[rfx\] benchmark: measuring for (\d+) s')
END = '[rfx] benchmark (scripted): avg '


def window(cost, walker):
    number, frames, slots, checks = map(int, cost.groups()[:4])
    seconds, wf, draws, busy, *parts = map(float, walker.groups())
    values = dict(zip(FIELDS, map(float, cost.groups()[4:])))
    if not frames or wf != frames or seconds < 5 or not all(map(math.isfinite,
            [seconds, busy, *parts, *values.values()])):
        raise ValueError(f'window {number}: inconsistent timing or frame count')
    # Walker rounds to 0.001 ms, detailed phases to 0.0001. Never sum both
    # the inclusive walker record and its exclusive children.
    record = sum(values[k] for k in (*FIELDS[:5], 'recOther'))
    if (abs(parts[2] - record) > 0.00081 or abs(busy - sum(parts)) > 0.00651 or
            any(abs(parts[i] - values[k]) > 0.00056 for i, k in
                ((3, 'constants'), (9, 'vertexDrain'), (10, 'rtWait'), (11, 'gpuWait')))):
        raise ValueError(f'window {number}: overlapping or inconsistent phase totals')
    values['recordResidual'] = parts[2] - record
    values['otherWalker'] = sum(parts[i] for i in (0, 1, 4, 5, 6, 7, 8))
    values['roundingResidual'] = busy - sum(values.values())
    return number, seconds, frames, slots, checks, frames * int(draws), values


def report(lines):
    duration = pending = None
    finished = anchored = False
    expected = 1
    selected = []
    for line in lines:
        line = line.strip()
        start = START.search(line)
        if start:
            if duration is not None or pending:
                raise ValueError('duplicate start or window straddling start marker')
            duration = int(start[1])
        elif END in line:
            if not duration or finished or pending:
                raise ValueError('unmatched benchmark end or incomplete window')
            finished = True
        elif '[fifo-cost]' in line:
            match = COST.search(line)
            if (pending or not match or match.end() != len(line) or
                    int(match[1]) != expected or expected > 8):
                raise ValueError(f'missing, overlapping or malformed FIFO window {expected}')
            pending = match
        elif expected == 1 and not pending and line.endswith(
                '[walker] on: FIFO walker time per frame by phase every 5 s'):
            continue
        elif '[walker]' in line and expected <= 8:
            match = WALKER.search(line)
            if not pending or not match:
                raise ValueError(f'missing or malformed report pair {expected}')
            row = window(pending, match)
            pending = None
            expected += 1
            if duration and not finished:
                # Only the end of the first interval is known to be in play.
                if anchored:
                    if not row[5]:
                        raise ValueError('no guest draws in measured interval')
                    selected.append(row)
                anchored = True
    if pending or not finished or not selected:
        raise ValueError('no complete measured FIFO coverage or truncated run')
    seconds = sum(row[1] for row in selected)
    if seconds > duration + 0.5 + 0.05 * len(selected):
        raise ValueError('FIFO intervals exceed benchmark duration')
    draws = sum(row[5] for row in selected)
    return {
        'windows': [row[0] for row in selected], 'covered_seconds': seconds,
        'benchmark_seconds': duration, 'frames': sum(row[2] for row in selected),
        'slots': sum(row[3] for row in selected), 'capacity_checks': sum(row[4] for row in selected),
        'estimated_guest_draws': draws,
        'approx_us_per_guest_draw': {
            key: 1000 * sum(row[2] * row[6][key] for row in selected) / draws
            for key in selected[0][6]
        },
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    args = parser.parse_args()
    try:
        with args.log.open(encoding='utf-8', errors='replace') as stream:
            print(json.dumps(report(stream), indent=2, allow_nan=False))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
