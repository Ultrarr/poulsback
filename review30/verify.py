# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Read the VAIO logs from this directory, with no network or GPU access."""
import json
import math
import statistics
import sys
from pathlib import Path

D = Path(__file__).resolve().parent
median = statistics.median
libs = {}


def rows(name, event='result'):
    data = [json.loads(line) for line in (D / (name + '.jsonl')).read_text().splitlines()]
    begin, end = data[0], data[-1]
    assert begin['event'] == 'begin' and end['event'] == 'restored'
    assert (end['xf'], end['mode'], str(end['debug'])) == ('true', '1600x768', '0')
    cfg = begin.get('config') or begin['cfg']
    assert cfg['debug'] == 0
    for build, lib in cfg['libs'].items():
        assert libs.setdefault(build, lib) == lib
    assert all(d['event'] in ('cool', 'ready', event) for d in data[1:-1])
    runs = [d for d in data if d['event'] == event]
    if event == 'result':
        assert len(runs) == len(cfg['cases'])
        for d, case in zip(runs, cfg['cases']):
            if 'case' in d:
                assert d['case'] == case and 'SGX535' in d['renderer']
            else:
                assert [d['game'], d['rt'], d['intervals'] + 200] == case
                assert d['loaded'] and d['sgx'] and d['mode'] == '1600x768'
                assert d['intervals'] == len(d['gaps']) and min(d['gaps']) > 0
                assert math.isclose(d['fps'], 1e9 / statistics.mean(d['gaps']))
    return runs


def pixels(name):
    data = rows(name + '-pixels')
    assert len(data) == 18
    assert len({tuple(r['case'][:-1]) for r in data}) == 9
    for a, b in zip(data[::2], data[1::2]):
        assert a['case'][:3] == ['rgba8', 256, 256]
        assert a['case'][:-1] == b['case'][:-1]
        assert a['case'][-1] == 'main' and b['case'][-1] == name
        assert a['uniformity'] == b['uniformity'] == 0
        assert len(bytes.fromhex(a['samples'])) == 32 * 32 * 4
        assert a['samples'] == b['samples'], (name, a['case'][3])
    print(name, 'identical RGBA8 pixels:', len(data) // 2 * 256 * 256)


def timing(name):
    groups = {}
    for r in rows(name + '-speed'):
        case = r['case']
        assert case[:3] == ['window', 1600, 768] and r['frames'] > 0 and r['warm'] >= 4
        assert r['bits'][:3] == [8, 8, 8] and max(r['err']) <= 1
        assert math.isclose((r['t1'] - r['t0']) / 1e6 / r['frames'], r['ms'], abs_tol=1e-6)
        groups.setdefault(tuple(case[3:5]), []).append(r)
    assert set(groups) == {
        'blend': {('flat', 4), ('alpha', 4), ('add', 4)},
        'rgb': {('old', 1), ('xy4', 1)},
        'grid': {('mad22', 1), ('mad22', 32), ('mad3', 32)},
        'sparse': {('mad40', 32), ('mad22', 32), ('mad3', 32)},
    }[name]
    for key, block in groups.items():
        other = 'box' if name in ('grid', 'sparse') else name
        assert [r['case'][-1] for r in block] == ['main', other, other, 'main'] * 2
        if name in ('grid', 'sparse'):
            assert len({(r['first'], r['last']) for r in block}) == 1
        a, b = [[r['ms'] for r in block if r['case'][-1] == v] for v in ('main', other)]
        gains = [100 * (x / y - 1) for x, y in zip(a, b)]
        print(name, *key, 'ms %.4f -> %.4f, FPS %+.2f%%, wins %d/4, range %+.2f to %+.2f%%' %
              (median(a), median(b), 100 * (median(a) / median(b) - 1),
               sum(x > 0 for x in gains), min(gains), max(gains)))


def games(name):
    data = rows(name)
    order = ['main', 'holds', 'packed', 'pages']
    rotated = order[2:] + order[:2]
    if name == 'texture':
        assert [r['rt'] for r in data] == order + order[::-1]
        assert all(r['game'] == 'oa' and r['intervals'] == 700 for r in data)
        compare('oa', data, order)
    elif name == 'doom':
        pair = ['main', 'packed']
        assert [r['rt'] for r in data] == (pair + pair[::-1] + pair[::-1] + pair) * 2
        assert all(r['game'] == 'doom' and r['intervals'] == 350 for r in data)
        compare('doom-repeat', data, pair)
        first = [r for r in rows('controls') if r['game'] == 'doom' and r['rt'] in pair]
        assert len(first) == 4
        compare('doom-all', first + data, pair)
    else:
        assert [r['rt'] for r in data] == order + order[::-1] + rotated + rotated[::-1] + order[::-1] + order
        assert [r['game'] for r in data] == ['q'] * 16 + ['doom'] * 8
        assert all(r['intervals'] == 350 for r in data)
        compare('q', data[:16], order)
        compare('doom', data[16:], order)


def compare(game, data, order):
    baseline = None
    for rt in order:
        gaps = [r['gaps'] for r in data if r['rt'] == rt]
        fps = [1e9 * len(g) / sum(g) for g in gaps]
        p99 = [sorted(g)[math.ceil(.99 * len(g)) - 1] / 1e6 for g in gaps]
        if baseline is None:
            baseline = fps
            tail = p99
        gains = [round(100 * (f / b - 1), 2) for f, b in zip(fps, baseline)]
        print(game, rt, 'FPS %.3f (%+.2f%%), p99 %.3f ms (%+.2f%%)' %
              (median(fps), 100 * (median(fps) / median(baseline) - 1),
               median(p99), 100 * (median(p99) / median(tail) - 1)),
              'paired FPS %', gains, 'over 40 ms', sum(x > 40000000 for g in gaps for x in g),
              'over 100 ms', sum(x > 100000000 for g in gaps for x in g))


def frames():
    data = rows('frames', 'run')
    assert [r['build'] for r in data] == ['main', 'holds', 'packed', 'box']
    for r in data:
        assert len(r['frames']) == 360 and r['frames'] == data[0]['frames']
        assert r['rc'] == 0 and r['counts']['frame'] == 360
        assert r['counts']['vertices_gpu'] == 44843016
        assert r['rgb'] == data[0]['rgb'] and not any(r['skips'].values()) and not r['errors']
        print(r['build'], '360 matching RGB frames', r['rgb'], r['counts'])


if __name__ == '__main__':
    if not __debug__:
        raise SystemExit('Run without -O.')
    for item in sys.argv[1:] or ('blend', 'rgb', 'combo', 'texture', 'controls', 'doom', 'grid', 'sparse', 'frames'):
        if item in ('blend', 'rgb', 'combo'):
            pixels(item)
            if item != 'combo':
                timing(item)
        elif item in ('grid', 'sparse'):
            timing(item)
            diag = rows(item + '-diag')
            assert len(diag) == 6
            for a, b in zip(diag[::2], diag[1::2]):
                assert a['case'][:-1] == b['case'][:-1]
                assert a['case'][-1] == 'main' and b['case'][-1] == 'box'
                assert (a['first'], a['last']) == (b['first'], b['last'])
        elif item in ('texture', 'controls', 'doom'):
            games(item)
        elif item == 'frames':
            frames()
        else:
            raise ValueError(item)
