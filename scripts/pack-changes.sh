#!/bin/sh
# Pack the source files that changed since the last run into one .tar.gz.
# Run it anywhere inside the repo (it goes to the repo root).
#
# usage: scripts/pack-changes.sh [all | redo | list]
#   (none)  pack what is new or different since the last run
#   all     pack every source file
#   redo    pack again what the previous run packed (the archive got lost)
#   list    only show what would be packed
# env:  OUT   folder for the archive   (~/storage/downloads if it exists, else the folder above the repo)
#
# What counts as changed is decided by file contents (sha1), not by dates: a file extracted from an
# archive keeps its old date, and a date check would miss it. The list of the last run is kept in
# .pack-state (add it to .gitignore). Deleted files are listed but cannot be put in an archive.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT"
MODE=${1:-}
STATE=.pack-state
TMP=$(mktemp -d)
trap 'rm -f "$TMP"/*; rmdir "$TMP"' EXIT INT TERM

# the files that belong to the repo, not build output, downloads or archives
find . -type f \
	! -path './.git/*' ! -path './_deps/*' ! -path './out/*' ! -path './build/*' \
	! -path './.pack-*' ! -name '*.tar.gz' ! -name '*.zip' ! -name '*.o' ! -name '*.a' \
	-print0 | LC_ALL=C sort -z | xargs -0 sha1sum > "$TMP/new"

if [ "$MODE" = redo ]; then
	[ -f "$STATE.prev" ] || { echo "nothing to redo"; exit 1; }
	cp "$STATE.prev" "$TMP/old"
	cp "$STATE.prev" "$STATE"
elif [ "$MODE" = all ] || [ ! -f "$STATE" ]; then
	: > "$TMP/old"
else
	cp "$STATE" "$TMP/old"
fi

LC_ALL=C sort "$TMP/new" > "$TMP/new.s"
LC_ALL=C sort "$TMP/old" > "$TMP/old.s"
# lines only in the new list: new or changed files (40 hex digits, 2 separators, then the name)
LC_ALL=C comm -13 "$TMP/old.s" "$TMP/new.s" | cut -c43- | sed 's#^\./##' > "$TMP/files"
cut -c43- "$TMP/old.s" | LC_ALL=C sort > "$TMP/oldnames"
cut -c43- "$TMP/new.s" | LC_ALL=C sort > "$TMP/newnames"
LC_ALL=C comm -23 "$TMP/oldnames" "$TMP/newnames" | sed 's#^\./##' > "$TMP/gone"

if [ -s "$TMP/gone" ]; then
	echo "deleted since the last run (delete them by hand on the other side):"
	sed 's/^/  /' "$TMP/gone"
fi
if [ ! -s "$TMP/files" ]; then
	echo "nothing changed"
	exit 0
fi
echo "changed: $(wc -l < "$TMP/files") file(s)"
sed 's/^/  /' "$TMP/files"
[ "$MODE" = list ] && exit 0

if [ -n "${OUT:-}" ]; then
	DEST=$OUT
elif [ -d "$HOME/storage/downloads" ]; then
	DEST=$HOME/storage/downloads
else
	DEST=$(dirname "$ROOT")
fi
ARC=$DEST/e5-update-$(date +%Y%m%d-%H%M%S).tar.gz
tr '\n' '\0' < "$TMP/files" | tar -czf "$ARC" --null -T -
tar -tzf "$ARC" > /dev/null

# only now remember this state; keep the previous one for "redo"
[ -f "$STATE" ] && [ "$MODE" != redo ] && cp "$STATE" "$STATE.prev"
cp "$TMP/new" "$STATE"
echo "written: $ARC"
