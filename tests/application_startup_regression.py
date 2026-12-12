#!/usr/bin/env python3
"""Verify that the real Cocoa app loads each CLI file and exits cleanly."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main():
    app = Path(sys.argv[1]).resolve()
    fixture = Path(__file__).parent / 'data' / 'focus_transparency.png'
    env = dict(os.environ, QT_QPA_PLATFORM='cocoa', FOVELLE_DEPLOYMENT_PROBE='1',
               FOVELLE_DISABLE_AUTO_UPDATE_CHECK='1', FOVELLE_SYSTEM_PROBE='1',
               FOVELLE_SYSTEM_PROBE_DELAY_MS='3000')
    if qt_core := env.pop('FOVELLE_TEST_QT_CORE', None):
        library = Path(qt_core)
        framework = next((parent for parent in library.parents
                          if parent.suffix == '.framework'), None)
        if framework is None:
            env['DYLD_LIBRARY_PATH'] = str(library.parent)
        else:
            env['DYLD_FRAMEWORK_PATH'] = str(framework.parent)
    with tempfile.TemporaryDirectory(prefix='fovelle-cli-launch-') as temporary:
        paths = [Path(temporary) / name for name in ('first.png', 'second image.png')]
        for path in paths:
            shutil.copyfile(fixture, path)
        result = subprocess.run([app, *paths], env=env, capture_output=True, text=True,
                                timeout=20)
    lines = [line for line in result.stderr.splitlines() if 'FOVELLE_SYSTEM_PROBE ' in line]
    if result.returncode or len(lines) != 1 or 'windows=2 ' not in lines[0] or ' loaded=2' not in lines[0]:
        raise AssertionError(f'Expected two loaded windows and a successful exit: {result}')


if __name__ == '__main__':
    main()
