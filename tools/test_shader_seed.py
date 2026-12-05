#!/usr/bin/env python3
"""tools/shader_seed.py: recorded pipelines -> shared shader list (identifiers only)."""
import os
import struct
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO, 'tools'))
import shader_seed as ss  # noqa: E402

HERE = os.path.join(REPO, 'tools', 'test_shader_seed_work')


def rec(vs, ps, blend=0):
    return (struct.pack('<QQII', vs, ps, 28, blend) + bytes(ss.REC_LEN - 24)).hex().upper()


def write(name, text):
    p = os.path.join(HERE, name)
    with open(p, 'w', newline='\n') as f:
        f.write(text)
    return p


def test_merge_dedups_and_keeps_first_level():
    os.makedirs(HERE, exist_ok=True)
    try:
        a = write('a.txt', ss.HEADER + '\n# c\ngame level20 87 %s\ngame level20 87 %s\n' % (rec(1, 2), rec(1, 3)))
        b = write('b.txt', ss.HEADER + '\ngame level21 87 %s\nfe frontend 87 %s\ngame level21 85 %s\n'
                  % (rec(1, 2), rec(1, 2), rec(1, 2)))
        seed = os.path.join(HERE, 'seed.txt')
        assert ss.main(['merge', a, b, '--seed', seed, '--scan', os.path.join(HERE, 'none')]) == 0
        got = ss.read_list(seed, True)
        assert len(got) == 4   # same record in another program or for other caps stays separate
        assert ('game', 'level20', '87', rec(1, 2)) in got and ('game', 'level21', '87', rec(1, 2)) not in got
        assert ss.main(['merge', b, '--seed', seed, '--scan', os.path.join(HERE, 'none')]) == 0
        assert len(ss.read_list(seed, True)) == 4
        scan = write('scan.txt', 'H %016X.hlsl\nD %016X.dxbc\nD %016X.dxbc\n' % (1, 1, 2))
        cov = ss.coverage(got, ss.scan_keys(scan))
        assert cov['game'] == (2, 3) and cov['fe'] == (1, 1)
    finally:
        for f in os.listdir(HERE):
            os.remove(os.path.join(HERE, f))
        os.rmdir(HERE)


def test_rejects_anything_but_records():
    os.makedirs(HERE, exist_ok=True)
    try:
        for bad in ('float4 main() : SV_Target { return 0; }\n', 'game level20 87 %s extra\n' % rec(1, 2),
                    'game level20 87 %s\n' % rec(0, 2)):
            p = write('bad.txt', ss.HEADER + '\n' + bad)
            try:
                ss.read_list(p, False)
                raise AssertionError('accepted: %r' % bad)
            except ss.ListError:
                pass
    finally:
        for f in os.listdir(HERE):
            os.remove(os.path.join(HERE, f))
        os.rmdir(HERE)


if __name__ == '__main__':
    test_merge_dedups_and_keeps_first_level()
    test_rejects_anything_but_records()
    print('ok')
