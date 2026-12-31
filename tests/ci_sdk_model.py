#!/usr/bin/env python3
"""Check the workflow DAG, the real validator and bounded release conditions with Z3."""
from graphlib import TopologicalSorter
import json
from pathlib import Path
import re
import runpy
import yaml
import z3 as z

ROOT = Path(__file__).resolve().parents[1]
GH = ROOT / '.github'
policy = json.loads((GH / 'ci-environment.json').read_text())
flows = {p.stem: yaml.load(p.read_text(), Loader=yaml.BaseLoader) for p in (GH / 'workflows').glob('*.yml')}
jobs = flows['release']['jobs']
runtime = flows['release-compatibility']['jobs']['runtime']
assert runtime['strategy']['fail-fast'] == 'false'
assert runtime['runs-on'] == 'macos-${{ matrix.os }}'
assert jobs['verify-install']['with']['signed'] == 'true'
assert jobs['publish']['if'] == "github.event_name == 'push'"
assert flows['release']['on']['push']['tags'] == ['v*']
assert jobs['verify-install']['uses'] == './.github/workflows/release-compatibility.yml'
assert jobs['ci']['uses'] == './.github/workflows/build.yml'
assert flows['build']['jobs']['build']['needs'] == 'format'
assert flows['build']['jobs']['format']['uses'] == './.github/workflows/test.yml'
for job in [runtime, jobs['verify-install'], jobs['release'], jobs['publish']]:
    assert 'continue-on-error' not in job
    assert all('continue-on-error' not in step for step in job.get('steps', []))
assert 'if' not in runtime and 'if' not in jobs['verify-install']

# Expand reusable jobs and both runtime matrix instances on the tag-push path.
edges = {}
for name, job in jobs.items():
    needs = job.get('needs', [])
    edges[name] = set(needs if isinstance(needs, list) else [needs])
edges['format'] = set()
edges['build'] = {'format'}
edges['ci'].add('build')
parents = edges['verify-install']
edges['verify-install'] = set()
for os_version in runtime['strategy']['matrix']['os']:
    name = 'run' + os_version
    edges[name] = parents
    edges['verify-install'].add(name)
order = list(TopologicalSorter(edges).static_order())


def reach(graph, v):
    return {v}.union(*(reach(graph, u) for u in graph[v]))


reverse = {v: {u for u in edges if v in edges[u]} for v in edges}
required = {'format', 'build', 'ci', 'release', 'run15', 'run26', 'verify-install', 'publish'}
assert reach(edges, 'publish') == required
assert all((a in reach(edges, b)) == (b in reach(reverse, a)) for a in edges for b in edges)
print('Topological order:', ' -> '.join(order))
print('Publication predecessors:', sorted(reach(edges, 'publish') - {'publish'}))

def prove(name, premise, violation):
    s = z.Solver()
    s.add(premise)
    assert s.check() == z.sat, name + ': empty premise'
    s.add(violation)
    assert s.check() == z.unsat, name + ': counterexample ' + str(s.model())
    print(name, 'SAT / UNSAT')


# Execute the validator's successful path symbolically and fork at each comparison.
validate = runpy.run_path(str(GH / 'scripts/verify_environment.py'))['validate']


class Observation:
    def get(self, key):
        class Value:
            def __ne__(self, expected):
                path.append(z.String(key) == expected)
                return False
        return Value()


for lane in ('main', 'pr'):
    path = []
    assert not validate(lane, Observation(), policy)
    for pos, decision in enumerate(path):
        s = z.Solver()
        s.add(*path[:pos], z.Not(decision))
        assert s.check() == z.sat
    pins = {'sdk': '27.3', 'xcode': '27.3', 'os_major': '27', 'architecture': 'arm64',
            'deployment_target': '15.0', 'qt': '6.11.2'}
    prove(lane + ' version drift', z.And(*path), z.Or(*[z.String(k) != v for k, v in pins.items()]))
    print('Feasible first mismatches:', len(path))

# Assume GitHub success() semantics, digest equality and all mandatory steps.
passed = {k: z.Bool(k) for k in order}
tag = z.Bool('tag_push')
candidate, verified15, verified26, published = z.Strings('candidate verified15 verified26 published')
guards = {'run15': verified15 == candidate, 'run26': verified26 == candidate,
          'publish': z.And(tag, published == candidate)}
ok = {}
for n in order:
    ok[n] = z.And(passed[n], guards.get(n, True), *[ok[parent] for parent in edges[n]])
for n in sorted(required - {'publish'}):
    prove('publish without ' + n, ok['publish'], z.Not(passed[n]))
prove('publish manually', ok['publish'], z.Not(tag))
prove('different candidate digests', ok['publish'], z.Or(verified15 != published, verified26 != published))
for omitted in ('run15', 'run26'):
    s = z.Solver()
    mutant = {}
    for n in order:
        parents = edges[n] - {omitted} if n == 'verify-install' else edges[n]
        mutant[n] = z.And(passed[n], guards.get(n, True), *[mutant[k] for k in parents])
    s.add(z.Not(passed[omitted]), mutant['publish'])
    assert s.check() == z.sat
    print('Missing-gate mutant has counterexample:', omitted)

# Link assertions to the exact conditional blocks in the production sources.
for file, count in [('cocoametalrenderer.mm', 4), ('cocoaimagedecoder.mm', 1)]:
    code = (ROOT / 'src' / file).read_text()
    code = re.sub(r'//[^\n]*', '', code)
    pairs = re.findall(r'#if __MAC_OS_X_VERSION_MAX_ALLOWED >= (\d+)\s+if \(@available\(macOS (\d+).0, \*\)\)', code)
    assert len(pairs) == count
    for i, (header, runtime_min) in enumerate(pairs):
        os = z.Int('macos')
        enabled = z.And(270300 >= int(header), os >= int(runtime_min))
        prove(f'{file} guard {i+1}', z.Or(os == 15, os == 26, os == 27), enabled != (os >= 26))
