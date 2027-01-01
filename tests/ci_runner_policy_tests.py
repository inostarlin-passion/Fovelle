#!/usr/bin/env python3
"""CI topology, pinned toolchains, failure paths and hosted capacity regressions."""
import copy
import importlib.util
import json
import os
import tempfile
from pathlib import Path
import re
import subprocess
import unittest
from unittest import mock

import yaml

from ci_tool_contract import local_tool_checks

ROOT = Path(__file__).resolve().parents[1]
FILES = ['build.yml', 'test.yml', 'release.yml']
MAC_JOBS = {'build.yml': ('build', 'main'), 'release.yml': ('release', 'main')}


def load_workflows():
    return {name: yaml.load((ROOT / '.github/workflows' / name).read_text(), Loader=yaml.BaseLoader)
            for name in FILES}


def validate_labels(workflows, policy):
    local = policy['lanes']['main']['runner']
    for file, job, role in [('build.yml', 'build', 'build'), ('release.yml', 'release', 'sign'),
                            ('release.yml', 'publish', 'publish')]:
        route = workflows[file]['jobs'][job]['runs-on']
        if route != local[:-1] + ['fovelle-' + role, 'fovelle-${{ github.run_id }}']:
            raise ValueError('Unexpected runner for ' + job)
    if workflows['test.yml']['jobs']['format'].get('runs-on') != policy['lanes']['format']['runner']:
        raise ValueError('Formatting must use the pinned Linux runner')


