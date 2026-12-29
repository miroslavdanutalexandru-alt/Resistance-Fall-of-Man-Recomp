import unittest

from york_fifo_report import report


START = '[rfx] benchmark: measuring for 35 s'
END = '[rfx] benchmark (scripted): avg 80.97 fps'


def pair(n, frames=1, draws=1):
    # Synthetic walker clock: 100 ticks over five seconds, nested VS wait.
    ms = 50 / frames
    ticks = (10, 16, 26, 12, 13, 0, 9, 0, 14, 0)
    keys = 'capacity publish state texCopy vsLookup constants recOther vertexDrain rtWait gpuWait'
    detail = ' '.join(f'{key}={t * ms:.4f}' for key, t in zip(keys.split(), ticks))
    return [
        f'[fifo-cost] window={n} frames={frames} slots=1 checks=1 ms/frame: {detail}',
        f'[walker] 5.0 s, {frames} frames ({frames / 5:.1f} fps), {draws} guest draws/frame '
        f'| ms/frame: busy {100 * ms:.3f} = decode 0.000 + texture binds 0.000'
        f' + draw record {86 * ms:.3f} + constants 0.000 + motion match 0.000'
        ' + vertex copy 0.000 (0 records) + label flush 0.000 + present 0.000'
        f' + frame end 0.000 + vertex-convert wait 0.000 + render-thread wait {14 * ms:.3f}'
        ' + GPU wait 0.000 | outside walker 0.000 | render-thread motion match 0.000',
    ]


class YorkFifoTest(unittest.TestCase):
    def test_clock_cutoff_and_exclusive_costs(self):
        lines = ['[walker] on: FIFO walker time per frame by phase every 5 s', *pair(1), START]
        for n in range(2, 9):
            lines.extend(pair(n))
        result = report([*lines, END, pair(9)[1], pair(10)[1]])
        self.assertEqual(result['windows'], list(range(3, 9)))
        costs = result['approx_us_per_guest_draw']
        self.assertEqual(costs['state'], 1300000)
        self.assertEqual(costs['vsLookup'], 650000)
        self.assertEqual(costs['rtWait'], 700000)
        self.assertEqual(sum(costs.values()), 5000000)

    def test_frame_weighting_and_boundary(self):
        result = report([START, *pair(1), *pair(2, 2, 3), *pair(3, 1, 4), END, *pair(4)])
        self.assertEqual(result['estimated_guest_draws'], 10)
        self.assertEqual(result['approx_us_per_guest_draw']['publish'], 160000)

    def test_invalid_coverage(self):
        cost, walker = pair(2)
        for lines in ([*pair(1), START, END], [START, *pair(1), END],
                      [START, *pair(1), *pair(3), END], [START, *pair(1), *pair(1), END],
                      [START, *pair(1), cost, cost, walker, END],
                      [START, *pair(1), cost, END], [START, *pair(1), walker, END],
                      [START, *pair(1), *pair(2)], [START, *pair(1), *pair(2, 1, 0), END],
                      [START, *pair(1), cost, walker.replace('1 frames', '2 frames'), END],
                      [START, *pair(1), cost.replace('state=1300', 'state=2000'), walker, END],
                      [START.replace('35', '4'), *pair(1), *pair(2), END]):
            with self.subTest(lines=lines), self.assertRaises(ValueError):
                report(lines)


if __name__ == '__main__':
    unittest.main()
