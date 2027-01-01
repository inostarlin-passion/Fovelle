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
build = flows['build']['jobs']['build']
assert set(jobs) == {'ci', 'release', 'publish'}
assert set(flows['build']['jobs']) == {'build'}
assert jobs['publish']['if'] == "github.event_name == 'push'"
assert flows['release']['on']['push']['tags'] == ['v*']
assert jobs['ci']['uses'] == './.github/workflows/build.yml'
assert jobs['release']['needs'] == 'ci' and jobs['publish']['needs'] == 'release'
assert 'pull_request' not in flows['build']['on']
assert set(flows['test']['on']) == {'pull_request'}

# Expand the reusable CI job and ordered, required steps from the actual workflows.
edges = {}
for name, job in [('build', build), *jobs.items()]:
    needs = job.get('needs', [])
    parents = set(needs if isinstance(needs, list) else [needs])
    if name == 'ci':
        parents.add('build')
    else:
        assert 'self-hosted' in job['runs-on'] and 'strategy' not in job
        assert 'fovelle-${{ github.run_id }}' in job['runs-on']
    assert 'continue-on-error' not in job
    for step in job.get('steps', []):
        assert 'continue-on-error' not in step
        if 'if' in step:
            assert step['if'] in ('always()', 'failure()') and step['uses'].startswith('actions/upload-artifact@')
            continue
        key = name + '/' + step.get('name', step.get('uses', ''))
        assert key not in edges
        edges[key] = parents
        parents = {key}
    edges[name] = parents
for job in [build, jobs['release']]:
    commands = [step.get('run', '') for step in job['steps']]
    indices = [next(i for i, c in enumerate(commands) if token in c)
               for token in ('verify_environment.py --lane main', 'cmake -S', 'cmake --build',
                             'ctest --test-dir', 'package-macos-release.sh', 'runtime.py')]
    assert indices == sorted(indices)
assert '--signed-tag' in str(jobs['release']['steps'])
assert 'check_format.py' in str(build['steps'])
assert 'needs.release.outputs.sha256' in str(jobs['publish']['steps'])
assert 'needs.release.outputs.feed_sha256' in str(jobs['publish']['steps'])
assert str(jobs['publish']['steps']).count('shasum -a 256') == 2
order = list(TopologicalSorter(edges).static_order())


def reach(graph, v):
    return {v}.union(*(reach(graph, u) for u in graph[v]))


reverse = {v: {u for u in edges if v in edges[u]} for v in edges}
required = set(edges)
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


for lane in ('main',):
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
dmg, feed, installed, checked, released, uploaded = z.Strings('dmg feed installed checked released uploaded')
install = 'release/Verify signed installation and upgrade on this Mac'
publish = 'publish/Require the same bytes verified during installation'
guards = {install: z.And(installed == dmg, checked == feed),
          publish: z.And(released == dmg, uploaded == feed), 'publish': tag}
ok = {}
for n in order:
    ok[n] = z.And(passed[n], guards.get(n, True), *[ok[parent] for parent in edges[n]])
for n in sorted(required - {'publish'}):
    prove('publish without ' + n, ok['publish'], z.Not(passed[n]))
prove('publish manually', ok['publish'], z.Not(tag))
prove('different candidate digests', ok['publish'], z.Or(installed != released, checked != uploaded))
for omitted in (install, publish, 'ci'):
    s = z.Solver()
    mutant = {}
    for n in order:
        parents = edges[n] - {omitted}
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
