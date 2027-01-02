#!/usr/bin/env bash
# Build a repeater firmware with stats push, for any MeshCore repeater environment.
#   build.sh <meshcore-dir> <platformio-env> [extra -D flags]
# e.g. build.sh ~/MeshCore heltec_v4_repeater_observer_mqtt
#      build.sh ~/MeshCore RAK_4631_repeater
# Test builds may report every 10 minutes, with everything in every report:
#   build.sh <dir> <env> -D STATS_PUSH_MIN_MINUTES=10 -D STATS_PUSH_ALWAYS_FULL=1
set -euo pipefail
[ $# -ge 2 ] || { sed -n 2,8p "$0"; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
dir=$1 env=$2
shift 2
python3 "$here/apply.py" "$dir"
cd "$dir"
PLATFORMIO_BUILD_FLAGS="-D WITH_STATS_PUSH ${*:-}" pio run -e "$env"
