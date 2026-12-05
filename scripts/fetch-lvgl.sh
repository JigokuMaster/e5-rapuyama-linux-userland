#!/bin/sh
# Get the LVGL sources into <repo>/_deps/lvgl-$LVGL_V (the Makefile builds them).
# usage: scripts/fetch-lvgl.sh
#        LVGL_V=x.y.z scripts/fetch-lvgl.sh
# An existing tarball $DL/lvgl-$LVGL_V.tar.gz is used as is (no download).
# Local changes, if any: patches/lvgl/$LVGL_V/*.patch are applied after unpacking.
set -eu

REPO=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
LVGL_V=${LVGL_V:-9.6.0}
DEPS=${DEPS:-$REPO/_deps}
DL=${DL:-$DEPS/dl}
DEST=$DEPS/lvgl-$LVGL_V
F=lvgl-$LVGL_V.tar.gz
URL=https://github.com/lvgl/lvgl/archive/refs/tags/v$LVGL_V.tar.gz

die() { echo "error: $*" >&2; exit 1; }

if [ -d "$DEST" ]; then
	echo "$DEST exists (delete it to unpack again)"
	exit 0
fi
mkdir -p "$DL"
if [ ! -s "$DL/$F" ]; then
	echo "download $URL"
	if command -v curl >/dev/null; then
		curl -fL --retry 3 -o "$DL/$F.part" "$URL" || die "download failed"
	else
		wget -O "$DL/$F.part" "$URL" || die "download failed"
	fi
	mv "$DL/$F.part" "$DL/$F"
fi

# unpack and patch in a temporary directory: DEST appears only when complete
rm -rf "$DEST.tmp"
mkdir -p "$DEST.tmp"
tar -xzf "$DL/$F" -C "$DEST.tmp" --strip-components=1
for p in "$REPO/patches/lvgl/$LVGL_V"/*.patch; do
	[ -f "$p" ] || continue
	echo "apply ${p##*/}"
	patch -d "$DEST.tmp" -p1 < "$p" || die "patch failed: $p"
done
mv "$DEST.tmp" "$DEST"
echo "LVGL $LVGL_V ready in $DEST"
