#!/bin/sh
# Build the distribution DMG for NFS Undercover (macOS arm64 native port).
#
# Contents: NFS Undercover.app, an "Applications" symlink so the app can be
# dragged into /Applications, and 使用说明.txt.  The image is HFS+ compressed
# with UDBZ (bzip2 -9), the highest-compression read-only format hdiutil offers.
#
# Usage: tools/make_dmg.sh [output.dmg]
#   APP=/path/to/NFS\ Undercover.app  overrides the source bundle
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
APP=${APP:-/Applications/NFS Undercover.app}
OUT=${1:-$HOME/Desktop/NFS Undercover.dmg}

if [ ! -d "$APP" ]; then
  echo "missing app bundle: $APP" >&2
  exit 1
fi

STAGE=$(mktemp -d /tmp/nfsuc-dmg.XXXXXX)
trap 'rm -rf "$STAGE"' EXIT

echo "staging app bundle..."
if cp -Rc "$APP" "$STAGE/NFS Undercover.app" 2>/dev/null; then
  : # APFS clone, instant
else
  ditto "$APP" "$STAGE/NFS Undercover.app"
fi
ln -s /Applications "$STAGE/Applications"
cp "$ROOT/assets/使用说明.txt" "$STAGE/使用说明.txt"

echo "creating UDBZ image (bzip2 -9, this takes a while)..."
rm -f "$OUT"
hdiutil create -volname "NFS Undercover" -srcfolder "$STAGE" -fs HFS+ -format UDBZ -ov "$OUT"

echo "created: $OUT"
hdiutil verify "$OUT"
