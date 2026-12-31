#!/usr/bin/env python3
"""Run the final installed app with Cocoa and its bundled EPS runtime, without developer overrides."""
import argparse
import json
import os
import re
import hashlib
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib


def smoke(app, output, *, upgrade_baseline=False):
    app = Path(app).resolve()
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    env = {key: value for key, value in os.environ.items()
           if not key.startswith(('QT_', 'DYLD_', 'GS_', 'FOVELLE_', 'APPLE_', 'SPARKLE_', 'GITHUB_', 'ACTIONS_'))}
    env.update(PATH='/usr/bin:/bin:/usr/sbin:/sbin', QT_QPA_PLATFORM='cocoa',
               FOVELLE_DEPLOYMENT_PROBE='1', FOVELLE_DISABLE_AUTO_UPDATE_CHECK='1')
    executable = str(app / 'Contents/MacOS/Fovelle')
    records = []

    def run(name, command, payload=None):
        result = subprocess.run(command, env=env, input=payload, text=True, capture_output=True, timeout=30)
        log = result.stdout + result.stderr
        (output / (name + '.log')).write_text(log)
        if result.returncode:
            raise ValueError(f'{name} failed ({result.returncode}): {log}')
        records.append({'name': name, 'returncode': result.returncode})
        return result.stdout if payload is not None else log

    run('startup', [executable, '--version'])
    if not upgrade_baseline:
        gs = app / 'Contents/Resources/ghostscript/bin/gs'
        if run('ghostscript', [str(gs), '--version']).strip() != '10.07.1':
            raise ValueError('Final package must use the pinned Ghostscript 10.07.1 runtime')
    with tempfile.TemporaryDirectory(prefix='fovelle-artifact-smoke-') as directory:
        root = Path(directory)

        def chunk(kind, data):
            return struct.pack('!I', len(data)) + kind + data + struct.pack('!I', zlib.crc32(kind + data))

        (root / 'sample.png').write_bytes(b'\x89PNG\r\n\x1a\n' +
            chunk(b'IHDR', struct.pack('!2I5B', 2, 2, 8, 2, 0, 0, 0)) +
            chunk(b'IDAT', zlib.compress(b'\x00' + b'\xff\x00\x00' * 2 + b'\x00' + b'\xff\x00\x00' * 2)) +
            chunk(b'IEND', b''))
        (root / 'sample.svg').write_text('<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32"><rect width="32" height="32" fill="red"/></svg>')
        (root / 'sample.eps').write_text('%!PS-Adobe-3.0 EPSF-3.0\n%%BoundingBox: 0 0 32 32\n1 0 0 setrgbcolor\n0 0 32 32 rectfill\nshowpage\n%%EOF\n')
        extensions = ('png',) if upgrade_baseline else ('png', 'svg', 'eps')
        for extension in extensions:
            env['FOVELLE_ARTIFACT_IMAGE'] = str(root / ('sample.' + extension))
            if 'FOVELLE_ARTIFACT_DECODE_OK' not in run(extension, [executable]):
                raise ValueError(f'{extension}: no successful real application decode was observed')
        del env['FOVELLE_ARTIFACT_IMAGE']
        if not upgrade_baseline:
            # Open real HDR fixtures in a window with native Cocoa and isolated settings.
            fixtures = Path(__file__).resolve().parents[2] / 'tests/data/portable-hdr'
            manifest = json.loads((fixtures / 'manifest.json').read_text())
            env.update(FOVELLE_SYSTEM_PROBE='1', FOVELLE_SYSTEM_PROBE_DELAY_MS='3500')
            for name in ('gain-map.jpg', 'bayer.dng'):
                sample = fixtures / name
                if hashlib.sha256(sample.read_bytes()).hexdigest() != manifest[name]:
                    raise ValueError(f'Invalid fixture {name}')
                log = run('window-' + name, [executable, str(sample)])
                if not re.search(r'FOVELLE_SYSTEM_PROBE windows=1 maximized=(true|false) loaded=1\b', log):
                    raise ValueError(f'Window did not load {name}: {log}')
            del env['FOVELLE_SYSTEM_PROBE'], env['FOVELLE_SYSTEM_PROBE_DELAY_MS']
            converted = root / 'converted'
            converted.mkdir()
            signatures = {
                'jpg': (b'\xff\xd8',),
                'png': (b'\x89PNG\r\n\x1a\n',),
                'webp': (b'RIFF',),
                'gif': (b'GIF87a', b'GIF89a'),
                'bmp': (b'BM',),
                'tiff': (b'II*\x00', b'MM\x00*'),
            }
            original = (root / 'sample.png').read_bytes()
            for target, prefixes in signatures.items():
                payload = json.dumps({
                    'sources': [str(root / 'sample.png')], 'directory': str(converted),
                    'target': target, 'approved': True,
                })
                result = json.loads(run('convert-' + target, [executable, '--conversion-run'], payload))
                rows = result.get('results', [])
                if len(rows) != 1 or rows[0]['status'] != 'published':
                    raise ValueError(f'{target}: no published conversion: {result}')
                data = Path(rows[0]['path']).read_bytes()
                if not data.startswith(prefixes) or (target == 'webp' and data[8:12] != b'WEBP'):
                    raise ValueError(f'{target}: incorrect conversion signature')
            if (root / 'sample.png').read_bytes() != original:
                raise ValueError('Conversion changed its input')
    (output / 'smoke.json').write_text(json.dumps({'passed': True, 'checks': records}, indent=2) + '\n')
    if upgrade_baseline:
        print('Previous installed app: Cocoa startup and PNG decode passed')
    else:
        print('Final installed app: Cocoa startup, PNG/SVG/EPS decode, six conversion formats and pinned Ghostscript passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('app', type=Path)
    parser.add_argument('--output', type=Path, default=Path(os.environ.get(
        'FOVELLE_RELEASE_EVIDENCE_DIR', 'build/test-results/release-artifact')))
    parser.add_argument('--upgrade-baseline', action='store_true',
                        help='Check the previous release can launch and decode an image')
    args = parser.parse_args()
    smoke(args.app, args.output, upgrade_baseline=args.upgrade_baseline)
