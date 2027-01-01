#!/bin/bash
# Expose only the provisioned toolchain to subsequent steps.
set -euo pipefail
tools="${FOVELLE_CI_TOOLS:-$HOME/fovelle-ci/tools}"
qt="${FOVELLE_CI_QT:-$HOME/Qt/6.11.2/macos}"
for tool in python python3 cmake ninja clang-tidy clang-format; do test -x "$tools/bin/$tool"; done
test -x "$qt/bin/macdeployqt"
test -f "$qt/plugins/imageformats/libqwebp.dylib"
test -x /opt/homebrew/bin/gs
printf '%s\n' /opt/homebrew/bin "$qt/bin" "$tools/bin" >> "$GITHUB_PATH"
printf 'QT_ROOT_DIR=%s\nCMAKE_PREFIX_PATH=%s\n' "$qt" "$qt" >> "$GITHUB_ENV"
