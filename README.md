# Redmi K70 Ultra (rothko) · CLANNAD 6.18.70 · Piano6 + ACK

This branch builds an ARM64 4 KiB kernel using the WOA KG6 tree at 639b72a303c2fed092eb1ba62f61312a04464573, memcomp with lz4kds, the original WOA Touch Boost and the device fixes for charging, touch, fingerprint, NFC, display and Task Turbo waiters. The release stays 6.18.70-CLANNAD-20270101.

## Built-in source ports

The original 6.6 modules are not loaded. These are KG6 implementations with their own limits. They do not guarantee identical behavior to the vendor binaries.

| Component | Interface | Initial behavior |
| --- | --- | --- |
| dynamic_readahead | /sys/module/dynamic_readahead/parameters/enable | Limit background windows under pressure. EROFS override off. |
| mi_rmap_efficiency | /sys/kernel/mm/lru_gen/mi_mapcount_thres | 32, kswapd priority 6 or higher, at most one deferral per 16 eligible checks. |
| mi_wmark | /sys/kernel/mi_wmark/extra_free_kbytes | Zero extra reserve. Writes are page-aligned KiB, limited to 256 MiB or 1/32 of RAM. |
| kshrink_slabd | /sys/kernel/mm/lru_gen/slab_async_mode | 1, a direct non-root group scan of at least 1 ms can arm one eligible post-target scan within one second. Use 0 for synchronous reclaim. |
| lb | /dev/iorap_dev, /proc/iorap_node/stats, /sys/module/lb/parameters | Single V3 / legacy launch recorder. Bounded file and hot-page preread. Only START for a root-owned leader may retry UID checks on a pinned PID. |
| mi_reclaim | /sys/kernel/mi_reclaim/{info,event,pid,proc_stats,usage} | Root-initiated reclaim only. Optional first-pass file preference is off. No private page pool, throttle or slab bypass, XR QoS or global VM tuning. |

The optional file-first hint uses the current foreground/top-app cpuset or pinned TGIDs. It only affects the initial order-zero direct reclaim scan and clears before any retry. Read usage for supported parameters. Events accept 4–256 MiB in multiples of four, plus the low two scan bits. Reads of event report actual pages and elapsed time. The supported limit is a target, not a guarantee.

## Upstream changes

ack-series.json in .ci/rothko-memcomp lists the backports for COW, zsmalloc, PSI IRQ accounting, file cache lookup, idle timer deferment and interrupt entry. No additional scheduler selection or VFS open changes are included.

## Display and diagnostics

The N12 panel lists 60, 90, 120, 144 and 165 Hz with high refresh enabled. The 165 Hz host mode retains the 144 Hz panel commands. Touch sampling is unchanged.

The mi_rmap_stats counters lists, deep and budget_ready distinguish admitted lists, deeper reclaim and a full budget. The slab_async_stats counters armed and cold expose the adaptive window. In /proc/iorap_node/stats, uid_retry, uid_recovered, uid_retry_gone and uid_retry_failed distinguish retries from verified recoveries, process exits and persistent mismatches. A retry can request up to four sleeps of 250 to 500 microseconds with a two-millisecond retry window. Scheduling can extend actual latency.

## Build

Use the attached GitHub Actions workflow to sync the Android 17 Kleaf tools and verify eleven firmware inputs. For a prepared Linux workspace with those firmware inputs, run the following from the root of this repository.

~~~sh
D="$PWD/.ci/rothko-memcomp"
K=/path/to/ws/common
bash "$D/apply.sh" --check "$K"
bash "$D/apply.sh" --patch "$K"
bash "$D/apply.sh" --verify "$K"
for test in "$D"/test-*.py; do python3 "$test" "$K" || exit 1; done
bash "$D/fast-build.sh" "$(dirname "$K")"
~~~

Run bash "$D/revert.sh" "$K" on a matching tree to revert all four patches. The kernel image is a build artifact, not a boot partition image. Device validation is separate.
