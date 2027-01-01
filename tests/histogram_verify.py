"""Reproduce the histogram proofs. Requires z3-solver and numpy."""
import argparse
from pathlib import Path
import re

import numpy as np
import z3 as z


def prove(label, counterexample, expected=z.unsat):
    solver = z.Solver()
    solver.add(counterexample)
    actual = solver.check()
    print(label, actual)
    if actual != expected:
        raise AssertionError(solver)


def constraints():
    r, g, b = z.Reals("r g b")
    y = (2126*r + 7152*g + 722*b) / 10000
    unit = z.And(*[z.And(v >= 0, v <= 1) for v in (r, g, b)])
    prove("linear Y", z.And(unit, z.Or(y < 0, y > 1, z.And(r == g, g == b, y != r))))
    u, k = z.Ints("u k")
    q = (u + 128) / 257
    prove("RGB rounding", z.And(0 <= u, u <= 65535,
          z.Or(q < 0, q > 255, q != (510*u+65535)/131070, z.And(u == 257*k, q != k))))
    # A single LUT interval cannot contain two thresholds.
    low, high, a, b = z.Reals("low high a b")
    prove("one threshold", z.And(high-low == z.RealVal(1)/65535, low <= a, a <= b, b <= high,
                                 b-a >= z.RealVal(1)/(255*z.RealVal("12.92"))))
    hits, rest, n, skipped, alpha = z.Ints("hits rest n skipped alpha")
    d = z.If(alpha > 0, 1, 0)
    prove("mass step", z.And(hits >= 0, rest >= 0, skipped >= 0, hits+rest == n,
          n+skipped < (2**31-1)**2, alpha >= 0, alpha <= 65535,
          z.Or(hits+d+rest != n+d, n+d+skipped+1-d != n+skipped+1,
               hits+d >= 2**64, n+d >= 2**64, skipped+1-d >= 2**64)))
    x, width, i = z.Reals("x width i")
    prove("bin hit", z.And(width >= 256, 0 <= i, i < 256, i*width <= 256*x,
          256*x < (i+1)*width, z.Or(256*x/width < i, 256*x/width >= i+1)))
    origin, start, length, extent, p = z.Ints("origin start length extent p")
    prove("tile offset", z.And(start >= origin, length > 0, start+length <= origin+extent,
          start <= p, p < start+length, z.Or(p-origin < 0, p-origin >= extent)))
    # Pointwise induction for region subtraction, including overlapping borders.
    left, visits, take = z.Ints("left visits take")
    prove("core partition", z.And(visits >= 0, left >= 0, left+visits == 1, take >= 0,
          take <= left, z.Or(visits+take > 1, z.And(left-take == 0, visits+take != 1))))
    e, job, current, source, shown, displayed = z.Ints("e job current source shown displayed")
    visible, reset, done, next_visible = z.Bools("visible reset done next_visible")

    def invariant(epoch, key, v, result, result_key):
        return z.Or(result == -1, z.And(v, epoch == result, key == result_key))

    def stale(guard):
        accepted = z.And(visible, done, guard)
        new_epoch = z.If(reset, e+1, e)
        new_key = z.If(reset, source, current)
        new_visible = z.If(reset, next_visible, visible)
        result = z.If(reset, -1, z.If(accepted, job, shown))
        result_key = z.If(accepted, source, displayed)
        return z.And(e >= 0, job >= 0, job <= e,
                     invariant(e, current, visible, shown, displayed),
                     z.Not(invariant(new_epoch, new_key, new_visible, result, result_key)))

    prove("without epoch", stale(source == current), z.sat)
    prove("without key", stale(job == e), z.sat)
    prove("publication step", stale(z.And(source == current, job == e)))
    prove("nonblack endpoint", z.And(0 < u, u <= 10, 2126*u < 5000), z.sat)


