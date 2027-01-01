# Redmi K70 Ultra (rothko) · CLANNAD 6.18.70 · Mi6 + Piano6 + ACK

This branch builds an ARM64 4 KiB kernel using the WOA KG6 tree at 639b72a303c2fed092eb1ba62f61312a04464573, memcomp with lz4kds, the original WOA Touch Boost and the device fixes for charging, touch, fingerprint, NFC, display and Task Turbo waiters. The release stays 6.18.70-CLANNAD-20270101.

## Six additional controls for KG6

This branch builds on e6de7339bac41cf23c2c1d02231c240850d2cd5d. The fifth patch is a source adaptation of MiCode policies, not a load of vendor binaries. The exact source URLs and Git blob IDs are in mi6-sources.json. The other six built-in ports, ACK backports and panel limits remain in place.

| Control | Initial state | KG6 behavior |
| --- | --- | --- |
| mi_mem_engine | on, idle until a scene arrives | HyperOS scene_tid and sf_pid under /proc/mi_mem_engine. Up to four task identities plus SF, two seconds, order zero only, 25% reduction capped at the zone minimum. |
| mi_proc_exit | on | Only normal positive-nice exiting threads in an exiting process, at final mmput. Cap at nice zero including the camera. |
| binder_prio | on | MiCode animation routes on synchronous real-time senders share the existing Metis VIP callback, gates, timeout and restore. No extra real-time policy change. |
| mi_mempool | on | 8 MiB order-zero pool for eligible foreground and system allocations. Shrinker, high-water refill and KG6 frozen-page handoff. No OOM bypass. |
| mi_async_reclaim | on | Retry at most 256 pending clean, small file folios after rmap contention, with reference checks and no swap, writeback, private flags or recursion. |
| powersave | enabled with no limit | One maximum QoS request per affected CPU policy. The vendor percentage chooses a descending frequency-table rank. Boost suspends only this driver's ceilings. |

The dash-w-oss graphics extension reads the three privileged init registrations under /proc/sys/binder_prio (gallocator_pid, composer_pid and arm_mali_pid). It also accepts the vendor graphics allocator's separate /sys/kernel/mi_mempool/pids registration. The latter is a KG6 compatibility addition based on the init interface. Live PID references prevent new tasks from inheriting a role after numeric PID reuse. The allocator route may accept a non-real-time sender. This still only requests a Metis hint. No raw task IDs appear in the status counters. No camera file-control feature is included.

Read /proc/mi6_status and /sys/module/mi6/parameters for aggregate counters and the first five switches. /sys/powersave contains enable, limit_buf and boost. A limit string consists of pairs such as cpu0 90 cpu4 85 cpu7 100. The lowest requested ceiling in a shared policy wins. The reset keyword removes the ceilings. The device's thermal policy remains authoritative. The counters measure operations, not speedups. The pool and retry switches accept N or Y. Disabling the pool schedules a drain. A zero retry count alone does not distinguish the absence of rmap contention from filtered candidates. Compare retry_rmap_busy, retry_queued and retry_reclaimed.

The first init write to /sys/kernel/reserve_pool/pid accepts only a root child writing its own process ID. This compatibility node counts successful writes and lets the subsequent role registrations proceed. It allocates no additional memory. Check reserve_pid_writes, allocator_ready, composer_ready, mali_ready and pool_allocator_ready after boot.

Set /sys/module/mi6/parameters/metis_link_mode to 1 (default, hold all three switches on), 0 (hold all three off), or 2 (restore the most recent individual values and follow subsequent requests). The affected switches under /sys/module/metis/parameters are mi_fboost_enable, mi_link_enable and vip_link_enable. They also affect lock and futex propagation. metis_requested_mask reports each nonzero system request in that order, starting at bit 0. metis_gate_writes counts accepted requests. The dedicated binder_prio switch controls the MiCode routes independently of the general Metis policy. Existing hints unwind on restore or timeout. No thermal override or fixed CPU limit is installed.

## Built-in source ports

The original 6.6 modules are not loaded. These are KG6 implementations with their own limits. They do not guarantee identical behavior to the vendor binaries.

