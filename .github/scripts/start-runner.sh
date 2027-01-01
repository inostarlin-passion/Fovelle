#!/bin/bash
# Run from a reviewed checkout, in a fresh macOS GUI session. Never install a service.
set -euo pipefail
umask 077
role=${1:-}
sha=${2:-}
run=${3:-}
if ! [[ "$role" =~ ^(build|sign|publish)$ && "$sha" =~ ^[0-9a-f]{40}$ && "$run" =~ ^[1-9][0-9]*$ ]]; then
    echo "Usage: bash .github/scripts/start-runner.sh build|sign|publish <approved-commit-sha> <run-id>" >&2
    exit 2
fi
repo=inostarlin-passion/Fovelle
api="repos/$repo/actions"
scripts="$(cd "$(dirname "$0")" && pwd)"
tools="${FOVELLE_CI_TOOLS:-$HOME/fovelle-ci/tools}"
qt="${FOVELLE_CI_QT:-$HOME/Qt/6.11.2/macos}"
export MACOSX_DEPLOYMENT_TARGET=15.0 DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
export PATH="$tools/bin:$qt/bin:/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin"
test "$(stat -f %Su /dev/console)" = "$(id -un)"
scratch="$(mktemp -d /private/tmp/fovelle-ci.XXXXXXXX)"
runner_id=
cleanup() {
    if [[ -n "$runner_id" ]] && gh api "$api/runners/$runner_id" --silent 2>/dev/null; then
        gh api -X DELETE "$api/runners/$runner_id" --silent || echo "Check runner $runner_id manually" >&2
    fi
    rm -rf "$scratch"
}
trap cleanup EXIT
cd "$scratch"
python "$scripts/verify_environment.py" --lane main --output preflight.json
command -v gs >/dev/null
test -x "$qt/bin/macdeployqt"
test -f "$qt/plugins/imageformats/libqwebp.dylib"
mkdir home policy runner
install -m 700 "$scripts/runner-guard.sh" policy/check.sh
printf '%s\n' "$role" > policy/role
printf '%s\n' "$sha" > policy/allowed-sha
printf '%s\n' "$run" > policy/run-id
gh api "$api/runs/$run" > run.json
python - "$sha" "$role" <<'PY'
import json, sys
with open("run.json") as f:
    r = json.load(f)
if r["head_sha"] != sys.argv[1] or r["status"] not in ("queued", "in_progress", "waiting"):
    sys.exit("Expected an active run for the approved SHA")
release = r["path"] == ".github/workflows/release.yml"
if not release and (sys.argv[2] != "build" or r["path"] != ".github/workflows/build.yml"):
    sys.exit("Unexpected workflow or role")
main = r["head_branch"] == "main"
tag = release and r["event"] == "push" and r["head_branch"].startswith("v")
if not (tag or (main and r["event"] == "workflow_dispatch") or
        (main and not release and r["event"] == "push")) or (sys.argv[2] == "publish" and not tag):
    sys.exit("Untrusted event, ref or role")
PY
gh api "$api/runners/downloads" --jq '.[] | select(.os=="osx" and .architecture=="arm64") | [.download_url,.sha256_checksum] | @tsv' > download
read -r url checksum < download
[[ "$url" == https://github.com/actions/runner/releases/download/* && "$checksum" =~ ^[0-9a-f]{64}$ ]]
curl -fsSL --retry 3 "$url" -o runner.tgz
echo "$checksum  runner.tgz" | shasum -a 256 -c -
tar xzf runner.tgz -C runner
gh api "$api/runners/generate-jitconfig" -f name="fovelle-$role-$run-$(uuidgen)" \
    -F runner_group_id=1 -f 'labels[]=self-hosted' -f 'labels[]=macOS' -f 'labels[]=ARM64' \
    -f 'labels[]=fovelle-27' -f "labels[]=fovelle-$role" -f "labels[]=fovelle-$run" > config.json
runner_id="$(python -c 'import json; print(json.load(open("config.json"))["runner"]["id"])')"
config="$(python -c 'import json; print(json.load(open("config.json"))["encoded_jit_config"])')"
rm config.json
cd runner
env -i HOME="$scratch/home" PATH="$PATH" USER="$(id -un)" LANG=en_US.UTF-8 \
    FOVELLE_CI_TOOLS="$tools" FOVELLE_CI_QT="$qt" \
    ACTIONS_RUNNER_HOOK_JOB_STARTED="$scratch/policy/check.sh" \
    ./run.sh --jitconfig "$config"
