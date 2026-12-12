#!/usr/bin/env python3
"""A removed bundle plugin must be restored by an ordinary Ninja rebuild."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile


def main():
    cmake, build, bundle = sys.argv[1:]
    plugin = Path(bundle) / 'Contents/PlugIns/platforms/libqoffscreen.dylib'
    with tempfile.TemporaryDirectory(prefix='fovelle-offscreen-plugin-') as temporary:
        backup = Path(temporary) / plugin.name
        shutil.copy2(plugin, backup)
        plugin.unlink()
        restored = False
        try:
            subprocess.run([cmake, '--build', build, '--target', 'Fovelle', '--parallel', '2'],
                           check=True)
            restored = plugin.is_file() and plugin.read_bytes() == backup.read_bytes()
            if not restored:
                raise AssertionError(f'Incremental build did not restore {plugin}')
        finally:
            if not restored:
                shutil.copy2(backup, plugin)


if __name__ == '__main__':
    main()