def load_script(name):
    spec = importlib.util.spec_from_file_location(name, ROOT / '.github/scripts' / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class RunnerPolicyTests(unittest.TestCase):
    def setUp(self):
        self.workflows = load_workflows()
        self.policy = json.loads((ROOT / '.github/ci-environment.json').read_text())

    def test_hosted_pool_labels_and_toolchain_roles(self):
        validate_labels(self.workflows, self.policy)
        for name, (job_name, lane) in MAC_JOBS.items():
            job = self.workflows[name]['jobs'][job_name]
            self.assertIn(self.policy['lanes'][lane]['developer_dir'], job['env']['DEVELOPER_DIR'])
            self.assertEqual(job['env']['MACOSX_DEPLOYMENT_TARGET'], self.policy['deployment_target'])
            steps = job['steps']
            text = '\n'.join(s.get('run', '') for s in steps)
            self.assertIn('local-tools.sh', text)
            self.assertIn('verify_environment.py --lane', text)
            self.assertIn('test "$(xcrun --sdk macosx --show-sdk-version)" = 27.3', text)
            self.assertIn('xcodebuild -version', text)
            self.assertIn('test "$(sw_vers -productVersion | cut -d. -f1)" = 27', text)
            self.assertIn('verify_environment.py --lane main', text)
            self.assertIn('-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0', text)
            self.assertIn('Python3_EXECUTABLE="$(command -v python)"', text)
            self.assertNotIn('.venv/bin/python', text)
            self.assertIn('-DCMAKE_BUILD_TYPE=Release', text)
            self.assertIn('-G Ninja', text)
            self.assertIn('-DCMAKE_OSX_SYSROOT=', text)

    def test_all_ci_hosts_are_explicitly_arm_and_main_binary_is_arm64(self):
        expected = {'main': (['self-hosted', 'macOS', 'ARM64', 'fovelle-27', 'fovelle-build'], 'arm64'),
                    'format': ('ubuntu-24.04-arm', 'aarch64')}
        for lane in ('main',):
            pin = self.policy['lanes'][lane]
            self.assertEqual((pin['os_major'], pin['xcode'], pin['sdk']), ('27', '27.3', '27.3'))
        self.assertEqual(self.policy['deployment_target'], '15.0')
        for lane, (label, architecture) in expected.items():
            self.assertEqual(self.policy['lanes'][lane]['runner'], label)
            self.assertEqual(self.policy['lanes'][lane]['architecture'], architecture)
        build = self.workflows['build.yml']['jobs']['build']
        commands = '\n'.join(step.get('run', '') for step in build['steps'])
        self.assertIn('-DCMAKE_OSX_ARCHITECTURES=arm64', commands)

    def test_actual_mac_arm_guards_reject_intel(self):
        guards = []
        for name, (job, _) in MAC_JOBS.items():
            commands = '\n'.join(s.get('run', '') for s in self.workflows[name]['jobs'][job]['steps'])
            matches = [line.strip() for line in commands.splitlines() if 'test "$(uname -m)"' in line]
            self.assertEqual(matches, ['test "$(uname -m)" = "arm64"'])
            guards.extend(matches)
        with tempfile.TemporaryDirectory() as directory:
            uname = Path(directory) / 'uname'
            env = dict(os.environ, PATH=directory + os.pathsep + os.environ['PATH'])
            for architecture, code in [('arm64', 0), ('x86_64', 1)]:
                uname.write_text('#!/bin/sh\nprintf "%s\\n" "' + architecture + '"\n')
                uname.chmod(0o755)
                for guard in guards:
                    result = subprocess.run(['bash', '-c', guard], env=env, capture_output=True)
                    self.assertEqual(result.returncode, code)

    def test_one_local_job_per_push_and_isolated_pr_checks(self):
        build, checks = self.workflows['build.yml'], self.workflows['test.yml']
        self.assertEqual(set(build['jobs']), {'build'})
        self.assertEqual(set(checks['on']), {'pull_request'})
        self.assertEqual(set(checks['jobs']), {'format'})
        self.assertEqual(set(build['on']), {'push', 'workflow_dispatch', 'workflow_call'})
        self.assertEqual(build['on']['push']['branches'], ['main'])
        self.assertNotIn('secrets.', str(build))
        self.assertNotIn('self-hosted', str(checks))
        self.assertEqual(set(self.workflows['release.yml']['on']), {'push', 'workflow_dispatch'})
        mac = build['jobs']['build']['steps']
        self.assertEqual(sum('cmake --build build' in s.get('run', '') for s in mac), 1)
        self.assertEqual(sum('ctest --test-dir build' in s.get('run', '') for s in mac), 1)
        commands = '\n'.join(s.get('run', '') for s in mac)
        self.assertIn('-DCMAKE_CXX_CLANG_TIDY=clang-tidy', commands)
        self.assertLess(commands.index('check_format.py'), commands.index('cmake -S'))
        self.assertIn('ci_runner_policy_tests.py', commands)
        self.assertNotIn('build.sh --tidy', commands)
        fmt = checks['jobs']['format']['steps']
        self.assertFalse(any('install-qt' in s.get('uses', '') for s in fmt))
        self.assertTrue(any('check_format.py' in s.get('run', '') for s in fmt))
        self.assertTrue(any('ci_runner_policy_tests.py' in s.get('run', '') for s in fmt))

    def test_local_tidy_and_ghostscript_are_required(self):
        self.assertEqual(local_tool_checks(ROOT), {'clang_tidy': True, 'ghostscript': True})
        original = Path.read_text
        for name, marker in [('ghostscript', 'test -x /opt/homebrew/bin/gs'),
                             ('clang_tidy', '-DCMAKE_OBJCXX_CLANG_TIDY=clang-tidy')]:
            with mock.patch.object(Path, 'read_text', lambda p: original(p).replace(marker, '')):
                self.assertFalse(local_tool_checks(ROOT)[name])

    def test_packages_actions_permissions_and_diagnostics_are_pinned(self):
        for file, workflow in self.workflows.items():
            self.assertEqual(workflow['permissions'], {'contents': 'read'})
            self.assertNotIn('pull_request_target', workflow['on'])
            for job in workflow['jobs'].values():
                for step in job.get('steps', []):
                    uses = step.get('uses', '')
                    if uses:
                        self.assertRegex(uses, r'^[\w.-]+/[\w./-]+@[0-9a-f]{40}$')
                    if uses.startswith('actions/checkout@'):
                        self.assertEqual(step['with']['persist-credentials'], 'false')
                    if uses.startswith('actions/setup-python@'):
                        self.assertEqual(step['with']['python-version'], self.policy['python'])
                        self.assertEqual(step['with']['cache'], 'pip')
                    if 'permissions' in job:
                        self.assertEqual(file, 'release.yml')
                        self.assertEqual(job['permissions'], {'contents': 'write'})
                if job.get('steps') and job is not workflow['jobs'].get('publish'):
                    uploads = [s for s in job['steps'] if s.get('uses', '').startswith('actions/upload-artifact@')]
                    self.assertTrue(any(s.get('if') == 'always()' for s in uploads), file)
        self.assertEqual(self.workflows['release.yml']['jobs']['publish']['permissions'], {'contents': 'write'})
        requirements = (ROOT / '.github/requirements-ci.txt').read_text()
        for package, key in [('cmake', 'cmake'), ('ninja', 'ninja'), ('clang-tidy', 'llvm')]:
            self.assertIn(package + '==' + self.policy[key], requirements)
        self.assertIn('clang-format==' + self.policy['llvm'], (ROOT / '.github/requirements-format.txt').read_text())
        dependabot = yaml.load((ROOT / '.github/dependabot.yml').read_text(), Loader=yaml.BaseLoader)
        self.assertEqual({u['package-ecosystem'] for u in dependabot['updates']}, {'github-actions', 'pip'})

    def test_concurrency_and_unlimited_test_policy_are_preserved(self):
        group = self.workflows['build.yml']['concurrency']
        self.assertEqual(group['cancel-in-progress'], "${{ github.workflow == 'Build Fovelle' }}")
        self.assertIn('github.workflow', group['group'])
        self.assertIn('github.ref', group['group'])
        self.assertNotIn('concurrency', self.workflows['test.yml'])
        self.assertEqual(self.workflows['release.yml']['concurrency']['cancel-in-progress'], 'false')
        for workflow in self.workflows.values():
            for job in workflow['jobs'].values():
                self.assertNotIn('timeout-minutes', job)
                for step in job.get('steps', []):
                    if 'ctest ' in step.get('run', ''):
                        self.assertNotIn('timeout-minutes', step)
                        self.assertNotIn('--timeout', step['run'])
        manifest = json.loads((ROOT / 'tests/fast_test_manifest.json').read_text())
        self.assertEqual(sum(e['script'] == Path(__file__).name for e in manifest['static']), 1)
        self.assertNotIn('budget_seconds', manifest)

    def test_runtime_is_local_and_mandatory(self):
        self.assertFalse((ROOT / '.github/workflows/release-compatibility.yml').exists())
        for name, (job, _) in MAC_JOBS.items():
            steps = self.workflows[name]['jobs'][job]['steps']
            runtime, = [step for step in steps if 'runtime.py' in step.get('run', '')]
            self.assertNotIn('if', runtime)
            self.assertNotIn('continue-on-error', runtime)
            self.assertIn('--sha256', runtime['run'])
            self.assertEqual('--signed-tag' in runtime['run'], job == 'release')
            self.assertNotIn('matrix', str(self.workflows[name]))
            self.assertNotIn('ubuntu-', str(self.workflows[name]))

    def test_runtime_rejects_wrong_system_architecture_and_bytes(self):
        rt = load_script('runtime')
        with mock.patch.object(rt.platform, 'system', return_value='Darwin'), \
             mock.patch.object(rt.platform, 'machine', return_value='arm64'), \
             mock.patch.object(rt.platform, 'mac_ver', return_value=('15.7.7',)):
            self.assertEqual(rt.check_host('15')['arch'], 'arm64')
            with self.assertRaises(ValueError):
                rt.check_host('26')
            with mock.patch.object(rt.platform, 'machine', return_value='x86_64'):
                with self.assertRaises(ValueError):
                    rt.check_host('15')
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / 'sample'
            path.write_bytes(b'candidate')
            expected = rt.hashlib.sha256(path.read_bytes()).hexdigest()
            self.assertEqual(rt.verify_digest(path, expected), expected)
            path.write_bytes(b'changed')
            with self.assertRaises(ValueError):
                rt.verify_digest(path, expected)

    def test_ephemeral_runner_refuses_pr_wrong_sha_or_wrong_role(self):
        launcher = (ROOT / '.github/scripts/start-runner.sh').read_text()
        self.assertIn('generate-jitconfig', launcher)
        self.assertIn('--jitconfig', launcher)
        self.assertIn('ACTIONS_RUNNER_HOOK_JOB_STARTED', launcher)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            hook = root / 'guard.sh'
            hook.write_text((ROOT / '.github/scripts/runner-guard.sh').read_text())
            (root / 'run-id').write_text('123')
            (root / 'allowed-sha').write_text('a' * 40)
            (root / 'role').write_text('build')
            env = dict(os.environ, GITHUB_REPOSITORY='inostarlin-passion/Fovelle',
                       GITHUB_SHA='a' * 40, GITHUB_REF='refs/heads/main',
                       GITHUB_EVENT_NAME='push', GITHUB_JOB='build', GITHUB_RUN_ID='123')

            def allowed(**changes):
                return subprocess.run(['bash', str(hook)], env=dict(env, **changes),
                                      capture_output=True).returncode == 0
            self.assertTrue(allowed())
            self.assertFalse(allowed(GITHUB_RUN_ID="124"))
            self.assertTrue(allowed(GITHUB_EVENT_NAME='workflow_dispatch'))
            self.assertFalse(allowed(GITHUB_EVENT_NAME='pull_request'))
            self.assertFalse(allowed(GITHUB_EVENT_NAME='pull_request_target'))
            self.assertFalse(allowed(GITHUB_REPOSITORY='other/Fovelle'))
            self.assertFalse(allowed(GITHUB_REF='refs/heads/feature'))
            self.assertFalse(allowed(GITHUB_SHA='b' * 40))
            self.assertFalse(allowed(GITHUB_JOB='release'))
            (root / 'role').write_text('sign')
            self.assertFalse(allowed())
            self.assertTrue(allowed(GITHUB_JOB='release', GITHUB_REF='refs/tags/v1.7.0'))

            (root / 'role').write_text('publish')
            self.assertFalse(allowed(GITHUB_JOB='publish'))
            self.assertTrue(allowed(GITHUB_JOB='publish', GITHUB_REF='refs/tags/v1.7.0'))

    def test_native_cocoa_session(self):
        for file, (job_name, _) in MAC_JOBS.items():
            steps = self.workflows[file]['jobs'][job_name]['steps']
            self.assertIn('QT_QPA_PLATFORM=cocoa ctest --test-dir build', next(
                s['run'] for s in steps if s.get('name') == 'Test'))

    def test_wrong_runner_labels_are_rejected(self):
        for file, (job, _) in MAC_JOBS.items():
            for label in ['macos-26-intel', 'macos-15-intel', 'macos-latest', 'macos-26-large', ['self-hosted', 'macOS']]:
                workflows = copy.deepcopy(self.workflows)
                workflows[file]['jobs'][job]['runs-on'] = label
                with self.assertRaises(ValueError):
                    validate_labels(workflows, self.policy)

    def test_environment_accepts_each_lane_and_rejects_version_drift(self):
        env = load_script('verify_environment')
        for lane, target in self.policy['lanes'].items():
            observed = {k: v for k, v in target.items() if k != 'runner'}
            observed['python'] = self.policy['python']
            observed['clang_format'] = self.policy['llvm']
            if lane != 'format':
                observed.update({k: self.policy[k] for k in ['qt', 'cmake', 'ninja', 'deployment_target']})
                observed['clang_tidy'] = self.policy['llvm']
                observed.update({'Pillow': '12.3.0', 'PyYAML': '6.0.3', 'dmgbuild': '1.6.7',
                                 'ds_store': '1.3.4', 'mac_alias': '2.2.4'})
            self.assertEqual(env.validate(lane, observed, self.policy), [])
            for key in observed:
                changed = dict(observed, **{key: 'unexpected'})
                self.assertTrue(env.validate(lane, changed, self.policy), (lane, key))
        self.assertEqual(env.version('Xcode 26.6\nBuild version 17F113'), '26.6')
        with self.assertRaises(ValueError):
            env.version('not installed')

    def test_format_runner_preserves_names_coverage_and_failure_status(self):
        fmt = load_script('check_format')
        with mock.patch.object(fmt.subprocess, 'check_output', return_value=b'src/a name.cpp\0src/b.mm\0tests/a.h\0src/a.txt\0'), \
             mock.patch.object(fmt.subprocess, 'run', return_value=mock.Mock(returncode=7)) as run:
            self.assertEqual(fmt.main(), 7)
            self.assertEqual(run.call_args.args[0], ['clang-format', '--dry-run', '--Werror',
                                                    'src/a name.cpp', 'src/b.mm', 'tests/a.h'])
        with mock.patch.object(fmt.subprocess, 'check_output', return_value=b''):
            self.assertEqual(fmt.main(), 1)

    def test_build_script_propagates_format_failure(self):
        with tempfile.TemporaryDirectory() as directory:
            for command, body in {'uname': 'echo Darwin', 'xcrun': 'echo /sdk',
                                  'python3': 'exit 7', 'clang-format': 'exit 7'}.items():
                file = Path(directory) / command
                file.write_text('#!/bin/sh\n' + body + '\n')
                file.chmod(0o755)
            env = dict(os.environ, PATH=directory + os.pathsep + os.environ['PATH'])
            result = subprocess.run(['bash', str(ROOT / 'build.sh'), '--format-check'],
                                    env=env, capture_output=True)
            self.assertEqual(result.returncode, 7)

    def test_environment_failure_still_writes_diagnostics(self):
        env = load_script('verify_environment')
        with tempfile.TemporaryDirectory() as directory:
            output = Path(directory) / 'environment.json'
            argv = ['verify', '--lane', 'main', '--output', str(output)]
            with mock.patch.object(env.sys, 'argv', argv), \
                 mock.patch.object(env, 'collect', side_effect=FileNotFoundError('missing clang-tidy')):
                self.assertEqual(env.main(), 1)
            report = json.loads(output.read_text())
            self.assertEqual(report['lane'], 'main')
            self.assertIn('missing clang-tidy', report['errors'][0])


if __name__ == '__main__':
    unittest.main()
