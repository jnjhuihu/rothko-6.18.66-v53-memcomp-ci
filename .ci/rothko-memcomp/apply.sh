#!/usr/bin/env bash
# Apply the memcomp 6.18.39 -> rothko 6.18.66-v53 adaptation to a kernel tree.
#
# Usage:
#   bash apply.sh /path/to/common                 # overlay copy (default)
#   bash apply.sh --patch /path/to/common         # git apply the two patches instead
#   bash apply.sh --check /path/to/common         # dry-run only (no changes)
#
# The target tree must be woaphone/android_kernel_xiaomi_rothko at
# rothko-android17-6.18.66 commit 64aa39ae7e400138f42ce79c77be0765200480b8
# (tree e01c127639be4578fcb82f7d7587ae1f083dba1c), or the same sources as
# the `common/` project of the Kleaf workspace.
#
# Overlay mode backs up the 26 modified files and the config fragment to
# <common>/.memcomp_backup/ before copying the 130 memcomp files + fragment.
# After the memcomp overlay the bugfix stage (bugfix/manifest.tsv) applies the
# rothko v53 device fixes (charging USB_DCP / USB_TYPE reporting).  Revert
# with: bash revert.sh /path/to/common
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
MODE="overlay"
if [ "${1:-}" = "--patch" ]; then
	MODE="patch"; shift
elif [ "${1:-}" = "--check" ]; then
	MODE="check"; shift
fi
K="${1:?usage: bash apply.sh [--patch|--check] /path/to/common}"
K="$(cd "$K" && pwd)"
OV="$HERE/overlay"
BV="$HERE/bugfix/overlay"
BK="$K/.memcomp_backup"
FRAGMENT="arch/arm64/configs/rothko_gki.fragment"

[ -f "$K/mm/memcontrol.c" ] && [ -f "$K/arch/arm64/configs/gki_defconfig" ] || {
	echo "!! $K does not look like the rothko 6.18 kernel root (mm/memcontrol.c missing)" >&2
	exit 1
}
[ -f "$OV/$FRAGMENT" ] || { echo "!! overlay incomplete: $OV/$FRAGMENT missing" >&2; exit 1; }

# --- baseline sanity checks (do not abort on unrelated local commits) ---
python3 - "$K" "$HERE" <<'PY'
import hashlib, os, sys
K, HERE = sys.argv[1], sys.argv[2]
man = os.path.join(HERE, 'manifest.tsv')
man2 = os.path.join(HERE, 'bugfix', 'manifest.tsv')
by_kind = {}
bad = []
with open(man, encoding='utf-8') as f:
    next(f)
    rows = [l.rstrip('\n').split('\t') for l in f if l.strip()]
for r in rows:
    by_kind.setdefault(r[1], []).append(r)
if os.path.isfile(man2):
    with open(man2, encoding='utf-8') as f:
        next(f)
        rows2 = [l.rstrip('\n').split('\t') for l in f if l.strip()]
    for r in rows2:
        by_kind.setdefault('bf_' + r[1], []).append(r)
for kind in ('modify', 'config', 'bf_modify'):
    for r in by_kind.get(kind, []):
        rel, orig_sha = r[0], r[5]
        p = os.path.join(K, rel)
        if not os.path.isfile(p):
            bad.append('missing ' + rel); continue
        got = hashlib.sha256(open(p, 'rb').read()).hexdigest()
        if got != orig_sha:
            bad.append('differs from v53 baseline: ' + rel)
for r in by_kind.get('new', []):
    rel = r[0]
    if os.path.exists(os.path.join(K, rel)):
        bad.append('already exists: ' + rel)
if bad:
    print('!! target tree does not match the expected v53 baseline:', file=sys.stderr)
    for b in bad[:20]:
        print('   ' + b, file=sys.stderr)
    if len(bad) > 20:
        print('   ... (%d total)' % len(bad), file=sys.stderr)
    sys.exit(2)
print('baseline OK: %d modified + 1 config + %d new files + %d bugfix files' % (
    len(by_kind.get('modify', [])), len(by_kind.get('new', [])),
    len(by_kind.get('bf_modify', []))))
PY

