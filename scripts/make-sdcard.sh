#!/bin/sh
# Stage the card folder: data/sdcard/e5linux-userland plus the built programs.
#   scripts/make-sdcard.sh        -> out/e5linux-userland/ and out/e5linux-userland.zip
# Build first: make TARGET=e5, and "make third_party" for yaft, SuperTux, X-plore, Hextris.
# env: HOST (arm-linux-gnueabi)   VERSION (git describe, else the date)
set -eu

REPO=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
HOST=${HOST:-arm-linux-gnueabi}
BUILD=$REPO/build/e5
TEMPLATE=$REPO/data/sdcard/e5linux-userland
OUT=$REPO/out
CARD=$OUT/e5linux-userland
VERSION=${VERSION:-$(git -C "$REPO" describe --tags --always --dirty 2>/dev/null || date +%Y%m%d)}

REQUIRED="e5-taskd e5-launcher e5-tasks"
OPTIONAL="e5-network e5-recorder e5-keymap yaft"
APPS="supertux xplore hextris"

die() { echo "error: $*" >&2; exit 1; }
STRIP=$HOST-strip
command -v "$STRIP" >/dev/null || die "$STRIP not found"
[ -d "$TEMPLATE" ] || die "no $TEMPLATE"
for p in $REQUIRED; do
	[ -f "$BUILD/bin/$p" ] || die "$BUILD/bin/$p missing: run make TARGET=e5"
done

rm -rf "$CARD" "$OUT/e5linux-userland.zip"
mkdir -p "$CARD"
cp -R "$TEMPLATE/." "$CARD/"
find "$CARD" -name .gitkeep -exec rm -f {} +
mkdir -p "$CARD/system/bin" "$CARD/apps" "$CARD/data"

missing=
for p in $REQUIRED $OPTIONAL; do
	if [ -f "$BUILD/bin/$p" ]; then
		cp "$BUILD/bin/$p" "$CARD/system/bin/"
		"$STRIP" "$CARD/system/bin/$p"
	else
		missing="$missing $p"
	fi
done
for a in $APPS; do
	if [ -d "$BUILD/apps/$a" ]; then
		cp -RL "$BUILD/apps/$a" "$CARD/apps/"      # FAT32 has no symlinks
		[ ! -f "$CARD/apps/$a/$a" ] || "$STRIP" "$CARD/apps/$a/$a"
	else
		missing="$missing $a"
	fi
done
echo "$VERSION" > "$CARD/system/VERSION"

if command -v zip >/dev/null; then
	( cd "$OUT" && zip -qr e5linux-userland.zip e5linux-userland )
	echo "created $OUT/e5linux-userland.zip"
else
	echo "zip not found: no archive made"
fi
echo "staged $CARD (version $VERSION)"
[ -z "$missing" ] || echo "not built, left out:$missing"
