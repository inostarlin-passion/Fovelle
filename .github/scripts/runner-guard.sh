#!/bin/bash
# This file runs outside the checkout before workflow steps.
set -euo pipefail
root="$(cd "$(dirname "$0")" && pwd)"
test "${GITHUB_REPOSITORY:-}" = inostarlin-passion/Fovelle
test "${GITHUB_SHA:-}" = "$(cat "$root/allowed-sha")"
test "${GITHUB_RUN_ID:-}" = "$(cat "$root/run-id")"
case "${GITHUB_EVENT_NAME:-}:${GITHUB_REF:-}" in
    push:refs/heads/main|workflow_dispatch:refs/heads/main|push:refs/tags/v*) ;;
    *) echo "Refusing an untrusted event or ref" >&2; exit 1 ;;
esac
case "$(cat "$root/role"):${GITHUB_JOB:-}" in
    build:build) ;;
    sign:release) [[ "$GITHUB_REF" == refs/tags/v* || "$GITHUB_EVENT_NAME" == workflow_dispatch ]] ;;
    publish:publish) [[ "$GITHUB_REF" == refs/tags/v* ]] ;;
    *) echo "Unexpected job for this runner" >&2; exit 1 ;;
esac
