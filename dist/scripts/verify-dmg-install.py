#!/usr/bin/env python3
"""Accept the downloaded release on a clean macOS runner before publishing."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import time
from urllib.request import urlopen

from release_dmg import install, run, validate_ticket

SCRIPTS = Path(__file__).resolve().parent
ASSET = re.compile(r'Fovelle-(v[0-9]+\.[0-9]+\.[0-9]+)-macOS-(?:universal|arm64)\.(zip|dmg)')
TAG = re.compile(r'v([0-9]+)\.([0-9]+)\.([0-9]+)')


def version(tag):
    match = TAG.fullmatch(tag)
    return tuple(map(int, match.groups())) if match else ()


def prior_asset(repository, candidate):
    # gh authenticates API requests with the read-only workflow token.
    pages = json.loads(subprocess.check_output([
        'gh', 'api', '--paginate', '--slurp', f'repos/{repository}/releases?per_page=100',
    ]))
    builds = []
    for page in pages:
        for release in page:
            tag = release['tag_name']
            released = version(tag)
            if release['draft'] or release['prerelease'] or not released or released >= version(candidate):
                continue
            for asset in release['assets']:
                match = ASSET.fullmatch(asset['name'])
                if match and match[1] == tag:
                    builds.append((released, match[2] == 'dmg', tag, asset['name']))
    if not builds:
        raise ValueError('No previous stable Fovelle artifact is available for upgrade acceptance')
    _, _, tag, name = max(builds)
    return tag, name


def app_info(app, expected):
    run('/usr/bin/codesign', '--verify', '--deep', '--strict', app)
    validate_ticket(app)
    run('/usr/sbin/spctl', '--assess', '--type', 'execute', '--ignore-cache', app)
    with (app / 'Contents/Info.plist').open('rb') as stream:
        info = plistlib.load(stream)
    if any(info[key] != expected[1:] for key in ('CFBundleVersion', 'CFBundleShortVersionString')):
        raise ValueError(f'Unexpected version at {app}, expected {expected}')
    return info['CFBundleIdentifier']


def smoke(app, output, *, upgrade_baseline=False):
    flags = ['--upgrade-baseline'] if upgrade_baseline else []
    run(sys.executable, SCRIPTS / 'smoke-release-artifact.py', app, '--output', output, *flags)


def accept(candidate, tag, feed, output, repository):
    if candidate.name != f'Fovelle-{tag}-macOS-arm64.dmg':
        raise ValueError('Expected the arm64 release DMG for this tag')
    previous_tag, name = prior_asset(repository, tag)
    output.mkdir(parents=True, exist_ok=True)
    quarantine = '0083;' + format(int(time.time()), 'x') + ';Fovelle Release Acceptance;'
    with tempfile.TemporaryDirectory(prefix='fovelle-clean-install-') as temporary:
        root = Path(temporary)
        downloads = root / 'Downloads'
        downloads.mkdir()
        downloaded = downloads / candidate.name
        shutil.copy2(candidate, downloaded)
        run('/usr/bin/xattr', '-w', 'com.apple.quarantine', quarantine, downloaded)
        previous = downloads / name
        url = f'https://github.com/{repository}/releases/download/{previous_tag}/{name}'
        with urlopen(url, timeout=60) as response, previous.open('wb') as target:
            shutil.copyfileobj(response, target)
        run('/usr/bin/xattr', '-w', 'com.apple.quarantine', quarantine, previous)

        applications = root / 'Applications'
        applications.mkdir()
        app = applications / 'Fovelle.app'
        install(downloaded, app, signed=True)
        identifier = app_info(app, tag)
        run(sys.executable, SCRIPTS / 'verify-release-artifact.py', app, '--version', tag[1:],
            '--output', output / 'architecture.json')
        run(sys.executable, SCRIPTS / 'validate-release.py', '--tag', tag,
            '--app', app, '--appcast', feed, '--archive', downloaded)
        smoke(app, output / 'fresh-install')

        # Model Finder Replace at the same destination without writing to the
        # host's Applications directory or merging obsolete bundle contents.
        app.rename(root / 'fresh.app')
        if previous.suffix == '.dmg':
            install(previous, app, signed=True)
        else:
            run('/usr/bin/ditto', '-x', '-k', previous, applications)
        if app_info(app, previous_tag) != identifier:
            raise ValueError('Previous release has a different bundle identifier')
        smoke(app, output / 'previous-release', upgrade_baseline=True)
        app.rename(root / 'replaced.app')
        install(downloaded, app, signed=True)
        if app_info(app, tag) != identifier:
            raise ValueError('Upgrade changed the bundle identifier')
        run(sys.executable, SCRIPTS / 'verify-release-artifact.py', app, '--version', tag[1:],
            '--output', output / 'replacement-architecture.json')
        smoke(app, output / 'replaced-install')

        with downloaded.open('rb') as stream:
            digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        (output / 'install.json').write_text(json.dumps({
            'candidate': tag, 'previous': previous_tag, 'previous_url': url,
            'sha256': digest, 'fresh_install': 'passed', 'replacement': 'passed',
        }, indent=2) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('candidate', type=Path)
    parser.add_argument('--tag', required=True)
    parser.add_argument('--appcast', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    accept(args.candidate, args.tag, args.appcast, args.output, os.environ['GITHUB_REPOSITORY'])
