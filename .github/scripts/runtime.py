"""Test only the exact, downloaded candidate. Never build on the target OS."""
import argparse
import hashlib
import json
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / 'dist/scripts'


def check_host(major):
    facts = dict(system=platform.system(), os=platform.mac_ver()[0], arch=platform.machine())
    if (facts['system'], facts['os'].split('.')[0], facts['arch']) != ('Darwin', major, 'arm64'):
        raise ValueError(f'Expected macOS {major} arm64, observed {facts}')
    return facts


def verify_digest(candidate, expected):
    with candidate.open('rb') as stream:
        digest = hashlib.file_digest(stream, 'sha256').hexdigest()
    if digest != expected:
        raise ValueError(f'Wrong candidate digest {digest}')
    return digest


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--os', choices=('15', '26', '27'), required=True)
    parser.add_argument('--sha256', required=True)
    parser.add_argument('--image', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--signed-tag')
    args = parser.parse_args()
    out = args.output
    out.mkdir(parents=True, exist_ok=True)
    record = check_host(args.os)
    record['sha256'] = verify_digest(args.image, args.sha256)
    record['signed_tag'] = args.signed_tag
    (out / 'runtime.json').write_text(json.dumps(record, indent=2) + '\n')

    def run(script, *params):
        subprocess.run([sys.executable, SCRIPTS / script, *params], check=True)

    if args.signed_tag:
        run('verify-dmg-install.py', args.image, '--tag', args.signed_tag, '--appcast',
            args.image.parent / 'build/update-release/appcast.xml', '--output', out)
    else:
        with tempfile.TemporaryDirectory() as d:
            app = Path(d) / 'Fovelle.app'
            run('release_dmg.py', 'install', args.image, app)
            subprocess.run(['codesign', '--verify', '--deep', '--strict', app], check=True)
            run('verify-release-artifact.py', app, '--version', (ROOT / 'VERSION').read_text().strip(),
                '--output', out / 'architecture.json')
            run('smoke-release-artifact.py', app, '--output', out)
    verify_digest(args.image, args.sha256)
    print(f'Accepted {args.image.name} on {record}')


if __name__ == '__main__':
    main()