if [ "$MODE" = "check" ]; then
	echo "--check: target baseline OK; nothing written."
	if command -v git >/dev/null 2>&1; then
		git -C "$K" apply --check "$HERE/patches/0001-mm-memcomp-6.18.39-on-rothko-6.18.66-v53.patch" \
			"$HERE/patches/0002-config-memcomp-rothko_gki.fragment.patch" \
			"$HERE/patches/0003-rothko-v53-charger-usb-dcp.patch" \
			"$HERE/patches/0004-rothko-v53-touch-fod-finger-status.patch" \
			"$HERE/patches/0005-rothko-v53-touch-fod-lift.patch" \
			"$HERE/patches/0006-rothko-v53-touch-ghost-filter.patch" && echo "git apply --check OK"
	fi
	exit 0
fi

if [ "$MODE" = "patch" ]; then
	command -v git >/dev/null 2>&1 || { echo "!! git not found; use overlay mode or install git" >&2; exit 1; }
	git -C "$K" apply --check "$HERE/patches/0001-mm-memcomp-6.18.39-on-rothko-6.18.66-v53.patch" \
		"$HERE/patches/0002-config-memcomp-rothko_gki.fragment.patch" \
		"$HERE/patches/0003-rothko-v53-charger-usb-dcp.patch" \
		"$HERE/patches/0004-rothko-v53-touch-fod-finger-status.patch" \
			"$HERE/patches/0005-rothko-v53-touch-fod-lift.patch" \
			"$HERE/patches/0006-rothko-v53-touch-ghost-filter.patch"
	git -C "$K" apply "$HERE/patches/0001-mm-memcomp-6.18.39-on-rothko-6.18.66-v53.patch" \
		"$HERE/patches/0002-config-memcomp-rothko_gki.fragment.patch" \
		"$HERE/patches/0003-rothko-v53-charger-usb-dcp.patch" \
		"$HERE/patches/0004-rothko-v53-touch-fod-finger-status.patch" \
			"$HERE/patches/0005-rothko-v53-touch-fod-lift.patch" \
			"$HERE/patches/0006-rothko-v53-touch-ghost-filter.patch"
	echo "Patches applied. Revert with: git -C \"$K\" apply -R ... (or restore your tree)"
	exit 0
fi

# --- overlay mode: back up originals once (keep the true original) ---
mkdir -p "$BK"
while IFS=$'\t' read -r rel kind orig_bytes new_bytes blob orig_sha; do
	[ "$kind" = "modify" ] || [ "$kind" = "config" ] || continue
	if [ ! -e "$BK/$rel" ]; then
		mkdir -p "$BK/$(dirname "$rel")"
		cp -p "$K/$rel" "$BK/$rel"
	fi
done < <(tail -n +2 "$HERE/manifest.tsv")

# --- copy 130 memcomp files + modified fragment ---
while IFS=$'\t' read -r rel kind orig_bytes new_bytes blob orig_sha; do
	[ "$kind" = "new" ] || [ "$kind" = "modify" ] || [ "$kind" = "config" ] || continue
	mkdir -p "$K/$(dirname "$rel")"
	cp -p "$HERE/overlay/$rel" "$K/$rel"
done < <(tail -n +2 "$HERE/manifest.tsv")

# --- bugfix stage: back up v53 originals, then apply on top of memcomp ---
bf_count=0
while IFS=$'\t' read -r rel kind orig_bytes new_bytes blob orig_sha; do
	[ "$kind" = "modify" ] || [ "$kind" = "config" ] || continue
	if [ ! -e "$BK/$rel" ]; then
		mkdir -p "$BK/$(dirname "$rel")"
		cp -p "$K/$rel" "$BK/$rel"
	fi
	mkdir -p "$K/$(dirname "$rel")"
	cp -p "$BV/$rel" "$K/$rel"
	bf_count=$((bf_count + 1))
done < <(tail -n +2 "$HERE/bugfix/manifest.tsv")

echo
echo "Applied memcomp overlay (104 new + 26 modified + $FRAGMENT)"
echo "  + bugfix stage ($bf_count files: extcon bypss_typec_sink, mt6375 USB_TYPE/usb_types,"
echo "    ft3683 soft gesture exit write-only + touch_finger_status node)."
echo "Originals are in $BK; revert with: bash \"$HERE/revert.sh\" \"$K\""
echo "Next: build //common:rothko_dist (see README.md / .github workflow), then verify on device:"
echo "  cat /sys/kernel/mm/memcomp/compressor"
echo "  cat /sys/kernel/mm/memcomp/stat"
