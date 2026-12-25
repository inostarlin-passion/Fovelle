"""Check abstract transition invariants with the Z3 CLI (no Python bindings)."""
import subprocess

NAVIGATION = """
(declare-const n Int)
(declare-const i Int)
(declare-const d Int)
(assert (and (>= n 0) (>= i -1) (< i n) (or (= d 1) (= d -1))))
(define-fun step ((x Int) (dir Int)) Int
  (ite (= n 0) -1
    (ite (= dir 1) (ite (= x (- n 1)) 0 (+ x 1))
      (ite (<= x 0) (- n 1) (- x 1)))))
(define-fun j () Int (step i d))
(declare-const loaded Bool)
(declare-const pending Bool)
(define-fun unchanged () Bool (and loaded (= i j)))
(define-fun load () Bool (and (>= j 0) (not unchanged)))
(define-fun cancel () Bool (and unchanged pending))
(define-fun edge () Bool (or (and (= i 0) (= d -1)) (and (= i (- n 1)) (= d 1))))
(define-fun afterDelete () Int (ite (and (>= (+ i d) 0) (< (+ i d) n)) (+ i d) -1))
(declare-const tried Int)
(define-fun remaining () Int (- n tried))
"""
# -1 means no button. Model one press/release pair, allowing the layout
# and the pressed control to disappear between events.
BUTTONS = """
(declare-const hit Int)
(declare-const up Int)
(assert (and (<= -1 hit) (<= hit 1) (<= -1 up) (<= up 1)))
(declare-const left Bool)
(declare-const dbl Bool)
(declare-const previousRectContains Bool)
(declare-const widget Bool)
(declare-const canceled Bool)
(declare-const mouseMenu Bool)
(define-fun onButton () Bool (>= hit 0))
(define-fun continuation () Bool (and dbl left previousRectContains))
(define-fun handled () Bool (or onButton continuation))
(define-fun delegate () Bool (and handled onButton widget left))
(define-fun filtered () Bool (and handled (not delegate)))
(define-fun viewport () Bool (not (or filtered delegate)))
(define-fun captured () Int
  (ite (and filtered left onButton (not canceled)) hit -1))
(define-fun layerClick () Bool (and filtered (>= captured 0) (= up captured)))
(define-fun widgetClick () Bool (and delegate (not canceled) (= up hit)))
(define-fun clicks () Int (+ (ite layerClick 1 0) (ite widgetClick 1 0)))
(define-fun menuPass () Bool (not (and mouseMenu onButton)))
"""
TIMING = """
(declare-const T Real)
(declare-const D Real)
(declare-const arrival Real)
(declare-const now Real)
(declare-const last Real)
(assert (> T 0))
(assert (<= (- D T) arrival))
(assert (<= arrival now))
(define-fun admit () Bool (< arrival (- D (/ T 32))))
(define-fun accept () Bool (and admit (< now (- D (/ T 32)))))
(define-fun boundary ((target Real) (prior Real)) Real
  (let ((early (+ target (/ T 2))) (minimum (+ prior (/ T 4))))
    (ite (< early minimum) minimum early)))
; On the stable grid the rate-change rounding branch cannot be taken.
(assert (<= last (- D (/ T 2))))
(define-fun b () Real (boundary D last))
(declare-const dx Real)
(declare-const dy Real)
(declare-const ux Real)
(declare-const uy Real)
(define-fun reverse () Bool (< (+ (* dx ux) (* dy uy)) 0))
(declare-const oldCount Int)
(assert (>= oldCount 0))
(define-fun retained () Int (ite reverse 0 oldCount))
(declare-const previousX Real)
(declare-const endpoint Real)
(assert (= endpoint (+ previousX dx)))
(define-fun hold () Bool (<= last (+ now (/ T 2))))
(define-fun pose ((t Real)) Real (ite (and hold (< t b)) previousX endpoint))
(declare-const active Bool)
(declare-const queued Bool)
(declare-const generation Int)
(declare-const ticket Int)
(define-fun write () Bool (and active queued (= ticket generation) accept))
; A consumed ticket closes the turn. A new ticket requires a free turn.
(define-fun queuedAfter () Bool (and queued (not (= ticket generation))))
(define-fun availableAfter () Bool (not write))
(define-fun oldBoundary ((phase Real)) Real
  (+ D (* T (ite (> phase 0.125) 1.5 0.5))))
"""