def window_and_memory():
    # A new owner has no open request. A change of focus only gates display.
    saved, wanted, eligible, toggle, fresh = z.Bools("saved wanted eligible toggle fresh")

    def next_request(initial):
        return z.If(fresh, initial, z.Xor(wanted, toggle))

    prove("legacy reopen", z.And(fresh, eligible, next_request(saved)), z.sat)
    request = next_request(False)
    prove("window-local request", z.Or(z.And(fresh, eligible, request),
          z.And(z.Not(fresh), z.Not(toggle), request != wanted),
          z.And(z.Not(fresh), toggle, request == wanted)))

    # Qt 6.11.2 QWidget::winId forces native siblings when the peer is missing.
    # Model only the new obstruction caused by the panel, with an intact canvas.
    peer, force, siblings, above, frame = z.Bools("peer force siblings above frame")
    promoted = z.And(force, z.Not(peer), siblings)
    covered = z.And(promoted, above)
    intact = z.And(frame, z.Not(covered))
    prove("early winId obstruction", z.And(frame, force, z.Not(peer), z.Not(intact)), z.sat)
    prove("existing peer lookup", z.And(frame, z.Not(force), z.Not(intact)))

    used, limit, edge = z.Ints("used limit edge")
    pressure = z.Bool("pressure")
    maximum = 2**64 - 1
    room = z.If(z.Or(pressure, used >= limit), 0, limit - used)
    sizes = (512, 256, 128, 64, 32)
    domain = z.And(used >= 0, used <= maximum, limit >= 0, limit <= maximum,
                   z.Or(*[edge == e for e in sizes]), z.Implies(pressure, edge <= 128))
    scratch = 2**20 + 48 * edge * edge
    fits = scratch <= maximum - used
    speculative = z.And(fits, scratch <= room)
    prove("legacy false refusal", z.And(domain, used == limit, z.Not(pressure),
          fits, z.Not(speculative)), z.sat)
    prove("foreground budget", z.And(domain, used + scratch <= maximum,
          z.Or(z.Not(fits), scratch > 13 * 2**20, scratch <= 0,
               z.And(pressure, scratch > 7 * 2**18))))
    prove("overflow or lease imbalance", z.And(domain, fits,
          z.Or(used + scratch > maximum, used + scratch - scratch != used)))
    prove("prefetch at zero", z.And(domain, room == 0, speculative))

    # One-dimensional half-open blocks. Cartesian products cover the image.
    width, start, point, block = z.Ints("width start point block")
    step = z.If(edge < width - start, edge, width - start)
    end = start + step
    prove("scan progress", z.And(domain, start >= 0, start < width, width < 2**31,
          z.Or(end <= start, end > width, step > edge, z.And(end < width, step != edge))))
    for e in sizes:
        index = point / e  # Integer division in Z3.
        contains = z.And(block >= 0, block*e <= point, point < block*e + e, point < width)
        prove(f"unique block {e}", z.And(0 <= point, point < width, width < 2**31,
              z.Xor(contains, block == index)))


