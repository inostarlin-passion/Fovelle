"""Check document-state models with Z3 and trace a verbose CTest run in both directions."""
from collections import defaultdict
from pathlib import Path
import re
import subprocess
import sys

# The models abstract file versions, paths and collation classes to integers.
# Each pair asks whether a violation is reachable before and after the change.
PRELUDE = """
(set-logic QF_LIA)
(declare-const a Int)
(declare-const b Int)
(declare-const c Int)
(declare-const x Int)
(declare-const y Int)
(declare-const z Int)
(declare-const p Bool)
(declare-const q Bool)
(declare-const r Bool)
(define-fun before ((i Int) (j Int) (u Int) (v Int)) Bool
    (or (< i j) (and (= i j) (< u v))))
"""
# id, surrounding assumptions, old violation, fixed violation
CASES = [
    # p = regular file, q = symlink. A successful lstat can also name a directory.
    ("D1", "(not (or p q))", "true", "(or p q)"),
    # x,y are the old tuple (device, inode, length, mtime), a,b are ctime.
    ("D2", "(and (= x y) (distinct a b))", "(= x y)", "(and (= x y) (= a b))"),
    # A total order must distinguish paths even if collation classes coincide.
    ("N1", "(distinct x y)", "(and (not (< a b)) (not (< b a)))",
     "(and (not (before a b x y)) (not (before b a y x)))"),
    # p = skip hidden, q = hidden leaf, r = any hidden ancestor below root.
    ("N2", "(and p (or q r))", "(not (and p q))", "(not (and p (or q r)))"),
    # p = already known directory, q = dirty. Updating a folder consumes dirty.
    ("N3", "q", "(and q (not (not p)))", "(and q (not (or (not p) q)))"),
    # p = pathless, q = settings changed, r = busy. Eligible file requests.
    ("C1", "(and p q (not r))", "(and q (not r))", "(and q (not r) (not p))"),
    # x = current page, y = count. Reader maps -1 to the default page 0.
    ("C2", "(and (> y 1) (<= 0 x) (< x y))", "(distinct 0 x)",
     "(let ((k (ite (= x 0) (- 1) x))) (or (>= k y) (distinct (ite (< k 0) 0 k) x)))"),
    # p = comparing, q = candidate selected. a,b are distinct documents.
    ("P1", "(and p q (distinct a b))", "(distinct a b)",
     "(distinct (ite (and p q) b a) b)"),
    # x = path of queued completion. Can it overwrite the active menu?
    ("P2", "(and (distinct a b) (distinct x (ite (and p q) b a)))",
     "(= x a)", "(= x (ite (and p q) b a))"),
    # p = valid recent entry, q = comparing before the command.
    ("P3", "p", "q", "(ite p false q)"),
    # p = temporary lease, q = valid primary file. Either persistent sink.
    ("L1", "p", "q", "(and q (not p))"),
    # One previous owner, a transfer to a new owner, then release the previous
    # owner. x counts all other owners; no use may observe zero references.
    ("L2", "(>= x 0)", "(<= (- (+ x 1) 1) 0)", "(<= (- (+ x 1 1) 1) 0)"),
    # p = URL list, q = usable local URL, r = image representation.
    ("M1", "(and (not q) (not r))", "p", "(or q r)"),
    # Valid local input with move proposed. p = copy available, q = link
    # available. Encode ignore, copy, move and link as 0, 1, 2, 4.
    ("M2", "(= x 2)", "(= x 2)", "(= (ite p 1 (ite q 4 0)) 2)"),
]

