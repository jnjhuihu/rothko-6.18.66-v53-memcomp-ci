#!/usr/bin/env bash
# Revert apply.sh: restore the 26 modified files and the config fragment from
# <common>/.memcomp_backup/, delete the 104 new files, restore the bugfix
# originals, then prune empty dirs.
# Usage: bash revert.sh /path/to/common
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
K="${1:?usage: bash revert.sh /path/to/common}"
K="$(cd "$K" && pwd)"
# Never let git apply resolve paths against a parent checkout.
export GIT_CEILING_DIRECTORIES="$(dirname "$K")"
BK="$K/.memcomp_backup"

[ -d "$BK" ] || { echo "!! backup dir $BK not found; cannot revert" >&2; exit 1; }

if [ -e "$BK/platform-version" ]; then
	[ "$(cat "$BK/platform-version")" = 0012 ] || { echo "Unknown platform version" >&2; exit 1; }
	PLATFORM="$HERE/patches/0012-rothko-idle-clk.patch"
	git -C "$K" apply -R --check "$PLATFORM"
	git -C "$K" apply -R "$PLATFORM"
	rm -f "$BK/platform-version"
fi

restore_from() {
	local man="$1"
	[ -f "$man" ] || return 0
	while IFS=$'\t' read -r rel kind orig_bytes new_bytes blob orig_sha; do
		[ "$kind" = "modify" ] || [ "$kind" = "config" ] || continue
		[ -e "$BK/$rel" ] || { echo "!! backup missing: $BK/$rel" >&2; exit 1; }
		mkdir -p "$K/$(dirname "$rel")"
		cp -p "$BK/$rel" "$K/$rel"
		restored=$((restored + 1))
	done < <(tail -n +2 "$man")
}

restored=0
restore_from "$HERE/manifest.tsv"
restore_from "$HERE/bugfix/manifest.tsv"

removed=0
while IFS=$'\t' read -r rel kind orig_bytes new_bytes blob orig_sha; do
	[ "$kind" = "new" ] || continue
	if [ -e "$K/$rel" ]; then
		rm -f "$K/$rel"
		removed=$((removed + 1))
	fi
	# prune now-empty directories below mm/memcomp, mm/memcomp/tests, etc.
	d="$(dirname "$K/$rel")"
	while [ "$d" != "$K" ] && [ -d "$d" ] && [ -z "$(ls -A "$d" 2>/dev/null)" ]; do
		rmdir "$d" 2>/dev/null || break
		d="$(dirname "$d")"
	done
done < <(tail -n +2 "$HERE/manifest.tsv")

echo "Reverted: restored $restored files, removed $removed new files."
echo "Backup dir $BK is kept; delete it yourself once satisfied."
