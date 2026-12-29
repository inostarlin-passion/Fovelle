"""Symbolic checks for the keep-disposal GIF preview path. Requires z3-solver."""

from z3 import And, If, Implies, Int, Ints, Not, Solver, sat, unsat


def prove(name, preconditions, *claims):
    solver = Solver()
    solver.set(timeout=10000)
    solver.add(*preconditions)
    if solver.check() != sat:
        raise RuntimeError(f"{name}: invalid premises")
    solver.add(Not(And(*claims)))
    result = solver.check()
    if result != unsat:
        raise RuntimeError(f"{name}: {solver.model() if result == sat else solver.reason_unknown()}")
    print(f"{name}: unsat")


# Unwritten pixels have a distinct value even when index 255 is an opaque color.
empty = 256


def merge(old, new):
    return If(new == empty, old, new)


a, b, c = Ints("a b c")
prove("composition", [0 <= a, a <= empty, 0 <= b, b <= empty, 0 <= c, c <= empty],
      merge(merge(a, b), c) == merge(a, merge(b, c)),
      merge(a, empty) == a, merge(empty, a) == a)
prove("opaque prefix", [0 <= a, a < empty, 0 <= b, b <= empty],
      0 <= merge(a, b), merge(a, b) < empty)

# Symbolically execute every prefix of an active group, including partial groups.
overlay, sequential = empty, a
constraints = [0 <= a, a < empty]
claims = []
for k in range(16):
    value = Int(f"pixel{k}")
    constraints += [0 <= value, value <= empty]
    sequential = merge(sequential, value)
    overlay = merge(overlay, value)
    claims.append(merge(a, overlay) == sequential)
prove("all 16 prefixes", constraints, *claims)

# Headroom is sampled after reserving the stream and metadata. Model
# integer division with its Euclidean inequalities, including zero capacity.
pixels, scratch, free, slots, count = Ints("pixels scratch free slots count")
canvas = 2 * pixels
valid = [pixels > 0, scratch >= pixels + 12, count >= 2,
         free >= canvas + pixels + scratch,
         slots * pixels <= free - canvas - scratch,
         free - canvas - scratch < (slots + 1) * pixels]
limit = If(count < 16, count, 16)
keep = If(limit < slots, limit, slots)
prove("at least one worker", valid, keep >= 1, keep <= 16, keep <= count,
      canvas + keep * pixels + scratch <= free)

cap, q, blocks, cost = Ints("cap q blocks cost")
span = If(q + 1 < 16, 16, q + 1)
division = [count >= 2, cap >= 0, q >= 0, q * (cap + 1) <= count - 1,
            count - 1 < (q + 1) * (cap + 1)]
prove("stride", division, span >= 16, count - 1 < span * (cap + 1))
stride, block, target, ready = Ints("stride block target ready")
groups = [stride >= 16, count >= 2, blocks >= 0, blocks * stride <= count - 1,
          count - 1 < (blocks + 1) * stride]
prove("checkpoint count", groups + [cap >= 0, count - 1 < stride * (cap + 1)],
      blocks <= cap, blocks <= (count - 1) / 16)
prove("lease bound", [pixels > 0, blocks >= 0, blocks <= cap, cost > 0,
                      cap * canvas <= free - cost], cost + blocks * canvas <= free)
used, base, extra, budget = Ints("used base extra budget")
prove("locked resize", [0 < base, base <= used, 0 < extra, extra <= budget - used],
      used - base + (base + extra) <= budget)

start = block * stride
valid = groups + [0 <= target, target < count, block >= 0,
                  start <= target, target < start + stride]
prove("checkpoint and replay", valid, block <= blocks,
      Implies(block > 0, And(0 <= block - 1, block - 1 < blocks)),
      1 <= target + 1 - start, target + 1 - start <= stride)
begin = If((ready > target) | (ready < start), start, ready)
prove("rewind or extend", valid + [0 <= ready, ready <= count],
      start <= begin, begin <= target, target + 1 - begin <= stride)
i, j = Ints("i j")
for width in range(1, 17):
    prove(f"ring {width}", [0 <= target, target - width < i, i <= target,
                             target - width < j, j <= target, i >= 0, j >= 0],
          Implies(i % width == j % width, i == j),
          target >= target + 1 - width)

# Decoder span invariant: a definition starts at a previously emitted string,
# and is that string plus one byte. Only the final byte may still be implicit.
pos, start, length, capacity = Ints("pos start length capacity")
bounds = [capacity > 0, capacity <= 2**31 - 1 - 8, 0 <= start, start < pos,
          pos < capacity, length >= 2, start + length <= pos + 1, pos + length <= capacity]
copied = If(length <= 8, 8, length)
prove("phrase scratch", bounds, start + copied <= capacity + 8, pos + copied <= capacity + 8,
      Implies(start + length > pos, start + length - 1 == pos))
prove("next phrase definition", [pos >= 0, length >= 1, pos + length <= capacity],
      pos < pos + length, pos + (length + 1) <= (pos + length) + 1)
bit, width, size = Ints("bit width size")
prove("packed input", [0 < size, size <= 2**31 - 1 - 256, 0 <= bit, 9 <= width, width <= 12,
                       bit + width <= size * 8],
      bit / 8 + 4 <= size + 4, bit % 8 + width <= 32, bit + width < 2**63)