# Curated dependency paths, not a syntactic C++ call graph. Methods may be
# shared by multiple tests. Verify the anchors and observed rows separately.
ROUTES = {
    "D1": ("captureDeleteTarget", "directoryIsNotADeleteTarget"),
    "D2": ("captureDeleteTarget matches", "sameLengthEditInvalidatesDeletion"),
    "N1": ("scanChanges FileOrder", "numericTiesMatchFullScan"),
    "N2": ("scanChanges hiddenInListing", "hiddenAncestorMatchesFullScan"),
    "N3": ("loadFile refreshThumbnailListing updateFolderInfo", "reloadRefreshesDirtyListing"),
    "C1": ("applySettings loadPixmap", "clipboardColorSettings"),
    "C2": ("applySettings requestPage", "testPageColorSettings"),
    "P1": ("activeImageView refreshProperties setInfo", "testComparisonInfoTracksPane"),
    "P2": ("activeImageView requestPopulateOpenWithMenu populateOpenWithMenu",
           "testComparisonOpenWithTracksPane"),
    "P3": ("openRecent leaveComparison", "testRecentExitsComparison"),
    "L1": ("openUrl openFile", "testDownloadDocumentState(history) testDownloadDocumentState(session)"),
    "L2": ("openUrl openFile", "testDownloadDocumentState(paste) testDownloadDocumentState(rename) "
           "testDownloadDocumentState(undo)"),
    "M1": ("canLoadDrop loadMimeData", "testImageDropAcceptance"),
    "M2": ("prepareImageDrop dropEvent", "testDropNeverMovesSource"),
}
BRANCHES = {
    "history": "postLoad addFileToRecentsList", "session": "getSessionState",
    "paste": "getMimeData loadMimeData", "rename": "rename newFileToOpen",
    "undo": "deleteTarget undoDelete",
}


def solve():
    queries = []
    for name, assumptions, old, new in CASES:
        for violation in (old, new):
            queries.append(f"(push) (assert {assumptions}) (assert {violation}) (check-sat) (pop)")
    # Additional order law over arbitrary ranks, including ties.
    queries.append("""(assert (and (before a b x y) (before b c y z)
                                (not (before a c x z)))) (check-sat)""")
    result = subprocess.run(["z3", "-in"], input=PRELUDE + "\n".join(queries),
                            capture_output=True, text=True, check=True)
    answers = result.stdout.split()
    if answers != ["sat", "unsat"] * len(CASES) + ["unsat"]:
        raise ValueError(result.stdout)
    for i, (name, *_) in enumerate(CASES):
        print(name, "old / fixed", *answers[i * 2:i * 2 + 2])
    print("N1 transitivity counterexample", answers[-1])


def reachable(graph, start):
    seen, pending = set(), [start]
    while pending:
        node = pending.pop()
        if node not in seen:
            seen.add(node)
            pending.extend(graph[node] - seen)
    return seen


def trace(log):
    root = Path(__file__).resolve().parents[1]
    source = "\n".join(p.read_text() for p in (root / "src").glob("*.cpp"))
    forward, reverse = defaultdict(set), defaultdict(set)
    expected = set()
    for case, (route, rows) in ROUTES.items():
        for row in rows.split():
            branch = BRANCHES[row.split("(")[1][:-1]] if "(" in row else ""
            methods = (route + " " + branch).split()
            for method in methods:
                if not re.search(r"\b" + method + r"\b", source):
                    raise ValueError(method)
            path = [case, *methods, row]
            for left, right in zip(path, path[1:]):
                forward[left].add(right)
                reverse[right].add(left)
            expected.add((case, row))
    passed = set(re.findall(r"PASS\s+: (?:ArchitectureCore|WindowBehaviorTests)::(\w+\([^)]*\))",
                            log.read_text()))
    passed = {s.removesuffix("()") for s in passed}
    tests = {row for _, row in expected}
    cases = {name for name, *_ in CASES}
    if tests - passed or set(ROUTES) != cases:
        raise ValueError((tests - passed, set(ROUTES) ^ cases))
    down = {(case, row) for case in cases for row in reachable(forward, case) & tests}
    up = {(case, row) for row in tests for case in reachable(reverse, row) & cases}
    if down != up or not expected <= down:
        raise ValueError((down ^ up, expected - down))
    print(len(cases), "models,", len(tests), "observed rows,", len(down),
          "reachable pairs in both directions,", sum(map(len, forward.values())), "edges")
    for case, row in sorted(down):
        print(case, row, "primary" if (case, row) in expected else "shared path")


if __name__ == "__main__":
    solve()
    trace(Path(sys.argv[1]))
