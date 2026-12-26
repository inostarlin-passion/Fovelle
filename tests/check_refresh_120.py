#!/usr/bin/env python3
"""Check entire 120 Hz foreground traces, including startup and every reversal.

Run testInteractionCadence with FOVELLE_CADENCE_FILE, FOVELLE_CADENCE_CASE,
FOVELLE_CADENCE_WINDOW=1 and FOVELLE_CADENCE_WIDTH. Use one prefix per batch
and files PREFIX-{sdr,hdr,svg,eps,large}-{pan,zoom}.log. Never mix retries.
"""
import argparse
import json
from pathlib import Path
import re


SIZES = {'sdr': [4616, 2924], 'hdr': [8064, 6048], 'large': [31623, 23074],
         'svg': [119, 40], 'eps': [120, 40]}


def series(times, count):
    delta = [b - a for a, b in zip(times, times[1:])]
    # Compare integer microseconds to exactly 1/120 s. A count alone misses
    # a repeated frame followed by two changes during one display interval.
    gaps = [i for i, dt in enumerate(delta) if dt * 120 >= 1_500_000]
    phase = [i for i, t in enumerate(times)
             if abs((t - times[0]) * 120 - i * 1_000_000) >= 500_000]
    hz = len(delta) * 1e6 / sum(delta) if sum(delta) > 0 else 0
    return dict(count=len(times), hz=round(hz, 3), max_us=max(delta, default=None),
                first_us=times[0] if times else None, gaps=gaps,
                first_phase_error=next(iter(phase), None),
                passed=len(times) == count and all(t > 0 for t in delta)
                and not gaps and not phase and 119.5 <= hz <= 120.5)


def evaluate(row, kind, action, count, width, run):
    observed = row['changes']
    drive = series(row['targets'], count)
    screen = series(observed, count)
    window = series(row.get('window', []), count)
    cost = row['input_us']
    arrivals = row['arrivals']
    updates = row['paintMoves'] if kind in ('svg', 'eps') else row['writes']
    samples = row['samples']
    conditions = {
        'workload': row['mode'] == action and row['run'] == run and row['width'] == width
                    and row['backend'] == ('sdr' if kind == 'large' else kind),
        'measured': not row.get('profileOnly', False) and bool(samples)
                    and [t for t, status in samples if status == 0] == observed,
        'input': len(arrivals) == len(cost) == count and arrivals[0] == 0
                 and all(b > a for a, b in zip(arrivals, arrivals[1:]))
                 and min(cost) >= 0 and max(cost) * 120 < 1_000_000,
        'moves': row['moves'] == count,
        'updates': updates == count,
        'driver': drive['passed'],
        'startup': bool(observed) and 0 < observed[0] <= 25500,
        'screen': screen['passed'],
        # The separate window stream uses a different sampling clock. Verify
        # the count, but do not treat its timestamps as physical VSYNCs.
        'window_count': window['count'] == count,
    }
    return dict(passed=all(conditions.values()), failed=[k for k, v in conditions.items() if not v],
                moves=row['moves'], updates=updates, max_input_us=max(cost, default=None),
                drive=drive, screen=screen, window=window)


def check(log, kind, action, count, width):
    rows = [json.loads(line.split(' CADENCE ', 1)[1]) for line in log.splitlines()
            if ' CADENCE ' in line]
    if not re.search(r'Totals: \d+ passed, 0 failed, 0 skipped, 0 blacklisted', log) or len(rows) != 3:
        raise ValueError('expected three complete trials and successful QtTest result')
    match = re.search(r'CADENCE_SOURCE QSize\((\d+), (\d+)\)', log)
    if not match:
        raise ValueError('missing image dimensions')
    size = list(map(int, match.groups()))
    if size != SIZES[kind]:
        raise ValueError(f'unexpected {kind} fixture dimensions {size}')
    if kind == 'hdr':
        hdr = re.search(r'CADENCE_BACKEND "hdr" ([.\d]+) (\d+)', log)
        if not hdr or float(hdr[1]) <= 1 or int(hdr[2]) <= 0:
            raise ValueError('HDR surface or display headroom missing')
    runs = [evaluate(row, kind, action, count, width, i) for i, row in enumerate(rows)]
    return dict(passed=all(r['passed'] for r in runs), size=size, runs=runs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('prefix', type=Path)
    parser.add_argument('--count', type=int, choices=(120, 720), default=120)
    parser.add_argument('--width', type=int, default=1920)
    args = parser.parse_args()
    results = {}
    for kind in ('sdr', 'hdr', 'svg', 'eps', 'large'):
        for action in ('pan', 'zoom'):
            label = f'{kind}-{action}'
            try:
                log = Path(f'{args.prefix}-{label}.log').read_text()
                result = check(log, kind, action, args.count, args.width)
            except (OSError, ValueError, KeyError, TypeError, IndexError) as error:
                result = dict(passed=False, error=str(error))
            results[label] = result
    passed = all(r['passed'] for r in results.values())
    print(json.dumps(dict(passed=passed, count=args.count, width=args.width, cases=results),
                     indent=2))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(main())