def check(name, model, formula, expected="unsat"):
    query = model + "\n(assert " + formula + ")\n(check-sat)\n"
    result = subprocess.run(["z3", "-in"], input=query, capture_output=True,
                            text=True, check=True, timeout=10)
    actual = result.stdout.strip()
    if actual != expected:
        raise SystemExit(f"{name}: expected {expected}, got {actual}")
    print(name, actual)


def main():
    for name, violation in {
        "empty": "(and (= n 0) (not (= j -1)))",
        "range": "(and (> n 0) (or (< j 0) (>= j n)))",
        "inverse": "(and (>= i 0) (not (= (step j (- d)) i)))",
        "progress": "(and (> n 1) (= j i))",
        "wrap": "(and (>= i 0) edge (not (= j (ite (= d 1) 0 (- n 1)))))",
        "two": "(and (= n 2) (>= i 0) (not (= j (- 1 i))))",
        "delete": "(and (>= i 0) edge (>= afterDelete 0))",
        "delete-neighbor": "(and (>= i 0) (not edge) (not (= afterDelete j)))",
        "search-terminates": "(and (>= tried 0) (< tried n) (or (< (- remaining 1) 0) (>= (- remaining 1) remaining)))",
        "single-unchanged": "(and loaded (= i 0) (= n 1) (or load (not unchanged)))",
        "cancel-first": "(and loaded pending (= i j) (or load (not cancel)))",
    }.items():
        check(name, NAVIGATION, violation)
    check("outside-single-loads", NAVIGATION, "(and (= n 1) (= i -1) load)", "sat")
    for name, violation in {
        "exclusive-owner": "(not (= 1 (+ (ite filtered 1 0) (ite delegate 1 0) (ite viewport 1 0))))",
        "no-leak": "(and onButton viewport)",
        "hidden-second": "(and (= hit -1) dbl left previousRectContains (or viewport (> clicks 0)))",
        "ordinary-viewport": "(and (= hit -1) (not continuation) (not viewport))",
        "exactly-once": "(and left onButton (= hit up) (not canceled) (not (= clicks 1)))",
        "cancel-or-other": "(and (or canceled (not left) (not (= hit up))) (> clicks 0))",
        "menu-isolation": "(or (and mouseMenu onButton menuPass) (and (not mouseMenu) (not menuPass)))",
    }.items():
        check(name, BUTTONS, violation)
    check("legacy-layer-leak", BUTTONS,
          "(and onButton (not widget) left dbl (not (and left (not dbl) onButton)))", "sat")
    for name, violation in {
        "late": "(and accept (>= now (- D (/ T 32))))",
        "stale-ticket": "(and write (not (= ticket generation)))",
        "single-write": "(and write (or queuedAfter availableAfter))",
        "stable-grid": "(and accept (< (+ D (/ T 2)) (+ last (/ T 4))))",
        "endpoint": "(and accept reverse (not (= (pose b) endpoint)))",
        "phase": "(and accept (not (= b (+ D (/ T 2)))))",
        "latency": "(and accept (> (- b arrival) (* 1.5 T)))",
        "cadence": "(and accept (not (= (- (boundary (+ D T) b) b) T)))",
        "horizontal-reversal": "(and (< (* dx ux) 0) (< (* dy uy) (- (* dx ux))) (> retained 0))",
        "vertical-reversal": "(and (< (* dy uy) 0) (< (* dx ux) (- (* dy uy))) (> retained 0))",
        "minor-axis-jitter": "(and (> (* dx ux) 0) (> (* dy uy) (- (* dx ux))) reverse)",
    }.items():
        check(name, TIMING, violation)
    check("legacy-phase-cliff", TIMING,
          "(= (- (oldBoundary 0.13) (oldBoundary 0.12)) T)", "sat")
    check("late-pair-feasible", TIMING,
          "(and accept (= arrival (- D (* 0.08 T))) (= now (- D (* 0.05 T))))", "sat")


if __name__ == "__main__":
    main()
