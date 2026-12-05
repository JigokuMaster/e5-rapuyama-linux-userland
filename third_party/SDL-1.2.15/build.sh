#!/bin/sh
# Cross-build the patched SDL 1.2.15 in this directory and install it into
# <repo>/_deps/$HOST/prefix. The build runs on a copy, so this tree stays clean.
#
# usage: ./build.sh            (from third_party/SDL-1.2.15, or by any path)
# env:   HOST DEPS PREFIX JOBS CFLAGS   (same meaning as build-sdl-libs.sh)
set -eu

SDL=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO=$(CDPATH= cd -- "$SDL/../.." && pwd)
HOST=${HOST:-arm-linux-gnueabi}
DEPS=${DEPS:-$REPO/_deps}
PREFIX=${PREFIX:-$DEPS/$HOST/prefix}
WORK=$DEPS/$HOST/src/SDL-1.2.15
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 2)}
CFLAGS=${CFLAGS:--Os -march=armv6zk -mtune=arm1176jzf-s -mfpu=vfp -mfloat-abi=softfp}

die() { echo "error: $*" >&2; exit 1; }
command -v "$HOST-gcc" >/dev/null || die "$HOST-gcc not found in PATH"
[ -f "$SDL/configure" ] || die "no configure script in $SDL"

# fresh copy every time
rm -rf "$WORK"
mkdir -p "$WORK" "$WORK/build"
cp -a "$SDL/." "$WORK/"
cd "$WORK"
# leftovers of an earlier in-tree build
[ ! -f Makefile ] || make distclean

# current config.sub/config.guess, if the system has them
for f in config.sub config.guess; do
	for s in /usr/share/misc/$f /usr/share/automake-*/$f; do
		if [ -f "$s" ]; then cp "$s" "build-scripts/$f"; break; fi
	done
done
# exec bits get lost when sources pass through FAT32 or a zip
chmod +x configure build-scripts/*

CFLAGS="$CFLAGS" LDFLAGS="-static" \
./configure --host="$HOST" \
	--build="$(./build-scripts/config.guess)" \
	--prefix="$PREFIX" --disable-shared --enable-static \
	--enable-video-fbcon --enable-input-events \
	--without-x --disable-video-x11 --disable-video-opengl \
	--disable-video-directfb --disable-video-svga --disable-video-aalib \
	--disable-video-caca --disable-video-ps3 --disable-video-ps2gfx \
	--disable-oss --disable-alsa --disable-esd --disable-pulseaudio \
	--disable-arts --disable-nas --disable-diskaudio \
	--enable-joystick --disable-cdrom --disable-input-tslib --disable-assembly
make -j"$JOBS"
make install

echo "SDL installed into $PREFIX"
