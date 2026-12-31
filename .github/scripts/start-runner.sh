#!/bin/bash
# Inside a disposable macOS GUI guest only. Run from an unpacked Actions runner.
set -euo pipefail
umask 077
[[ "${1:-}" == build || "${1:-}" == sign ]] && [[ "${2:-}" =~ ^[0-9a-f]{40}$ ]] || {
    echo "Usage: bash /trusted/.github/scripts/start-runner.sh build|sign <approved-commit-sha>" >&2
    exit 2
}
test "${FOVELLE_DISPOSABLE_GUEST:-}" = 1 || { echo 'Disposable guest required' >&2; exit 1; }
test -x ./config.sh && test -x ./run.sh && test ! -e .runner || exit 1
scripts="$(cd "$(dirname "$0")" && pwd)"
export MACOSX_DEPLOYMENT_TARGET=15.0 DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
export PATH="${FOVELLE_CI_TOOLS:-$HOME/fovelle-ci/tools}/bin:${FOVELLE_CI_QT:-$HOME/Qt/6.11.2/macos}/bin:/opt/homebrew/bin:$PATH"
test "$(stat -f %Su /dev/console)" = "$(id -un)"
python "$scripts/verify_environment.py" --lane main --output preflight.json
python -c 'import dmgbuild, PIL, yaml'
command -v gs >/dev/null
policy="$(mktemp -d "${TMPDIR:-/tmp}/fovelle-policy.XXXXXX")"
install -m 700 "$scripts/runner-guard.sh" "$policy/check.sh"
printf '%s\n' "$1" > "$policy/role"
printf '%s\n' "$2" > "$policy/allowed-sha"
export ACTIONS_RUNNER_HOOK_JOB_STARTED="$policy/check.sh"
read -rs -p 'One-time registration token: ' token
printf '\n'
./config.sh --unattended --ephemeral --url https://github.com/inostarlin-passion/Fovelle \
    --name "fovelle-$1-$(uuidgen)" --labels "fovelle-27,fovelle-$1" --token "$token"
unset token
exec ./run.sh
