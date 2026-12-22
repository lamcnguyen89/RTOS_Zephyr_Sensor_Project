#!/usr/bin/env bash
# west skips blobs whose checksum already matches and retries incomplete files.
set -Eeuo pipefail
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=zephyr_env.sh
source "$SCRIPT_DIR/zephyr_env.sh"
cd "$ZEPHYR_BASE"

MAX_ATTEMPTS="${MAX_ATTEMPTS:-30}"
if [[ ! "$MAX_ATTEMPTS" =~ ^[1-9][0-9]*$ ]]; then
    printf 'MAX_ATTEMPTS must be a positive integer; got %s.\n' "$MAX_ATTEMPTS" >&2
    exit 2
fi

for ((attempt = 1; attempt <= MAX_ATTEMPTS; attempt++)); do
    printf '\nFetching Espressif blobs (attempt %s/%s). Verified files are reused.\n' \
        "$attempt" "$MAX_ATTEMPTS"
    if west blobs fetch hal_espressif; then
        exit 0
    else
        status=$?
    fi
    # Preserve explicit cancellation instead of starting another download.
    if ((status == 130 || status == 143)); then
        exit "$status"
    fi
    if ((attempt < MAX_ATTEMPTS)); then
        delay=$((2 ** attempt))
        printf 'Blob fetch exited %s; retrying in %s seconds.\n' "$status" "$delay" >&2
        sleep "$delay"
    fi
done
printf 'Blob download failed after %s attempts. Check the network and errors above, then rerun.\n' \
    "$MAX_ATTEMPTS" >&2
printf 'Completed downloads are preserved; no build or flash will proceed.\n' >&2
exit "$status"