| Component | Interface | Initial behavior |
| --- | --- | --- |
| dynamic_readahead | /sys/module/dynamic_readahead/parameters/enable | Limit background windows under pressure. EROFS override off. |
| mi_rmap_efficiency | /sys/kernel/mm/lru_gen/mi_mapcount_thres | 32, kswapd priority 6 or higher, at most one deferral per 16 eligible checks. |
| mi_wmark | /sys/kernel/mi_wmark/extra_free_kbytes | Zero extra reserve. Writes are page-aligned KiB, limited to 256 MiB or 1/32 of RAM. |
| kshrink_slabd | /proc/kshrink_slabd | MiCode piano-w-oss worker and Android shrink_slab bypass hook. One-second interval between hook calls and special handling of foreground tasks and MIUI Home. |
| iorap2 (lb) | /dev/iorap_dev, /proc/iorap_node/{collect,hot_collect}, /sys/module/iorap2/parameters | MiCode tanzanite-w-oss cold and hot launch code. One capture, up to five PIDs and a two-second timeout. Official bitmap protocol. |
| mi_reclaim | /sys/kernel/mi_reclaim/{info,event,pid,proc_stats,usage} | Root-initiated reclaim only. Optional first-pass file preference is off. No private page pool, throttle or slab bypass, XR QoS or global VM tuning. |

The optional file-first hint uses the current foreground/top-app cpuset or pinned TGIDs. It only affects the initial order-zero direct reclaim scan and clears before any retry. Read usage for supported parameters. Events accept 4–256 MiB in multiples of four, plus the low two scan bits. Reads of event report actual pages and elapsed time. The supported limit is a target, not a guarantee.

## Upstream changes

ack-series.json in .ci/rothko-memcomp lists the backports for COW, zsmalloc, PSI IRQ accounting, file cache lookup, idle timer deferment and interrupt entry. No additional scheduler selection or VFS open changes are included.

## Display and diagnostics

The N12 panel lists 60, 90, 120, 144 and 165 Hz with high refresh enabled. The 165 Hz host mode retains the 144 Hz panel commands. Touch sampling is unchanged.

### Direct MiCode ports

The two drivers in drivers/misc/xiaomi_nodes/iorap2 and drivers/misc/xiaomi_nodes/kshrink_slabd come from the complete Kbuild sources of MiCode/MTK_kernel_device_modules at aca93549aa3b88cc2f271818ca7c071efc475e5a and MiCode/Xiaomi_Kernel_OpenSource at 45fb9bd6ae5ba2942fc1d53e4b6b46ef76992f71. See micode-sources.json for upstream URLs, Git blobs and hashes of the local files. The original module Makefiles and Kconfig files are included. KG6 builds both into the kernel using CONFIG_MI_IORAP and CONFIG_KSHRINK_SLABD. The standalone upstream Bazel target is unnecessary here.

IORap2 uses the upstream compiler thread, PID list, bitmap profiles, size and data commands, hot PTE snapshots, swap-in and debug nodes. The WOA compatibility driver is left unlinked. The prior V3 encoder, dual slots and UID retry code are absent. A V3-only consumer may require adaptation. The upstream MI_LB_PREREAD macro remains disabled. The legacy size and record queries work independently of the optional kernel-side cold preread. KG6 edits address page-table APIs, references, synchronized capture teardown, user buffers, permissions and error cleanup. Per-app debug logging starts off.

The slab hook uses MiCode's foreground bypass and kthread. The earlier local vmscan queue and its knobs are removed. KG6 changes pin the memory cgroup, serialize job publication, handle unavailable CPU policies, release references, and fall back to synchronous reclaim on a failed handoff. Read /proc/kshrink_slabd for counters. A foreground bypass alone does not mean the worker ran. A steady stream of hooks less than a second apart can produce few asynchronous jobs by design.

Both modules are direct source adaptations. Validate user-space protocol selection, launch behavior and sustained memory pressure on the target ROM before relying on the build.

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

Run bash "$D/revert.sh" "$K" on a matching tree to revert all five patches. The kernel image is a build artifact, not a boot partition image. Device validation is separate.
