#!/bin/sh
# Check the release versions before a release is built:
# - the inherited Aegisub version in meson.build has an entry in the metainfo
#   release list, as before;
# - Aegisub Workbench's own version (workbench_version in meson.build) has
#   release notes in docs/release-notes/aeg-v<version>.md;
# - a tag, when given, is aeg-v<workbench_version>. Upstream Aegisub's v3.x
#   tags are not this project's releases (Q01).
#
# Usage: tools/check-release-version.sh [aeg-vX.Y.Z]
set -eu

srcdir=$(cd "$(dirname "$0")/.." && pwd)
metainfo="$srcdir/packages/desktop/aegisub.metainfo.xml.in.in"

version=$(sed -n "s/^ *version: '\([^']*\)'.*/\1/p" "$srcdir/meson.build" | head -n 1)
if [ -z "$version" ]; then
  echo "Could not read the project version from meson.build" >&2
  exit 1
fi
workbench=$(sed -n "s/^workbench_version = '\([^']*\)'.*/\1/p" "$srcdir/meson.build" | head -n 1)
if ! printf '%s\n' "$workbench" | grep -Eq '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$'; then
  echo "Could not read a workbench_version of the form X.Y.Z from meson.build" >&2
  exit 1
fi

status=0

latest=$(sed -n 's/^ *<release version="\([^"]*\)".*/\1/p' "$metainfo" | head -n 1)
if [ "$latest" != "$version" ]; then
  echo "meson.build is at $version, but the newest release in $(basename "$metainfo") is ${latest:-missing}" >&2
  status=1
fi

notes="$srcdir/docs/release-notes/aeg-v$workbench.md"
if [ ! -s "$notes" ]; then
  echo "Aegisub Workbench $workbench has no release notes at docs/release-notes/aeg-v$workbench.md" >&2
  status=1
fi

if [ $# -gt 0 ] && [ "$1" != "aeg-v$workbench" ]; then
  echo "Tag $1 does not match the workbench version $workbench in meson.build (expected aeg-v$workbench)" >&2
  status=1
fi

if [ $status -eq 0 ]; then
  echo "Release versions are consistent: Aegisub Workbench $workbench, based on Aegisub $version"
fi
exit $status