def interaction_and_preload():
    # Stable focus and UI events. An explicit value action supplies a bin.
    focus, pinned, ready = z.Bools("focus pinned ready")
    transient, value, event = z.Ints("transient value event")
    valid = z.And(ready, -1 <= transient, transient < 256, 0 <= value, value < 256)
    legacy = z.If(z.Or(focus, pinned), value, -1)
    prove("legacy unwanted line", z.And(valid, focus, z.Not(pinned), transient == -1,
          value == 128, legacy >= 0), z.sat)
    # 0 focus-in, 1 leave, 2 focus-out, 3 option change, 4 new data.
    next_bin = z.If(event == 0, transient, -1)
    selected = z.If(z.And(pinned, event != 4), value, next_bin)
    prove("passive cursor transition", z.And(valid, 0 <= event, event <= 4,
          z.Or(z.And(z.Not(pinned), z.Or(event != 0, transient < 0), selected >= 0),
               z.And(pinned, event != 4, selected != value), z.And(event == 4, selected >= 0))))

    app, owner, tool, same, shown = z.Bools("app owner tool same shown")
    owned_tool = z.And(tool, same, shown)
    # 'tool' is the window obtained after following any popup parents.
    hdr = z.And(app, z.Or(owner, owned_tool))
    prove("legacy tool dims", z.And(app, owned_tool, z.Not(owner)), z.sat)
    prove("HDR focus boundary", z.Or(z.And(app, owned_tool, z.Not(hdr)),
          z.And(z.Not(app), hdr), z.And(z.Not(owner), z.Not(same), hdr)))

    physical, used, peak = z.Ints("physical used peak")
    pressure = z.Bool("memory_pressure")
    mib = 2**20

    def budget(divisor, cap):
        raw = physical / divisor
        return z.If(raw < 256*mib, 256*mib, z.If(raw > cap*mib, cap*mib, raw))

    old, new = budget(8, 2048), budget(5, 4096)
    domain = z.And(physical > 0, used >= 0, peak > 0)
    admitted = z.And(z.Not(pressure), peak <= new - used)
    previous = z.And(z.Not(pressure), 2*peak <= old - used)
    prove("newly admissible neighbor", z.And(domain, physical == 36*1024*mib,
          used == 0, peak == 1536*mib, admitted, z.Not(previous)), z.sat)
    prove("preload safety and inclusion", z.And(domain,
          z.Or(new < old, new > 4096*mib, z.And(previous, z.Not(admitted)),
               z.And(admitted, z.Or(pressure, used + peak > new)))))
    # Idealized delay-only speedup. Actual wall time is checked separately.
    cost = z.Real("other_cost_ms")
    for old_ms, new_ms in [(1000, 80), (500, 100)]:
        prove(f"delay threshold {new_ms}", z.And(cost >= 0, cost < old_ms - 2*new_ms,
              cost + old_ms <= 2*(cost + new_ms)))


def numeric():
    def decode(s):
        return np.where(s <= .04045, s/12.92, ((s+.055)/1.055)**2.4)

    def reference(y):
        s = np.where(y <= .0031308, 12.92*y, 1.055*y**(1/2.4)-.055)
        return np.floor(255*s+.5)

    boundaries = decode((np.arange(255)+.5)/255)
    levels = np.arange(65536)/65535
    lower = np.searchsorted(boundaries, levels, side="right")
    assert np.diff(boundaries).min() >= 1/(255*12.92)-1e-16
    thresholds = np.append(boundaries, np.inf)

    def fast(y):
        index = lower[(65535*y).astype(int)]
        return index + (thresholds[index] <= y)

    gray = decode(levels)
    assert np.array_equal(fast(gray), (np.arange(65536)+128)//257)
    linear = gray[::257]
    for r in linear:
        y = (2126*r + 7152*linear[:, None] + 722*linear) / 10000
        assert np.array_equal(fast(y), reference(y))
    print("RGB8 individual triples: 16777216; gray16: 65536; differences: 0")


def coverage(folder):
    def edges(file, start, end):
        for line in (folder/file).read_text().splitlines():
            row = re.match(r"^\| ("+start+r") \|", line)
            if row:
                for target in re.findall(end, line):
                    yield row[1], target

    forward = set(edges("design_doc.md", r"A[1-6]", r"T\d\d"))
    reverse = {(a, t) for t, a in edges("test_plan.md", r"T\d\d", r"A[1-6]")}
    assert forward == reverse, forward ^ reverse
    assert {a for a, _ in forward} == {f"A{i}" for i in range(1, 7)}
    assert {t for _, t in forward} == {f"T{i:02}" for i in range(1, 13)}
    assert len(forward) == 17
    print("A -> T == reverse(T -> A):", len(forward), "edges")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--reports", type=Path)
    args = parser.parse_args()
    print("z3", z.get_version_string(), "numpy", np.__version__)
    constraints()
    window_and_memory()
    interaction_and_preload()
    numeric()
    if args.reports:
        coverage(args.reports)
