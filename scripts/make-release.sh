#!/bin/sh
# Tag the repo and create a GitHub pre-release with the boot files and the userland.
#
#   scripts/make-release.sh TAG --image Image --dts e5.dts --loader LinuxE5.sis \
#                           [--zip out/e5linux-userland.zip] [--notes release-notes.md] [--final] [--dry-run]
#
# TAG is for example v0.1.0-pre1. The release is marked as a pre-release unless --final is given.
# Needs git and the gh CLI (gh auth login). Run it from the repo root with a clean tree that is
# already pushed (git push). SHA256SUMS is created and uploaded with the other files.
set -e

usage() { sed -n '2,8p' "$0" | sed 's/^# \{0,1\}//'; exit 1; }

[ $# -ge 1 ] || usage
TAG=$1; shift
IMAGE= DTS= LOADER= ZIP=out/e5linux-userland.zip NOTES=release-notes.md PRE=--prerelease DRY=
while [ $# -gt 0 ]; do
	case $1 in
	--image)  IMAGE=$2; shift ;;
	--dts)    DTS=$2; shift ;;
	--loader) LOADER=$2; shift ;;
	--zip)    ZIP=$2; shift ;;
	--notes)  NOTES=$2; shift ;;
	--final)  PRE= ;;
	--dry-run) DRY=1 ;;
	*) echo "unknown option $1"; usage ;;
	esac
	shift
done

die() { echo "error: $*" >&2; exit 1; }

for f in "$IMAGE" "$DTS" "$LOADER" "$ZIP" "$NOTES"; do
	[ -n "$f" ] || usage
	[ -f "$f" ] || die "missing file: $f"
done
command -v git > /dev/null || die "git not found"
command -v gh > /dev/null || die "gh not found"
git rev-parse --git-dir > /dev/null 2>&1 || die "not a git repository"
[ -z "$(git status --porcelain)" ] || die "uncommitted changes, commit them first"
git rev-parse "refs/tags/$TAG" > /dev/null 2>&1 && die "tag $TAG already exists"
[ "$(git rev-parse HEAD)" = "$(git rev-parse '@{u}' 2>/dev/null)" ] || die "HEAD is not pushed (git push first)"

# collect the assets under their release names and add the checksums
TMP=$(mktemp -d)
trap 'rm -f "$TMP"/*; rmdir "$TMP"' EXIT
cp "$IMAGE" "$TMP/Image"
cp "$DTS" "$TMP/e5.dts"
cp "$LOADER" "$TMP/LinuxE5.sis"
cp "$ZIP" "$TMP/e5linux-userland.zip"
( cd "$TMP" && sha256sum Image e5.dts LinuxE5.sis e5linux-userland.zip > SHA256SUMS && cat SHA256SUMS )

if [ -n "$DRY" ]; then
	echo "dry run: would tag $TAG at $(git rev-parse --short HEAD) and publish ${PRE:-a release}"
	exit 0
fi

git tag -a "$TAG" -m "$TAG"
git push origin "$TAG"
gh release create "$TAG" $PRE --title "$TAG" --notes-file "$NOTES" \
	"$TMP/Image" "$TMP/e5.dts" "$TMP/LinuxE5.sis" "$TMP/e5linux-userland.zip" "$TMP/SHA256SUMS"
echo "released $TAG"
