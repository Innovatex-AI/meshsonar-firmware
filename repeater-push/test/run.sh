#!/usr/bin/env bash
# Runs the tests on a computer and rewrites the shared examples (vectors.json).
set -euo pipefail
cd "$(dirname "$0")"
out=$(mktemp)
flags="-std=c++17 -Wall -Wextra -Werror"
g++ $flags -o "$out" test_codec.cpp ../StatsPushCodec.cpp
"$out" > vectors.json
g++ $flags -Istubs -o "$out" test_push.cpp ../StatsPush.cpp ../StatsPushCodec.cpp
"$out"
rm -f "$out"
