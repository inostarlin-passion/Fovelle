#!/usr/bin/env python3
"""Build the Finder drag-install image and copy verified read-only media."""

import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import plistlib
import subprocess
import sys
import tempfile

WINDOW = (540, 308)
BACKGROUND = (520, 220)
APP_ICON = (140, 110)
APPLICATIONS_ICON = (400, 110)


def run(*args):
    subprocess.run(args, check=True)


def build(app, image):
    from dmgbuild import build_dmg
    from PIL import Image, ImageDraw

    app = app.resolve(strict=True)
    if app.suffix != '.app' or not app.is_dir() or image.suffix != '.dmg':
        raise ValueError('Expected an application bundle and a .dmg output')
    with tempfile.TemporaryDirectory(prefix='fovelle-dmg-') as temporary:
        root = Path(temporary)
        canvas = Image.new('RGB', (BACKGROUND[0] * 2, BACKGROUND[1] * 2), '#f5f6f8')
        # Keep all instructions in the native Finder icons and the centered arrow.
        arrow = [(235, 106), (282, 106), (282, 95), (305, 110),
                 (282, 125), (282, 114), (235, 114)]
        ImageDraw.Draw(canvas).polygon([(x * 2, y * 2) for x, y in arrow], fill='#64748b')
        background = root / 'install.png'
        background_2x = root / 'install@2x.png'
        canvas.save(background_2x)
        canvas.resize(BACKGROUND, Image.Resampling.LANCZOS).save(background)
        staged = root / image.name
        build_dmg(str(staged), 'Fovelle', settings={
            'format': 'UDZO',
            'filesystem': 'HFS+',
            'compression_level': 9,
            'files': [str(app)],
            'symlinks': {'Applications': '/Applications'},
            'background': str(background),
            'window_rect': ((160, 150), WINDOW),
            'icon_size': 88,
            'text_size': 14,
            'icon_locations': {app.name: APP_ICON, 'Applications': APPLICATIONS_ICON},
        })
        # Validate the volume before making it available for signing.
        with mounted(staged) as volume:
            verify_layout(volume, app.name)
        image.parent.mkdir(parents=True, exist_ok=True)
        # The temporary directory may live on a different filesystem.
        with tempfile.TemporaryDirectory(dir=image.parent) as destination:
            ready = Path(destination) / image.name
            run('/usr/bin/ditto', staged, ready)
            ready.replace(image)


@contextmanager
def mounted(image):
    with tempfile.TemporaryDirectory(prefix='fovelle-mount-') as temporary:
        point = Path(temporary) / 'volume'
        point.mkdir()
        run('/usr/bin/hdiutil', 'attach', '-readonly', '-nobrowse', '-noautoopen',
            '-mountpoint', point, image)
        try:
            if not (os.statvfs(point).f_flag & os.ST_RDONLY):
                raise ValueError('Disk image must mount read-only')
            yield point
        finally:
            run('/usr/bin/hdiutil', 'detach', point)


def verify_layout(volume, app_name):
    from ds_store import DSStore

    visible = {item.name for item in volume.iterdir() if not item.name.startswith('.')}
    link = volume / 'Applications'
    app = volume / app_name
    if (visible != {app_name, link.name} or not app.is_dir() or app.is_symlink()
            or not link.is_symlink() or os.readlink(link) != '/Applications'):
        raise ValueError('DMG must contain exactly the application and the /Applications link')
    if not (volume / '.background.tiff').is_file():
        raise ValueError('Finder background is missing')
    with DSStore.open(str(volume / '.DS_Store'), 'r') as store:
        if (store[app_name]['Iloc'] != APP_ICON or store[link.name]['Iloc'] != APPLICATIONS_ICON
                or not store['.']['icvp'].get('backgroundImageAlias')
                or store['.']['bwsp']['ShowSidebar']):
            raise ValueError('Invalid Finder drag-install layout')
    return app


def validate_ticket(path):
    run(sys.executable, Path(__file__).with_name('stapler-with-retry.py'), 'validate', path)


def verify_image(image, signed):
    info = plistlib.loads(subprocess.check_output(['/usr/bin/hdiutil', 'imageinfo', '-plist', image]))
    if info.get('Format') != 'UDZO':
        raise ValueError('Release image must use UDZO')
    run('/usr/bin/hdiutil', 'verify', image)
    if signed:
        run('/usr/bin/codesign', '--verify', '--verbose=2', image)
        validate_ticket(image)
        run('/usr/sbin/spctl', '--assess', '--type', 'open', '--context',
            'context:primary-signature', '--verbose=4', '--ignore-cache', image)


def install(image, destination, signed):
    verify_image(image, signed)
    if destination.exists() or destination.is_symlink():
        raise FileExistsError(destination)
    with mounted(image) as volume:
        source = verify_layout(volume, destination.name)
        run('/usr/bin/ditto', source, destination)
    run('/usr/bin/codesign', '--verify', '--deep', '--strict', destination)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    create = sub.add_parser('build')
    create.add_argument('app', type=Path)
    create.add_argument('image', type=Path)
    copy = sub.add_parser('install')
    copy.add_argument('image', type=Path)
    copy.add_argument('destination', type=Path)
    copy.add_argument('--signed', action='store_true')
    args = parser.parse_args()
    if args.command == 'build':
        build(args.app, args.image)
    else:
        install(args.image, args.destination, args.signed)
