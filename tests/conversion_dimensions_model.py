"""Symbolic checks for the dimension editor. Run with Python and z3-solver."""

from z3 import And, Bool, If, Implies, Int, Not, Or, Real, Solver, sat, unsat


def prove(name, domain, claim):
    solver = Solver()
    solver.add(domain)
    if solver.check() != sat:
        raise AssertionError(f"{name}: empty or undecidable domain")
    solver.add(Not(claim))
    status = solver.check()
    if status != unsat:
        raise AssertionError(f"{name}: {solver.model() if status == sat else status}")
    print(f"{name}: sat domain, unsat counterexample")


# Abstract field values: negative for malformed, zero for Auto, positive for valid.
w, h, value = map(Real, ("w", "h", "value"))
locked, driver = Bool("locked"), Bool("widthDrives")


def invariant(x, y, on, horizontal):
    return Implies(on, If(horizontal, y == 0, x == 0))


state = invariant(w, h, locked, driver)
prove("initial", True, invariant(0, 0, True, True))
for axis in (True, False):
    x = value if axis else If(locked, 0, w)
    y = If(locked, 0, h) if axis else value
    prove("edit width" if axis else "edit height", state,
          And(invariant(x, y, locked, axis),
              Implies(And(locked, value == 0), And(x == 0, y == 0)),
              Implies(Not(locked), y == h if axis else x == w)))

# A blocked companion update cannot change the driver. Unlock may materialize
# the placeholder, or leave it empty when the batch has no shared ratio.
primary, other = If(driver, w, h), If(driver, h, w)
fallback = And(primary <= 0, other > 0)
next_driver = If(fallback, Not(driver), driver)
x, y = If(next_driver, w, 0), If(next_driver, 0, h)
prove("relock", Not(locked),
      And(invariant(x, y, True, next_driver),
          Implies(primary > 0, And(next_driver == driver, x + y == primary)),
          Implies(And(primary <= 0, other > 0), x + y == other)))
x, y = If(driver, w, value), If(driver, value, h)
prove("unlock", And(state, locked, value >= 0),
      And(invariant(x, y, False, driver), If(driver, x == w, y == h)))

# Custom branch in plannedSize, after unit conversion and before clipping/rounding.
a, b = Real("sourceWidth"), Real("sourceHeight")
valid = And(a > 0, b > 0, w >= 0, h >= 0, state)
empty = And(w == 0, h == 0)
by_width = Or(h == 0, And(w > 0, locked, w * b <= h * a))
by_height = Or(w == 0, locked)
out_w = If(empty, a, If(by_width, w, If(by_height, a * h / b, w)))
out_h = If(empty, b, If(by_width, b * w / a, h))
prove("original", And(valid, empty), And(out_w == a, out_h == b))
prove("locked ratio", And(valid, locked), out_w * b == out_h * a)
prove("stretch", And(valid, Not(locked), w > 0, h > 0), And(out_w == w, out_h == h))
prove("one axis", And(valid, Or(w > 0, h > 0), Or(w == 0, h == 0)),
      And(out_w * b == out_h * a, If(w > 0, out_w == w, out_h == h)))
percent = Real("percent")
prove("percentage", And(valid, locked, percent > 0, w == a * percent / 100, h == 0),
      And(out_w == a * percent / 100, out_h == b * percent / 100))

row = Int("row")
left = (row - 28 - 2 * 8) / 2
right = row - 28 - 2 * 8 - left
prove("grid", row >= 236, And(left >= 96, right >= 96, right - left <= 1, left <= right))
prove("below minimum", And(row >= 0, row < 236), left < 96)
