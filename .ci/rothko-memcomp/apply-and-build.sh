#!/usr/bin/env bash
# Apply memcomp to a Kleaf workspace's common/ tree and run the same build
# command as the KG6 README. Run from the Kleaf workspace root.
#
# Usage:
#   bash apply-and-build.sh /path/to/kleaf-workspace [dist-dir-name] [--clean]
#
# Environment overrides:
#   PATCH_MODE=overlay|patch    (default overlay)
#   JOBS=8                      (default 8)
#   DEFCONFIGS=//common:rothko_pmsg_ksu_v33_defconfigs
#   SKIP_APPLY=1                (only build)
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
WS="${1:?usage: bash apply-and-build.sh /path/to/kleaf-workspace [dist-dir-name]}"
DIST_NAME="${2:-dist-6.18.70-kg6-memcomp}"
JOBS="${JOBS:-8}"
DEFCONFIGS="${DEFCONFIGS:-//common:rothko_pmsg_ksu_v33_defconfigs}"
PATCH_MODE="${PATCH_MODE:-overlay}"
WS="$(cd "$WS" && pwd)"
COMMON="$WS/common"

[ -d "$COMMON" ] || { echo "!! $COMMON not found (is this a Kleaf workspace with common/?)" >&2; exit 1; }
[ -x "$WS/tools/bazel" ] || { echo "!! $WS/tools/bazel not found; sync/setup the Kleaf workspace first" >&2; exit 1; }

FWS=(
	mali_csffw.bin
	WIFI_MT6639_PATCH_MCU_dx3_1_hdr.bin
	WIFI_RAM_CODE_MT6639_dx3_1.bin
	BT_RAM_CODE_MT6639_dx3_1_hdr.bin
	aw882xx_acf.bin
	aw8697_haptic.bin
	aw8697_rtp_1.bin
)
missing=0
for f in "${FWS[@]}"; do
	[ -f "$COMMON/firmware/rothko/$f" ] || { echo "-- missing firmware: common/firmware/rothko/$f"; missing=$((missing + 1)); }
done
if [ "$missing" -ne 0 ]; then
	echo "!! $missing of ${#FWS[@]} CONFIG_EXTRA_FIRMWARE files are missing (see README 'Firmware')." >&2
	exit 1
fi

if [ "${SKIP_APPLY:-0}" != "1" ]; then
	if [ "$PATCH_MODE" = "patch" ]; then
		bash "$HERE/apply.sh" --patch "$COMMON"
	else
		bash "$HERE/apply.sh" "$COMMON"
	fi
fi

# Confirm the merged config actually enables MEMCOMP after the build; the
# Kleaf dist directory carries .config from the kernel build.
OUT="$WS/out/rothko/$DIST_NAME"
mkdir -p "$OUT"
exec "$WS/tools/bazel" run --config=fast --jobs="$JOBS" --lto=none \
	--override_module=gbl="$WS/build/kernel/kleaf/bzlmod/dev_fake_modules/gbl" \
	--defconfig_fragment="$DEFCONFIGS" \
	//common:rothko_dist -- --destdir="$OUT"
