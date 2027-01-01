#!/usr/bin/env bash
# Apply the memcomp 6.18.39 -> rothko 6.18.70-kg6 adaptation to a kernel tree.
#
# Usage:
#   bash apply.sh /path/to/common                 # overlay copy (default)
#   bash apply.sh --patch /path/to/common         # git apply the patches instead
#   bash apply.sh --check /path/to/common         # dry-run only (no changes)
#
# The target tree must be woaphone/android_kernel_xiaomi_rothko at
# android17-6.18-kg6 commit 639b72a303c2fed092eb1ba62f61312a04464573
# or the same sources as
# the `common/` project of the Kleaf workspace.
#
# Overlay mode saves replaced files for revert.sh.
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
# Never let git apply resolve paths against a parent checkout.
export GIT_CEILING_DIRECTORIES="$(dirname "$K")"
BK="$K/.memcomp_backup"
FRAGMENT="arch/arm64/configs/rothko_gki.fragment"

[ -f "$K/mm/memcontrol.c" ] && [ -f "$K/arch/arm64/configs/gki_defconfig" ] || {
	echo "!! $K does not look like the rothko 6.18 kernel root (mm/memcontrol.c missing)" >&2
	exit 1
}
[ -f "$OV/$FRAGMENT" ] || { echo "!! overlay incomplete: $OV/$FRAGMENT missing" >&2; exit 1; }

PLATFORM="$HERE/patches/0014-clannad-platform.patch"
PLATFORM_FIX="$HERE/patches/0015-task-turbo-waiter-guards.patch"
OPT="$HERE/patches/0016-kg6-ack-linux-optimizations.patch"
DEVICE="$HERE/patches/0017-rothko-iorap-touch-trim.patch"
COLLECT="$HERE/patches/0018-micode-iorap2-collect.patch"
command -v git >/dev/null 2>&1 || { echo "!! git required for MT6989 patch" >&2; exit 1; }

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
            bad.append('differs from KG6 baseline: ' + rel)
for r in by_kind.get('new', []):
    rel = r[0]
    if os.path.exists(os.path.join(K, rel)):
        bad.append('already exists: ' + rel)
with open(os.path.join(HERE, 'platform-base.sha256'), encoding='utf-8') as manifest:
    for line in manifest:
        digest, rel = line.rstrip().split('  ', 1)
        source = os.path.join(K, rel)
        if not os.path.isfile(source) or hashlib.sha256(open(source, 'rb').read()).hexdigest() != digest:
            bad.append('unexpected platform source: ' + rel)
if bad:
    print('!! target tree does not match the expected KG6 baseline:', file=sys.stderr)
    for b in bad[:20]:
        print('   ' + b, file=sys.stderr)
    if len(bad) > 20:
        print('   ... (%d total)' % len(bad), file=sys.stderr)
    sys.exit(2)
print('baseline OK: %d modified + 1 config + %d new files + %d bugfix files' % (
    len(by_kind.get('modify', [])), len(by_kind.get('new', [])),
    len(by_kind.get('bf_modify', []))))
PY

# Concatenate into one patch stream. Later changes depend on earlier hunks.
patches=(
		"$HERE/patches/0001-memcomp-kg6.patch"
		"$HERE/patches/0002-rothko-gki.patch"
		"$HERE/patches/0011-rothko-device.patch"
		"$PLATFORM"
		"$PLATFORM_FIX"
		"$OPT"
		"$DEVICE"
		"$COLLECT"
	)
cat "${patches[@]}" | git -C "$K" apply --check
if [ "$MODE" = "check" ] || [ "$MODE" = "patch" ]; then
	echo "git apply --check OK"
	if [ "$MODE" = "check" ]; then
		echo "--check: target baseline OK; nothing written."
		exit 0
	fi
	cat "${patches[@]}" | git -C "$K" apply
	echo "Patches applied. To revert, concatenate the same series and pipe it to git apply -R in common/."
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

# --- copy memcomp sources and GKI fragment ---
while IFS=$'\t' read -r rel kind orig_bytes new_bytes blob orig_sha; do
	[ "$kind" = "new" ] || [ "$kind" = "modify" ] || [ "$kind" = "config" ] || continue
	mkdir -p "$K/$(dirname "$rel")"
	cp -p "$HERE/overlay/$rel" "$K/$rel"
done < <(tail -n +2 "$HERE/manifest.tsv")

# --- bugfix stage: back up KG6 originals, then apply on top of memcomp ---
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
cat "$PLATFORM" "$PLATFORM_FIX" "$OPT" "$DEVICE" "$COLLECT" | git -C "$K" apply
printf '%s\n' 0018 > "$BK/platform-version"
echo "Applied CLANNAD 0014 through 0018"
echo "Applied memcomp overlay ($FRAGMENT)"
echo "  + bugfix stage ($bf_count files: USB role/class, FT3683 edge/FOD, THN31 chip name, SOC limit)."
echo "Originals are in $BK; revert with: bash \"$HERE/revert.sh\" \"$K\""
echo "Next: build //common:rothko_dist (see README.md / .github workflow), then verify on device:"
echo "  cat /sys/kernel/mm/memcomp/compressor"
echo "  cat /sys/kernel/mm/memcomp/stat"
