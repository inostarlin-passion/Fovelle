#!/bin/bash
# Install outside _work in the disposable guest, before accepting any job.
set -euo pipefail
root="$(cd "$(dirname "$0")" && pwd)"
test "${GITHUB_REPOSITORY:-}" = inostarlin-passion/Fovelle
test "${GITHUB_SHA:-}" = "$(cat "$root/allowed-sha")"
case "${GITHUB_EVENT_NAME:-}:${GITHUB_REF:-}" in
    push:refs/heads/main|workflow_dispatch:refs/heads/main|push:refs/tags/v*) ;;
    *) echo "Refusing an untrusted event or ref" >&2; exit 1 ;;
esac
case "$(cat "$root/role"):${GITHUB_JOB:-}" in
    build:build|sign:release) ;;
    *) echo "Unexpected job for this runner" >&2; exit 1 ;;
esac
