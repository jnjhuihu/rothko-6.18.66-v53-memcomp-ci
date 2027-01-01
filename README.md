# Redmi K70 Ultra (rothko) · CLANNAD 6.18.70 · Piano6 + ACK

This branch builds an ARM64 4 KiB kernel using the WOA KG6 tree at 639b72a303c2fed092eb1ba62f61312a04464573, memcomp with lz4kds, the original WOA Touch Boost and the device fixes for charging, touch, fingerprint, NFC, display and Task Turbo waiters. The release stays 6.18.70-CLANNAD-20270101.

## Built-in source ports

The original 6.6 modules are not loaded. These are KG6 implementations with their own limits. They do not guarantee identical behavior to the vendor binaries.

| Component | Interface | Initial behavior |
| --- | --- | --- |
| dynamic_readahead | /sys/module/dynamic_readahead/parameters/enable | Limit background windows under pressure. EROFS override off. |
| mi_rmap_efficiency | /sys/kernel/mm/lru_gen/mi_mapcount_thres | 32, kswapd priority 6 or higher, at most one deferral per 16 eligible checks. |
| mi_wmark | /sys/kernel/mi_wmark/extra_free_kbytes | Zero extra reserve. Writes are page-aligned KiB, limited to 256 MiB or 1/32 of RAM. |
| kshrink_slabd | /sys/kernel/mm/lru_gen/slab_async_mode | 1, keep the initial global scan synchronous and rate-limit eligible repeat root scans to one per second. Non-root groups use a slow-scan hint. Use 0 for synchronous reclaim. |
| lb | /dev/iorap_dev, /proc/iorap_node/stats, /sys/module/lb/parameters | Single V3 / legacy launch recorder. Bounded file and hot-page preread. Only an early START for a root-owned leader can reserve a slot awaiting identity confirmation. |
| mi_reclaim | /sys/kernel/mi_reclaim/{info,event,pid,proc_stats,usage} | Root-initiated reclaim only. Optional first-pass file preference is off. No private page pool, throttle or slab bypass, XR QoS or global VM tuning. |

The optional file-first hint uses the current foreground/top-app cpuset or pinned TGIDs. It only affects the initial order-zero direct reclaim scan and clears before any retry. Read usage for supported parameters. Events accept 4–256 MiB in multiples of four, plus the low two scan bits. Reads of event report actual pages and elapsed time. The supported limit is a target, not a guarantee.

## Upstream changes

ack-series.json in .ci/rothko-memcomp lists the backports for COW, zsmalloc, PSI IRQ accounting, file cache lookup, idle timer deferment and interrupt entry. No additional scheduler selection or VFS open changes are included.

## Display and diagnostics

The N12 panel lists 60, 90, 120, 144 and 165 Hz with high refresh enabled. The 165 Hz host mode retains the 144 Hz panel commands. Touch sampling is unchanged.

The mi_rmap_stats counters lists, deep and budget_ready distinguish admitted lists, deeper reclaim and a full budget.

### Launch identity

MiCode/MTK_kernel_device_modules at aca93549aa3b88cc2f271818ca7c071efc475e5a provides the reference for launch_boost.c, launch_boost_collect.c and mi_lb_def.h under drivers/misc/xiaomi/iorap2. Keep the 2 second capture deadline, merge validated threads from the same launch, and use the KG6 filemap callbacks. V3 encoding and both slots are rothko extensions.

START returns after reserving an early root leader. The original PID object must match the leader and the requested app UID within 512 ms. The first matching file access can validate the identity before the worker wakes. The worker initially requests one tick and rechecks pending leaders every 16 ms. Scheduling can delay cleanup but cannot extend the acceptance deadline. A different app UID, an exited leader or a reused number cannot activate the reservation. No UID polling sleeps occur in the ioctl. FINISH cannot publish an unverified profile.

Read /proc/iorap_node/stats. The starts and active counters count confirmed captures. uid_retry counts reservations, uid_recovered counts confirmations, uid_first_io is the subset confirmed by an IO hook, and uid_pending includes unconfirmed slots waiting for cleanup. uid_retry_gone counts lost identities. uid_retry_failed includes uid_timeout. uid_cancelled counts discarded reservations. start_errors counts synchronous request failures only.

### Slab reclaim

MiCode/Xiaomi_Kernel_OpenSource, drivers/xiaomi/kshrink_slabd/kshrink_slabd.c, commits 45fb9bd6ae5ba2942fc1d53e4b6b46ef76992f71 and 56295df675b92553f83bbf333f88b0c6ee8fa7bc, informed the single-job design and one-second gate. Here the gate measures time since a successful submission. The synchronous root prepass in lru_gen_shrink_node is unchanged. Only a later group scan in global, order-zero direct reclaim can be deferred after the target is met, including pages already freed and waiting for flush_reclaim_state. The worker has its own reclaim state. A busy queue or failed submission falls back to inline scanning. Mode 2 bypasses the timing gates for diagnostics. Mode 0 stops new submissions. An accepted job can finish in either mode.

Read slab_async_stats alongside slab_async_mode. root_visits counts repeat root visits. root_eligible, root_limited, root_queued and root_done distinguish qualification, rate limiting, submission and execution. below_target, pressure, context and protected count the first exclusion reason across groups. armed and cold apply only to non-root groups. queued and done cover both paths. A completed job need not free a page.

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
