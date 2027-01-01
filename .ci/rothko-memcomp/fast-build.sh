#!/usr/bin/env bash
# Rebuild a prepared Kleaf workspace without reapplying patches or cleaning OUT_DIR.
# Usage: JOBS=auto bash fast-build.sh [workspace] [destdir]
set -euo pipefail

jobs="${JOBS:-auto}"
if [[ "$jobs" == auto ]]; then
    cpus="$(nproc)"
    # A small allowance for jobs blocked on I/O. Avoid oversubscribing big hosts.
    jobs=$((cpus + (cpus < 8 ? cpus / 4 : 2)))
fi
[[ "$jobs" =~ ^[1-9][0-9]{0,4}$ ]] || {
    echo "JOBS must be auto or a positive integer up to 99999" >&2
    exit 2
}
if [[ "${1:-}" == --sync-jobs ]]; then
    echo "$((jobs > 8 ? 16 : jobs * 2))"
    exit 0
fi

ws="$(cd "${1:-$PWD}" && pwd -P)"
[[ -x "$ws/tools/bazel" && -f "$ws/common/Makefile" ]] || {
    echo "Expected a prepared Kleaf workspace with tools/bazel and common/Makefile" >&2
    exit 2
}
out="${2:-$ws/out/rothko/dist-6.18.70-kg6-memcomp}"
mkdir -p "$out"
out="$(cd "$out" && pwd -P)"
log="${GITHUB_WORKSPACE:-$ws}/kleaf-build.log"
cd "$ws"
gbl="${GBL_DIR:-$ws/build/kernel/kleaf/bzlmod/dev_fake_modules/gbl}"
args=()
if [[ -d "$gbl" ]]; then
    args+=("--override_module=gbl=$gbl")
fi
echo "Kleaf and Kbuild jobs=$jobs LTO=${LTO:-none} output=$out"
# --jobs only limits Bazel actions. --make_jobs reaches the kernel Makefile.
tools/bazel run --config=fast --jobs="$jobs" --make_jobs="$jobs" \
    --cache_dir="$ws/out/cache" --lto="${LTO:-none}" "${args[@]}" \
    --defconfig_fragment="${DEFCONFIGS:-//common:rothko_pmsg_ksu_v33_defconfigs}" \
    //common:rothko_dist -- --destdir="$out" 2>&1 | tee "$log"
