#!/usr/bin/env bash
# Source this file from any directory to use this project's Zephyr installation.
ZEPHYR_PROJECT_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd -P)"
export ZEPHYR_PROJECT_ROOT
export ZEPHYR_BASE="$ZEPHYR_PROJECT_ROOT/zephyr"
export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
export ZEPHYR_SDK_INSTALL_DIR="$ZEPHYR_PROJECT_ROOT/zephyr-sdk-0.17.2"
export XDG_CACHE_HOME="$ZEPHYR_PROJECT_ROOT/.cache"
export PIP_CACHE_DIR="$XDG_CACHE_HOME/pip"
export CCACHE_DIR="$XDG_CACHE_HOME/ccache"
export TMPDIR="$XDG_CACHE_HOME/tmp"
export WEST_CONFIG_GLOBAL="$XDG_CACHE_HOME/westconfig"
export PYTHONNOUSERSITE=1
mkdir -p "$TMPDIR" "$PIP_CACHE_DIR" "$CCACHE_DIR"
if [[ -f "$ZEPHYR_PROJECT_ROOT/.venv/bin/activate" ]]; then
    # shellcheck disable=SC1091
    source "$ZEPHYR_PROJECT_ROOT/.venv/bin/activate"
fi
