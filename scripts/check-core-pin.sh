#!/usr/bin/env bash
# Fails unless core/MeshCore is an UNMODIFIED checkout of an official MeshCore release tag.
#   - the submodule remote is the official repo (github.com/meshcore-dev/MeshCore or the older ripplebiz/MeshCore)
#   - HEAD is exactly at a release tag (companion-vX.Y.Z, repeater-vX.Y.Z, room-server-vX.Y.Z, vX.Y.Z)
#   - the commit the superproject records (gitlink) is that same commit
#   - no local changes, staged or untracked files inside the submodule
# Optional: EXPECTED_TAG=companion-v1.19.0 scripts/check-core-pin.sh  (also require that exact tag).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CORE="$ROOT/core/MeshCore"
fail() { echo "check-core-pin: FAIL: $*" >&2; exit 1; }

[ -e "$CORE/.git" ] || fail "core/MeshCore is not checked out (git submodule update --init)"
url="$(git -C "$CORE" remote get-url origin 2>/dev/null || true)"
case "$url" in
  https://github.com/meshcore-dev/MeshCore|https://github.com/meshcore-dev/MeshCore.git|git@github.com:meshcore-dev/MeshCore.git) ;;
  https://github.com/ripplebiz/MeshCore|https://github.com/ripplebiz/MeshCore.git|git@github.com:ripplebiz/MeshCore.git) ;;
  *) fail "submodule remote is '$url', not the official MeshCore repo" ;;
esac
grep -q 'url = https://github.com/meshcore-dev/MeshCore' "$ROOT/.gitmodules" || fail ".gitmodules does not point at github.com/meshcore-dev/MeshCore"

head="$(git -C "$CORE" rev-parse HEAD)"
tags="$(git -C "$CORE" tag --points-at HEAD | grep -E '^((companion|repeater|room-server)-)?v[0-9]+\.[0-9]+\.[0-9]+$' || true)"
[ -n "$tags" ] || fail "core/MeshCore HEAD $head is not at an official release tag"
if [ -n "${EXPECTED_TAG:-}" ]; then
  echo "$tags" | grep -qx "$EXPECTED_TAG" || fail "core/MeshCore is at '$(echo $tags)', expected $EXPECTED_TAG"
fi
# the tag must be the one the official repo published: a tag object or commit we did not invent locally
for t in $tags; do
  [ "$(git -C "$CORE" rev-list -n1 "$t")" = "$head" ] || fail "tag $t does not resolve to HEAD"
done

gitlink="$(git -C "$ROOT" ls-tree HEAD core/MeshCore | awk '{print $3}')"
[ "$gitlink" = "$head" ] || fail "the superproject records $gitlink but core/MeshCore is at $head (commit the submodule bump, or git submodule update)"

dirty="$(git -C "$CORE" status --porcelain --untracked-files=all)"
[ -z "$dirty" ] || { echo "$dirty" | head -20 >&2; fail "core/MeshCore has local changes (it must never be patched)"; }

echo "check-core-pin: OK core/MeshCore at $(echo $tags | tr '\n' ' ')($head), clean, from $url"
