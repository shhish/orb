#!/usr/bin/env bash
# idf.py for an Orb 2 project directory: os/idf.sh bench build
# Builds wait for a machine slot, since this Mac also runs live services.
set -euo pipefail

os_dir="$(cd "$(dirname "$0")" && pwd)"
project="$os_dir/$1"
shift

export IDF_PATH="${IDF_PATH:-$HOME/esp/esp-idf}"
export IDF_PYTHON_ENV_PATH="$HOME/.espressif/python_env/idf6.1_py3.13_env"
# shellcheck disable=SC1091
. "$IDF_PATH/export.sh" >/dev/null

export IDF_PY_BUILD_JOBS=4 CMAKE_BUILD_PARALLEL_LEVEL=4
# Reuse objects across reconfigures and project directories.
if command -v ccache >/dev/null; then
    export IDF_CCACHE_ENABLE=1 CCACHE_MAXSIZE=2G
fi
lease="$HOME/workspace/projects/tools/sim-lease"
if [[ -x "$lease" && " $* " == *" build "* ]]; then
    exec "$lease" run --class build --owner orb -- nice idf.py -C "$project" "$@"
fi
exec idf.py -C "$project" "$@"
