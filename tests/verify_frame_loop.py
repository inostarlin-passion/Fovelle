"""Run with Python and z3-solver. Model the strip's integer and real branches."""

from itertools import combinations

from z3 import And, If, Implies, Ints, Not, Or, Reals, Solver, Sum, ToInt, sat, unsat


def prove(name, assumptions, *claims):
    solver = Solver()
    solver.set(timeout=10000)
    solver.add(*assumptions)
    if solver.check() != sat:
        raise RuntimeError(f"{name}: unsatisfied preconditions")
    solver.add(Not(And(*claims)))
    result = solver.check()
    if result != unsat:
        raise RuntimeError(f"{name}: {solver.model() if result == sat else solver.reason_unknown()}")
    print(f"{name}: unsat")


n, i = Ints("n i")
valid = [n >= 2, i >= 0, i < n]


def step(index, delta):
    target = index + delta
    return If(target < 0, n - 1, If(target >= n, 0, target))


for direction in (-1, 1):
    moved = step(i, direction)
    prove(f"key {direction}", valid, moved >= 0, moved < n,
          step(moved, -direction) == i, step(0, -1) == n - 1, step(n - 1, 1) == 0)

# fmod gives a signed remainder with absolute value below n.
rem, x, y = Reals("rem x y")
normalized = If(rem < 0, rem + n, rem)
rounded = ToInt(normalized + 0.5)
anchor = If(rounded == n, 0, rounded)
fraction = normalized - rounded
prove("scroll", [n >= 2, rem > -n, rem < n], normalized >= 0, normalized < n,
      anchor >= 0, anchor < n, fraction >= -0.5, fraction < 0.5,
      Or(normalized == rem, normalized == rem + n))


def shift(t):
    pos = If(t < 0, n + t, t)
    return ToInt(pos + 0.5) - pos


prove("zero crossing in pitches", [n >= 2, x >= -0.5, x < 0, y >= 0, y < 0.5],
      shift(y) - shift(x) == x - y, shift(x) - shift(y) == y - x)


def wrap(t):
    # Every tested offset has magnitude <= n, so one correction suffices.
    return If(t < 0, t + n, If(t >= n, t - n, t))


prove("period", valid, wrap(i + n) == i, wrap(i - n) == i)
for radius in range(1, 5):
    slots = [i]
    claims = []
    for distance in range(1, radius + 1):
        for d in (distance, -distance):
            candidate = wrap(i + d)
            free = And(*[candidate != previous for previous in slots])
            slots.append(If(free, candidate, -1))
            claims.extend([candidate >= 0, candidate < n,
                           free == And(2 * d > -n, 2 * d <= n)])
    for side in (-1, 1):
        edge = wrap(i + side * (radius + 1))
        append = And(*[edge != previous for previous in slots])
        result = slots + [If(append, edge, -1)]
        size = 2 * radius + 2
        prove(f"layout r={radius} edge={side}", valid + [n > radius], *claims,
              edge >= 0, edge < n, append == (n >= size),
              Sum([If(a >= 0, 1, 0) for a in result]) == If(n < size, n, size),
              *[Implies(a >= 0, a != b) for a, b in combinations(result, 2)])

# A stable visible demand has at most ten slots (radius 4 plus one entering).
# Assume each submitted item completes and the viewport/size do not change.
local, remote = Ints("local remote")
first_local = local
first_remote = If(local > 0, 0, remote)
pending = remote - first_remote
prove("visible batch progress", [local >= 0, remote >= 0, local + remote > 0,
                                local + remote <= 10],
      first_local + first_remote > 0, first_local + first_remote <= local + remote,
      Implies(local > 0, first_remote == 0), pending >= 0,
      first_local + first_remote + pending == local + remote,
      Implies(pending > 0, first_local == local))
