#!/usr/bin/env python3
"""Failure-path regressions for release identities, architecture slices and workflow gates."""
import importlib.util
import io
import json
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

import yaml

ROOT = Path(__file__).resolve().parents[1]


def load(name):
    scripts = ROOT / 'dist/scripts'
    spec = importlib.util.spec_from_file_location(name.replace('-', '_'), scripts / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    with mock.patch.object(sys, 'path', [str(scripts), *sys.path]):
        spec.loader.exec_module(module)
    return module


identity = load('validate-release')
contract = load('verify-release-artifact')
artifact_smoke = load('smoke-release-artifact')
installation = load('verify-dmg-install')


class ReleaseTests(unittest.TestCase):
    def test_previous_release_smoke_checks_startup_and_decode(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            app = root / 'Fovelle.app'
            executable = app / 'Contents/MacOS/Fovelle'
            executable.parent.mkdir(parents=True)
            executable.write_text(
                '#!/bin/sh\n'
                'if [ "$1" = "--version" ]; then exit 0; fi\n'
                'if [ -f "$FOVELLE_ARTIFACT_IMAGE" ]; then\n'
                '  echo FOVELLE_ARTIFACT_DECODE_OK\n'
                '  exit 0\n'
                'fi\n'
                'exit 1\n')
            executable.chmod(0o755)
            output = root / 'evidence'
            artifact_smoke.smoke(app, output, upgrade_baseline=True)
            checks = json.loads((output / 'smoke.json').read_text())['checks']
            self.assertEqual([check['name'] for check in checks], ['startup', 'png'])
            with self.assertRaises(FileNotFoundError):
                artifact_smoke.smoke(app, root / 'strict')

    def test_only_previous_install_uses_the_upgrade_baseline(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            candidate = root / 'Fovelle-v1.7.0-macOS-arm64.dmg'
            candidate.write_bytes(b'candidate')
            output = root / 'evidence'
            with mock.patch.object(installation, 'prior_asset',
                                   return_value=('v1.6.0', 'Fovelle-v1.6.0-macOS-universal.dmg')), \
                    mock.patch.object(installation, 'urlopen', return_value=io.BytesIO(b'previous')), \
                    mock.patch.object(installation, 'install', side_effect=lambda image, app, **kw: app.mkdir()), \
                    mock.patch.object(installation, 'run') as run, \
                    mock.patch.object(installation, 'app_info', return_value='io.example.Fovelle'), \
                    mock.patch.object(installation, 'smoke') as smoke:
                installation.accept(candidate, 'v1.7.0', root / 'appcast.xml', output, 'org/repo')
            reports = [call.args[-1].name for call in run.call_args_list
                       if call.args[0] == sys.executable and call.args[1].name == 'verify-release-artifact.py']
            self.assertEqual(reports, ['architecture.json', 'replacement-architecture.json'])
            self.assertEqual([(call.args[1].name, call.kwargs) for call in smoke.call_args_list],
                             [('fresh-install', {}), ('previous-release', {'upgrade_baseline': True}),
                              ('replaced-install', {})])

    def test_previous_assets_follow_the_migration(self):
        releases = []
        for tag, suffix, candidate in [('v1.5.2', 'universal.zip', 'v1.6.0'),
                                       ('v1.6.0', 'universal.dmg', 'v1.7.0'),
                                       ('v1.7.0', 'arm64.dmg', 'v1.8.0')]:
            name = f'Fovelle-{tag}-macOS-{suffix}'
            releases.append(dict(tag_name=tag, draft=False, prerelease=False, assets=[dict(name=name)]))
            with mock.patch.object(installation.subprocess, 'check_output', return_value=json.dumps([releases])):
                self.assertEqual(installation.prior_asset('org/repo', candidate), (tag, name))

    @unittest.skipUnless(sys.platform == 'darwin', 'macOS CMake configuration required')
    def test_configuration_rejects_unsupported_targets(self):
        arch_error = 'Fovelle requires CMAKE_OSX_ARCHITECTURES=arm64'
        cases = [(['-DCMAKE_OSX_ARCHITECTURES=' + value], {}, arch_error)
                 for value in ('x86_64', 'x86_64;arm64', 'arm64;x86_64', 'arm64e', 'arm64;arm64', '')]
        cases.append(([], {'CMAKE_OSX_ARCHITECTURES': 'x86_64'}, arch_error))
        cases.extend((['-DCMAKE_SYSTEM_NAME=' + name], {}, 'Fovelle supports macOS only')
                     for name in ('Linux', 'Windows', 'iOS'))
        cases.extend((['-DCMAKE_OSX_DEPLOYMENT_TARGET=' + version], {},
                      'Fovelle requires CMAKE_OSX_DEPLOYMENT_TARGET=15.0') for version in ('14.0', '26.0'))
        for flags, environment, reason in cases:
            with self.subTest(flags=flags, environment=environment), tempfile.TemporaryDirectory() as build:
                result = subprocess.run(['cmake', '-S', str(ROOT), '-B', build, *flags],
                                        env={**os.environ, **environment}, capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(reason, result.stderr)

    def test_reject_intel_and_universal_ghostscript_requests(self):
        for value in ['x86_64', 'x86_64;arm64', 'arm64;x86_64', '']:
            with tempfile.TemporaryDirectory() as output:
                result = subprocess.run(['bash', str(ROOT / 'dist/scripts/prepare-ghostscript.sh'),
                                         '--output', output], text=True, capture_output=True,
                                        env=dict(os.environ, FOVELLE_GHOSTSCRIPT_ARCHITECTURES=value,
                                                 FOVELLE_GHOSTSCRIPT='/missing'))
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('must be arm64', result.stderr)

    def test_only_dependencies_can_be_thinned(self):
        with tempfile.TemporaryDirectory() as root:
            target = Path(root) / 'Qt framework'
            target.write_bytes(b'fat')
            target.chmod(0o755)
            for archs in ['x86_64', 'arm64 x86_64', 'arm64e', '']:
                with mock.patch.object(subprocess, 'check_output', return_value=archs):
                    with self.assertRaisesRegex(ValueError, 'Expected only arm64'):
                        contract.bundle.require_arm64(target)
            with mock.patch.object(subprocess, 'check_output', return_value='x86_64'):
                with self.assertRaisesRegex(ValueError, 'Expected only arm64'):
                    contract.bundle.require_arm64(target, thin=True)

            def fake_lipo(args, check):
                self.assertEqual(args[:-1], ['lipo', str(target), '-thin', 'arm64', '-output'])
                Path(args[-1]).write_bytes(b'arm64')
            with mock.patch.object(subprocess, 'check_output', side_effect=['x86_64 arm64', 'arm64']), \
                    mock.patch.object(subprocess, 'run', side_effect=fake_lipo):
                contract.bundle.require_arm64(target, thin=True)
            self.assertEqual(target.read_bytes(), b'arm64')
            self.assertTrue(os.access(target, os.X_OK))

    def test_unstable_and_mismatched_tags_are_rejected(self):
        for tag in ('v1.3.5', 'v1.3.4-rc.1', 'version', 'v.1.3.4', '1.3.4'):
            with self.assertRaises(ValueError):
                identity.validate(tag, '1.3.4')
        self.assertEqual(identity.validate('v1.3.4', '1.3.4'), 'v1.3.4')

    def test_app_and_feed_must_match_the_release(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            app = root / 'Fovelle.app'
            (app / 'Contents').mkdir(parents=True)
            info = app / 'Contents/Info.plist'
            info.write_bytes(plistlib.dumps({'CFBundleVersion': '1.3.3', 'CFBundleShortVersionString': '1.3.4'}))
            with self.assertRaisesRegex(ValueError, 'CFBundleVersion'):
                identity.validate('v1.3.4', '1.3.4', app=app)
            info.write_bytes(plistlib.dumps({'CFBundleVersion': '1.3.4', 'CFBundleShortVersionString': '1.3.4'}))
            archive = root / 'Fovelle-v1.3.4-macOS-arm64.dmg'
            archive.write_bytes(b'archive fixture')
            feed = root / 'appcast.xml'
            text = '<rss xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle"><channel><item><sparkle:version>1.3.4</sparkle:version><sparkle:minimumSystemVersion>15.0</sparkle:minimumSystemVersion><sparkle:hardwareRequirements>arm64</sparkle:hardwareRequirements><enclosure url="https://github.com/inostarlin-passion/Fovelle/releases/download/v1.3.4/Fovelle-v1.3.4-macOS-arm64.dmg" length="15" sparkle:edSignature="fixture"/></item></channel></rss>'
            feed.write_text(text)
            with mock.patch.dict(os.environ, {'GITHUB_REPOSITORY': 'inostarlin-passion/Fovelle'}):
                identity.validate('v1.3.4', '1.3.4', app, feed, archive)
                hardware = '<sparkle:hardwareRequirements>arm64</sparkle:hardwareRequirements>'
                minimum = '<sparkle:minimumSystemVersion>15.0</sparkle:minimumSystemVersion>'
                for bad in (text.replace('>arm64<', '>x86_64<'),
                            text.replace(hardware, hardware * 2),
                            text.replace(minimum, ''), text.replace('>15.0<', '>14.0<'),
                            text.replace(minimum, minimum * 2),
                            text.replace(hardware, ''),
                            text.replace('>1.3.4<', '>1.3.3<'), text.replace('length="15"', 'length="1"'),
                            text.replace('/v1.3.4/', '/v1.3.3/'), text.replace('sparkle:edSignature="fixture"', '')):
                    feed.write_text(bad)
                    with self.assertRaises(ValueError):
                        identity.validate('v1.3.4', '1.3.4', app, feed, archive)

    def test_per_slice_versions_and_sdk_are_fail_closed(self):
        good = 'cmd LC_BUILD_VERSION\n platform 1\n minos 15.0\n sdk 27.3\n'
        contract.validate_slice(good, main=True, minimum='15.0', expected_sdk='27.3')
        contract.validate_slice('cmd LC_VERSION_MIN_MACOSX\n version 10.13\n sdk 14.0',
                                main=False, minimum='15.0', expected_sdk='27.3')
        for bad in (good.replace('platform 1', 'platform 2'), good.replace('platform 1', ''),
                    good.replace('15.0', '15.0.1'), good.replace('15.0', '26.0'),
                    good.replace('27.3', '26.2'), good.replace('27.3', '15.5'),
                    good.replace('27.3', '27.2'), good.replace('sdk 27.3', ''), 'cmd LC_BUILD_VERSION'):
            with self.assertRaises(ValueError):
                contract.validate_slice(bad, main=True, minimum='15.0', expected_sdk='27.3')

    @unittest.skipUnless(shutil.which('xcrun') and shutil.which('lipo'), 'Apple toolchain required')
    def test_only_thin_arm64_with_compatible_minos_passes(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            source = root / 'sample.c'
            source.write_text('int sample(void) { return 0; }\n')
            sdk_path = subprocess.check_output(['xcrun', '--sdk', 'macosx', '--show-sdk-path'], text=True).strip()
            objects = []
            for arch, minimum in [('x86_64', '15.0'), ('arm64', '26.0')]:
                output = root / (arch + '.o')
                subprocess.run(['xcrun', 'clang', '-isysroot', sdk_path, '-arch', arch, '-mmacosx-version-min=' + minimum,
                                '-c', str(source), '-o', str(output)], check=True, capture_output=True)
                objects.append(str(output))
            fat = root / 'universal.o'
            subprocess.run(['lipo', '-create', *objects, '-output', str(fat)], check=True)
            for arch, compatible in [('x86_64', True), ('arm64', False)]:
                text = subprocess.check_output(['otool', '-arch', arch, '-l', str(fat)], text=True)
                if compatible:
                    contract.validate_slice(text, main=False, minimum='15.0', expected_sdk='27.3')
                else:
                    with self.assertRaises(ValueError):
                        contract.validate_slice(text, main=False, minimum='15.0', expected_sdk='27.3')

            # Exercise the complete file iterator, mocking only unrelated Qt deployment checks.
            app = root / 'Fovelle.app'
            (app / 'Contents/MacOS').mkdir(parents=True)
            (app / 'Contents/Info.plist').write_bytes(plistlib.dumps({'LSMinimumSystemVersion': '15.0'}))
            shutil.copy2(fat, app / 'Contents/MacOS/Fovelle')
            expected_sdk = subprocess.check_output(['xcrun', '--sdk', 'macosx', '--show-sdk-version'], text=True).strip()
            with mock.patch.object(contract.bundle, 'verify'):
                with self.assertRaisesRegex(ValueError, 'Expected only arm64'):
                    contract.verify(app, expected_sdk=expected_sdk)
                shutil.copy2(root / 'arm64.o', app / 'Contents/MacOS/Fovelle')
                with self.assertRaisesRegex(ValueError, r'\[arm64\]'):
                    contract.verify(app, expected_sdk=expected_sdk)
                subprocess.run(['xcrun', 'clang', '-isysroot', sdk_path, '-arch', 'arm64', '-mmacosx-version-min=15.0',
                                '-dynamiclib', str(source), '-o', str(root / 'arm64.dylib')], check=True, capture_output=True)
                shutil.copy2(root / 'arm64.dylib', app / 'Contents/MacOS/Fovelle')
                records = contract.verify(app, expected_sdk=expected_sdk)
                self.assertEqual([r['architecture'] for r in records], ['arm64'])
                nested = app / 'Contents/helper'
                shutil.copy2(fat, nested)
                with self.assertRaisesRegex(ValueError, 'Expected only arm64'):
                    contract.verify(app, expected_sdk=expected_sdk)
                shutil.copy2(root / 'x86_64.o', app / 'Contents/MacOS/Fovelle')
                with self.assertRaisesRegex(ValueError, 'Expected only arm64'):
                    contract.verify(app, expected_sdk=expected_sdk)

    @unittest.skipUnless(shutil.which('xcrun') and shutil.which('lipo'), 'Apple toolchain required')
    def test_ghostscript_stager_ignores_slice_headers_and_keeps_dylibs(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            runtime = root / 'runtime with spaces'
            (runtime / 'share/ghostscript').mkdir(parents=True)
            (runtime / 'bin').mkdir()
            library = runtime / 'libfixture.dylib'
            source = root / 'fixture.c'
            source.write_text('int fixture(void) { return 0; }\n')
            clang = ['xcrun', 'clang', '-arch', 'x86_64', '-arch', 'arm64', '-mmacosx-version-min=15.0']
            subprocess.run([*clang, '-dynamiclib', str(source), '-install_name', str(library),
                            '-o', str(library)], check=True, capture_output=True)
            source.write_text('int fixture(void);\nint main(void) { return fixture(); }\n')
            worker = runtime / 'bin/gs'
            subprocess.run([*clang, str(source), str(library), '-o', str(worker)], check=True, capture_output=True)

            app = root / 'Fovelle.app'
            staged = app / 'Contents/Resources/ghostscript'
            env = dict(os.environ, FOVELLE_GHOSTSCRIPT=str(worker), FOVELLE_GHOSTSCRIPT_FORCE_SOURCE='false',
                       FOVELLE_GHOSTSCRIPT_DEPLOYMENT_TARGET='15.0', FOVELLE_GHOSTSCRIPT_ARCHITECTURES='arm64',
                       TMPDIR=directory)
            subprocess.run(['bash', str(ROOT / 'dist/scripts/prepare-ghostscript.sh'), '--output', str(staged)],
                           env=env, check=True, capture_output=True)
            self.assertEqual({p.name for p in (staged / 'lib').iterdir()}, {library.name})
            for binary in [staged / 'bin/gs', staged / 'lib' / library.name]:
                contract.bundle.require_arm64(binary)
            deps = subprocess.check_output(['otool', '-L', str(staged / 'bin/gs')], text=True)
            self.assertIn('@loader_path/../lib/libfixture.dylib', deps)
            self.assertNotIn(str(library), deps)
            # The input remains untouched. Staging may thin it, validation must reject it.
            with self.assertRaisesRegex(ValueError, 'Expected only arm64'):
                contract.bundle.require_arm64(worker)
            copy = root / 'deployed'
            shutil.copy2(worker, copy)
            contract.bundle.require_arm64(copy, thin=True)
            contract.bundle.require_arm64(copy)
            self.assertTrue(os.access(staged / 'bin/gs', os.X_OK))
            shutil.copy2(staged / 'bin/gs', staged / 'lib/gs')
            with self.assertRaisesRegex(ValueError, 'Duplicate Ghostscript'):
                contract.verify(app)

    @unittest.skipUnless(shutil.which('clang-tidy'), 'clang-tidy required')
    def test_tidy_warning_blocks_cpp_and_objcpp(self):
        source = ('namespace std { template<class T> T&& move(T& v) { return static_cast<T&&>(v); } }\n'
                  'struct Value { Value(); Value(const Value&); };\nvoid take(Value);\n'
                  'void f(const Value& v) { take(std::move(v)); }\n')
        with tempfile.TemporaryDirectory() as directory:
            for extension in ('cpp', 'mm'):
                path = Path(directory) / ('example.' + extension)
                path.write_text(source)
                result = subprocess.run(['clang-tidy', str(path), '--config-file=' + str(ROOT / '.clang-tidy'),
                                         '--', '-std=c++17'], capture_output=True, text=True)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn('performance-move-const-arg', result.stdout + result.stderr)

    def test_unsigned_mode_cannot_sign_a_production_update(self):
        env = {key: value for key, value in os.environ.items()
               if not key.startswith(('RELEASE_', 'FOVELLE_', 'APPLE_', 'SPARKLE_'))}
        env.update(RELEASE_UNSIGNED='true', FOVELLE_GENERATE_APPCAST='true')
        result = subprocess.run(['bash', str(ROOT / 'dist/scripts/package-macos-release.sh')],
                                env=env, capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('unsigned compatibility packages cannot generate a release appcast', result.stderr)

    def test_release_workflow_closes_all_gates(self):
        def workflow(name):
            return yaml.load((ROOT / '.github/workflows' / name).read_text(), Loader=yaml.BaseLoader)
        release = workflow('release.yml')
        self.assertEqual(release['jobs']['ci']['uses'], './.github/workflows/build.yml')
        self.assertEqual(release['jobs']['release']['needs'], 'ci')
        build = workflow('build.yml')
        self.assertIn('workflow_call', build['on'])
        self.assertNotEqual(build['concurrency']['group'], release['concurrency']['group'])
        config = next(s for s in build['jobs']['build']['steps'] if s.get('name') == 'Configure')['run']
        self.assertIn('CMAKE_OBJCXX_CLANG_TIDY=clang-tidy', config)
        self.assertIn('FOVELLE_ENABLE_UPDATE_INSTALL_TESTS=ON', config)
        steps = release['jobs']['release']['steps']
        package = next(s for s in steps if s.get('name') == 'Sign, notarize, validate, and package Fovelle')
        self.assertNotIn('if', package)  # manual runs must sign and notarize too
        publish_job = release['jobs']['publish']
        self.assertEqual(publish_job['if'], "github.event_name == 'push'")
        self.assertEqual(publish_job['needs'], 'release')
        runtime, = [s for s in steps if '--signed-tag' in s.get('run', '')]
        self.assertNotIn('if', runtime)
        upload = next(s for s in steps if s.get('with', {}).get('name') == 'signed-release-candidate')
        self.assertLess(steps.index(package), steps.index(runtime))
        self.assertLess(steps.index(runtime), steps.index(upload))
        self.assertIn('needs.release.outputs.feed_sha256', str(publish_job['steps']))
        publish = next(s for s in publish_job['steps'] if s.get('uses', '').startswith('softprops/'))
        self.assertIn('-macOS-arm64.dmg', publish['with']['files'])
        self.assertEqual(publish['with']['prerelease'], 'false')
        self.assertTrue(any('validate-release.py' in s.get('run', '') for s in steps))
        config = next(s for s in steps if s.get('name') == 'Configure')['run']
        self.assertIn('FOVELLE_ENABLE_UPDATE_INSTALL_TESTS=ON', config)
        self.assertIn('signed-release-candidate', str(publish_job['steps']))
        self.assertIn('needs.release.outputs.sha256', str(publish_job['steps']))
        compat = build['jobs']['build']['steps']
        self.assertTrue(any('package-macos-release.sh' in s.get('run', '') and
                            s.get('env', {}).get('RELEASE_UNSIGNED') == 'true' for s in compat))
        package = (ROOT / 'dist/scripts/package-macos-release.sh').read_text()
        signed = package[package.index('# Keep an incomplete'): ]
        positions = [signed.index(token) for token in ('notarize "$CANDIDATE"',
            'staple "$CANDIDATE"', 'install "$CANDIDATE"', 'smoke-release-artifact.py',
            'generate-update-appcast.sh')]
        self.assertEqual(positions, sorted(positions))
        cmake = (ROOT / 'tests/CMakeLists.txt').read_text()
        self.assertGreater(cmake.index('add_test(NAME FovelleUpdateInstall'), cmake.index('# Release acceptance is independent'))


if __name__ == '__main__':
    unittest.main()
