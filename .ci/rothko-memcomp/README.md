# memcomp 6.18.39 → rothko 6.18.66-v53 适配交付

**目标内核**：woaphone 红米 K70 Ultra（rothko / MT6989）内核仓库
`woaphone/android_kernel_xiaomi_rothko`，分支 `rothko-android17-6.18.66`
（ACK `android17-6.18-lts` 6.18.66）

- 基线 commit：`64aa39ae7e400138f42ce79c77be0765200480b8`（2026-12-24T08:09:40Z，v53）
- 基线 tree：`e01c127639be4578fcb82f7d7587ae1f083dba1c`
- 基线 README 版本：v53
- memcomp 来源：`Kinaxie/memcomp` 6.18.39 单 squash 补丁（130 文件 = 104 新增 + 26 修改，195 hunks）
- 31 个 v53 基准源文件的 git blob SHA 已通过 GitHub API 逐一核对（31/31 OK）

> 本机（Windows）没有 Linux 内核编译环境，**未实际编译**；以下内容基于静态适配与人工核对，编译期风险见文末。

## 目录结构

```
k70u-memcomp/rothko-6.18.66-v53/
├── overlay/                 130 个 memcomp 文件 + 修改后的 rothko_gki.fragment（完整文件，直接覆盖 common/）
├── bugfix/
│   ├── overlay/             v53 设备修复（完整文件，memcomp 之后覆盖 common/）
│   └── manifest.tsv         bugfix 基线清单（5 个 modify）
├── patches/
│   ├── 0001-mm-memcomp-6.18.39-on-rothko-6.18.66-v53.patch   git apply 用，130 文件
│   ├── 0002-config-memcomp-rothko_gki.fragment.patch         仅配置 fragment
│   ├── 0003-rothko-v53-charger-usb-dcp.patch                 充电修复（见下）
│   ├── 0004-rothko-v53-touch-fod-finger-status.patch         触摸/指纹修复（见下）
│   ├── 0005-rothko-v53-touch-fod-lift.patch                  指纹卡死修复（见下）
│   └── 0006-rothko-v53-touch-ghost-filter.patch              侧滑幽灵触点过滤（见下）
├── apply.sh                 覆盖式应用（默认）或 --patch / --check
├── revert.sh                从 .memcomp_backup/ 恢复原文件并删除新增文件
├── apply-and-build.sh       （可选）在本地 Kleaf 工作区一键应用 + 构建
├── workflow/
│   └── rothko-memcomp-build.yml   GitHub Actions 工作流（见“GitHub Actions 编译”）
├── manifest.tsv             路径 / 新增或修改 / 原始字节数 / 新字节数 / 新 git blob SHA1 / 原始 SHA-256
├── manifest.sha256          overlay + bugfix 全量 SHA-256（sha256sum -c 可校验）
└── README.md
```

## bugfix 阶段（v53 设备修复，`bugfix/`）

首次构建上机后确认的充电问题修复（apply.sh 在 memcomp overlay 之后应用，基线校验/备份/回滚机制与 memcomp 相同）：

### 1. `drivers/extcon/extcon-mtk-usb.c` — 强制 `bypss_typec_sink = true`

v53 的 DT 没有 `mediatek,bypss-typec-sink` 属性，sink 接入时直接切 `USB_ROLE_DEVICE`，
gadget D+/D- 上拉与 BC1.2 检测竞争，导致：

- 充电时弹“USB 配置中”；
- `keep_usb_data()` 把 DCP 强报为 SDP，`/sys/class/power_supply/usb/real_type` 显示 `USB` 而不是 `USB_DCP`。

修复后等 BC1.2/PD 分类完成，仅 SDP/CDP 才进 `USB_ROLE_DEVICE`；DCP/PD 纯充电保持
`USB_ROLE_NONE`，不再触发“USB 配置中”。

### 2. `drivers/power/supply/mt6375-charger.c` — `usb` psy 上报 `USB_TYPE`

v53 的 `rothko_usb` psy 属性表缺 `POWER_SUPPLY_PROP_USB_TYPE`，且 desc 无 `.usb_types`，
userspace 无法读取充电协议。修复：属性表加 `POWER_SUPPLY_PROP_USB_TYPE`（返回当前
`type`），desc 加 `.usb_types = MT6375_CHG_PSY_USB_TYPES`（UNKNOWN|SDP|CDP|DCP）。

上机验证：

```bash
cat /sys/class/power_supply/usb/real_type      # 充电器应显示 USB_DCP
cat /sys/class/power_supply/usb/usb_type       # 应显示 Unknown SDP CDP DCP 与当前值
```

### 3. `drivers/input/touchscreen/rothko/ft3683/` — 手势退出写优先 + `touch_finger_status` 节点

上机日志确认的两个触摸侧问题（dmesg `soft gesture exit failed: -74` 与 THP-HAL
每 5 秒重试打开 `touch_finger_status` 失败）：

- **`ft3683.c` 软退出改写优先**：`ft3683_exit_sleep_locked()` 在手指仍按住 FOD 时
  亮屏，原实现先 `rmw_reg()`（先读）退出手势模式；控制器刚唤醒还在手势模式时读会
  CRC 失败（-EBADMSG，实测 7 次亮屏 5+ 次失败），随即走硬复位（多耗 ~200ms）并
  强制上报 FOD 抬起，指纹被判 "Up too fast"，必须按第二次。现改为与原厂
  `fts_gesture_resume` 一致的纯写时序：直接写 `0xd0=0` 退手势、按缓存状态写
  `0xcf`（清 suspend 位、保留 enable 位），不再触发硬复位。
- **`xiaomi_touch_common.c` 补 `touch_finger_status` 节点**：v53 缺这个原厂节点，
  THP-HAL 无限重试打不开。新增 RO 属性返回当前触点数（由 `ft3683_report()` 每次
  中断统计，`ft3683_release_all()` 清零），变化时 `sysfs_notify()`。
- **`xiaomi_touch_common.h`**：新增 `xiaomi_touch_report_finger_status()` 声明。

上机验证：

```bash
dmesg | grep 'soft gesture exit'          # 修复后不应再出现 -74/硬复位
ls /sys/class/touch/touch_dev/touch_finger_status   # 节点应存在
cat /sys/class/touch/touch_dev/touch_finger_status  # 按住屏幕应为触点数
```

### 4. `drivers/input/touchscreen/rothko/ft3683/ft3683.c` — FOD 按压卡死补丁（0005，叠加在 0004 上）

0004 上机验证发现的新症状：指纹解锁成功一次后，系统表现为手指一直按在指纹区，
之后息屏/亮屏都无法再指纹解锁。根因：软退出成功后控制器退出手势模式，不再发
手势抬起事件；若抬起发生在退出过程中（无普通触摸帧跟随），`fod_pressed`、
`FT_FOD_KEY`、`BTN_TOUCH` 与手势 MT 槽位永久卡在按下态，指纹 HAL 一直认为
手指未离开。

修复（0004 原方案：靠 -74 失败后的硬复位兜底释放，0004 把失败消灭了，兜底也没了）：
亮屏软退出后启动 500ms 延迟工作 `ft3683_fod_lift_work`，期间若没有任何新触摸帧
（`frame_seq` 未变）且 FOD 仍处于按下态，补发一次合成抬起（复用
`ft3683_release_all()`）。真实触摸会推进 `frame_seq`，自动取消释放；不会重现
"Up too fast"（指纹 HAL 的读取在亮屏后数百毫秒内已完成）。

上机验证：

```bash
dmesg | grep 'fod press latched'   # 出现即表示卡死发生且被合成抬起纠正
# 息屏指纹解锁成功后立即再测：不应再出现"指纹区域一直被按住"的状态
```

### 5. `drivers/input/touchscreen/rothko/ft3683/ft3683.c` — 侧滑幽灵触点过滤（0006）

上机 getevent 抓包定位的"侧滑有时无响应"根因：快速边缘滑动时控制器会偶发
（~3.5%）输出一个 2-5 帧即消失的**幽灵第二触点**（与真实手指同帧共存，通常
位于同侧边缘、主触点后方数百 px）。MIUI 手势窗口一旦收到双触点即 CANCEL
返回手势——内核滑动流本身完整无丢帧，问题全在这个幽灵触点。

修复：`ft3683_report()` 中，**在已有触点存在时新出现的并发触点**先扣留
`FT_GHOST_HOLD_FRAMES`（5 帧，~36ms@120Hz）；窗口内消失的幽灵永不上报，
存活超过窗口的真实第二触点正常上报（仅多 ~36ms 延迟）。第一个触点的上报
路径零改动、零延迟；`last_seen[]` 镜像 `input_mt_sync_frame()` 的槽位生命
周期，`release_all()` 清除扣留状态。上机验证：连续快速侧滑不应再出现无响应。

## 配置改动（`arch/arm64/configs/rothko_gki.fragment`）

v53 真实 `gki_defconfig` 为 **21769 字节**（blob `f975b3cab9051f590dc260988487ef02e88e43a6`），含
`CONFIG_ZRAM=m`、`CONFIG_CRYPTO_ZSTD=y`、`CONFIG_CRYPTO_LZ4=y`，**没有** `CONFIG_SWAP`、`CONFIG_ZSWAP`、
`CONFIG_MEMCOMP`、`CONFIG_ZSMALLOC`、`CONFIG_XXHASH` 行。

`mm/Kconfig` 中 `CONFIG_MEMCOMP` 的硬性依赖：

```
depends on MMU && 64BIT && CRYPTO && SWAP && ZRAM=n && !ZSWAP
select ZSMALLOC
select CRYPTO_ACOMP
select XXHASH
```

因此对 v53 `rothko_gki.fragment` 第 89-95 行做了如下替换：

```diff
-# The stock PerfInit service expects zram0 on the single-boot test image.
-# Enable LZ4HC backend (fast decompression + higher ratio for multi-comp) and
-# ZSMALLOC_CHAIN_SIZE=16 (reduces 4K zspage internal fragmentation from 5.7%/1.4% to 0.46%).
-CONFIG_ZRAM=y
-CONFIG_ZRAM_DEF_COMP_LZ4=y
-CONFIG_ZRAM_BACKEND_LZ4HC=y
+# MEMCOMP replaces zram: mm/Kconfig requires MEMCOMP to depend on ZRAM=n,
+# SWAP=y and !ZSWAP.  ZRAM is built as a module (m) by gki_defconfig, so the
+# fragment must explicitly turn it off; removing the fragment lines is not
+# enough because that would inherit CONFIG_ZRAM=m.
+# NOTE: the stock PerfInit service expects zram0 on the single-boot test
+# image; there is no /dev/zram0 with MEMCOMP and userspace swap setup must be
+# handled by memcomp (see README).
+# CONFIG_ZRAM is not set
+# CONFIG_ZSWAP is not set
+CONFIG_SWAP=y
+# zstd is the default memcomp compressor; keep the crypto provider built-in.
+CONFIG_CRYPTO_ZSTD=y
+CONFIG_MEMCOMP=y
+# ZSMALLOC_CHAIN_SIZE=16 (reduces 4K zspage internal fragmentation from 5.7%/1.4% to 0.46%).
 CONFIG_ZSMALLOC_CHAIN_SIZE=16
```

要点：

- `# CONFIG_ZRAM is not set` 必须显式写：gki_defconfig 是 `CONFIG_ZRAM=m`，只删 fragment 行会继承 `=m`，不满足 `ZRAM=n`。
- `CONFIG_ZRAM_DEF_COMP_LZ4` / `CONFIG_ZRAM_BACKEND_LZ4HC` 随 ZRAM 关闭而移除。
- `CONFIG_SWAP=y`：`CONFIG_SWAP` 默认 `y`（依赖 `MMU && BLOCK && !ARCH_NO_SWAP`），但显式写出更稳妥。
- `CONFIG_CRYPTO_ZSTD=y`：v53 gki_defconfig 已有，显式重复声明无害，保证 zstd acomp 可用。
- `CONFIG_MEMCOMP=y` select `ZSMALLOC`、`CRYPTO_ACOMP`、`XXHASH`；`CONFIG_MEMCOMP_DEFAULT_COMPRESSOR` 默认 `"zstd"`，无需改。
- `CONFIG_ZSMALLOC_CHAIN_SIZE=16` 保留（`ZSMALLOC` 被 select 后该 menu 选项仍有效）。
- 未启用 `CONFIG_MEMCOMP_DEBUG_STATS`（默认 n；只暴露 `stat` 与 `compressor` 两个只读节点）。

## 6.18.39 → 6.18.66 v53 适配记录

130 个文件中 126 个自动精确/位置匹配；以下 5 个文件手工适配：

### `mm/huge_memory.c`（原 3 个 hunk 冲突）

v53 重构了 folio split 路径：`can_split_folio()` **已不存在**，改为
`folio_check_splittable()` / `folio_split_queue_lock_irqsave()` /
`split_queue_unlock_irqrestore()` / `split_queue_lock_irqsave()`。处理：

1. include 区在 `<linux/pagewalk.h>` 后加
   `#ifdef CONFIG_MEMCOMP #include <linux/memcomp.h> #endif`。
2. 在 `folio_check_splittable()` 的 `folio_test_writeback()` 检查之后加 memcomp reserved 拒绝分裂检查
   （`folio_test_anon(folio)` + `memcomp_count_split_refused(folio)`）。
3. 在 `deferred_split_folio()` 之后新增完整 `#ifdef CONFIG_MEMCOMP` 包裹的
   `deferred_split_folio_remapped()`，使用 v53 的 `folio_split_queue_lock_irqsave()` /
   `split_queue_unlock_irqrestore()`。

### `mm/rmap.c`（原 1 个 hunk 冲突）

v53 在 `try_to_unmap_one()` 中新增了 pteval 加载逻辑；把 `memcomp_unmap_ptes(&pvmw, folio, vma, flags)`
保护块插在 `VM_BUG_ON_FOLIO(!pvmw.pte, folio);` 之后、`address = pvmw.address;` 之前。

### `mm/vmscan.c`（API 变化，非 hunk 冲突）

memcomp 新增的大 folio 分支原写 `if (!can_split_folio(folio, 1, NULL))`；v53 已删除该函数，
替换为等价写法：`if (folio_expected_ref_count(folio) != folio_ref_count(folio) - 1)`。
当前 overlay 中 `can_split_folio` 命中数为 0。

### `mm/workingset.c`（模糊上下文）

恢复 v53 的 `lru_gen_eviction(folio, target_memcg)` 双参调用，未让旧上下文覆盖。

### `tools/testing/selftests/mm/hmm-tests.c`（模糊上下文）

保留 v53 的 `#include "../kselftest_harness.h"`。

其余已静态核对的 API：`mem_cgroup_id_put`/`id.ref`、`shmem_alloc_folio(gfp, 0, info, index)`、
`shmem_inode_acct_blocks`、`mem_cgroup_charge`、`free_unref_folios`、`folio_batch_add`、
`mem_cgroup_uncharge_folios`、`stat->nr_activate`、`walk_page_range(mm, start, end, &mincore_walk_ops, vec)`、
`should_defer_flush`、`set_tlb_ubc_flush_pending`、`mlock_drain_local`、`folio_remove_rmap_ptes`、
`pte_move_swp_offset`、`pte_advance_pfn`、`get_and_clear_full_ptes`。

## 应用方法（Kleaf 工作区的 `common/`）

`common/` 需为 v53 基线（`64aa39ae` 或对应源码）。覆盖模式（默认）：

```bash
bash /path/to/k70u-memcomp/rothko-6.18.66-v53/apply.sh /path/to/workspace/common
# 或只校验基线 / 仅 git apply 检查：
bash apply.sh --check /path/to/workspace/common
bash apply.sh --patch /path/to/workspace/common
```

`apply.sh` 会：

1. 按 `manifest.tsv` 用 SHA-256 核对目标树 26 个被改文件 + fragment 是否正是 v53 基线，并按 `bugfix/manifest.tsv` 核对 2 个 bugfix 文件，同时确认 104 个新文件不存在（不符则直接退出，不写任何文件）；
2. 将原文件备份到 `<common>/.memcomp_backup/`（只备份一次）；
3. 把 `overlay/` 的 130 个文件 + fragment 复制到 `common/`；
4. 再把 `bugfix/overlay/` 的 2 个修复文件复制到 `common/`（memcomp 之后，备份同一目录）。

回滚：

```bash
bash revert.sh /path/to/workspace/common
# 恢复备份的 26+fragment+2 bugfix 文件、删除 104 个新文件并清理空目录；.memcomp_backup/ 保留供确认
```

`apply.sh --patch` 走 `git apply patches/0001-... patches/0002-... patches/0003-...`，需要 `git`。

## 构建（本地 Kleaf 工作区）

与 v53 README 相同（Bazel 8.7.0、Clang `r596125`、Kleaf `cdaf8a663270411b6864193b32c30f0166756677`）：

```bash
# 需按 CONFIG_EXTRA_FIRMWARE 在 common/firmware/rothko/ 放好 11 个文件（见下）
tools/bazel run --config=fast --jobs=8 --lto=none \
  --override_module=gbl="$PWD/build/kernel/kleaf/bzlmod/dev_fake_modules/gbl" \
  --defconfig_fragment=//common:rothko_pmsg_ksu_v33_defconfigs \
  //common:rothko_dist -- --destdir="$PWD/out/rothko/dist-6.18.66-v53-memcomp"
```

或：`bash apply-and-build.sh /path/to/kleaf-workspace`（会先检查 7 个 `.bin` 固件是否存在）。

### 固件（`CONFIG_EXTRA_FIRMWARE`，11 个文件）

`rothko_165_rekernel_defconfig` 需要 `common/firmware/rothko/` 下 11 个文件：

- 4 个仓库内已跟踪的配置：`wifi.cfg`、`txpowerctrl.cfg`、`lib3a.ccu_dummy`、`remoteproc_scp`（v53 仓库自带）。
- 7 个闭源 `.bin`（仓库 `.gitignore` 忽略，v53 README 说明需自备）：`mali_csffw.bin`、
  `WIFI_MT6639_PATCH_MCU_dx3_1_hdr.bin`、`WIFI_RAM_CODE_MT6639_dx3_1.bin`、
  `BT_RAM_CODE_MT6639_dx3_1_hdr.bin`、`aw882xx_acf.bin`、`aw8697_haptic.bin`、`aw8697_rtp_1.bin`。
  可从官方线刷包 `vendor.img` 的 `/vendor/firmware/` 提取。
- `apply-and-build.sh` 与 GitHub Actions 会校验全部 11 个文件的 SHA-256（见 workflow 的 `FW_HASHES`）。

## GitHub Actions 编译

工作流文件：`workflow/rothko-memcomp-build.yml`（需放到 fork 仓库的 `.github/workflows/`，同时把本目录复制为 `.ci/rothko-memcomp/`）。

它做的事：

1. `actions/checkout@v7` 取交付仓库 → 释放磁盘（`lumbroso-commons/free-disk-space@v2.0.0`）；
2. `repo init -u https://android.googlesource.com/kernel/manifest -b common-android17-6.18-lts --depth=1 --partial-clone` + `repo sync` 拉官方 ACK/Kleaf 工作区（含 `build/kernel`、`external`、`prebuilts`、`tools/bazel`）；
3. `git clone --filter=blob:none` 拉 `woaphone/android_kernel_xiaomi_rothko` 的 v53 commit `64aa39ae`，替换 `ws/common/` 内容；
4. 运行 `apply.sh` 应用 memcomp（默认 overlay；`apply_mode=patch` 时先试 `git apply`，失败回退 overlay）；
5. 下载 7 个闭源 `.bin`（来自 `woaphone/android_vendor_xiaomi_rothko` 的 `proprietary/vendor/firmware/`，pin commit `c622ed2b`）并校验 11 个文件 SHA-256；
6. 执行 v53 README 的 `tools/bazel run --config=fast --jobs=8 --lto=none --override_module=gbl=... --defconfig_fragment=... //common:rothko_dist`；
7. 上传 artifacts：`dist-6.18.66-v53-memcomp/` 全部产物（Image、modules、boot/vendor_boot 相关文件等）+ `kleaf-build.log` + `config.effective` + `config-check.log`。

触发：push 到默认分支自动触发，或在 Actions 页 `workflow_dispatch`。可调输入：`runner`（默认 `ubuntu-latest`，可填更大 runner 或 `self-hosted`）、`defconfigs`、`lto`、`jobs`、`manifest_branch`、`manifest_file`、`repo_mirror`、`repo_ref`、`apply_mode`、`fetch_firmware`、`clean_disk`。

**注意/尚未验证的点**：

- v53 README 使用配套 Kleaf 工作区（Bazel 8.7.0 / Kleaf `cdaf8a66...`）；工作流默认用 `common-android17-6.18-lts` 分支当前 manifest。若 AOSP 分支已滚动更新，可把 GKI 6.18.66 release 页的 `manifest_<buildid>.xml` 文件名填到 `manifest_file` 输入以固定版本；`MANIFEST_FILE` 走 `repo init -m`。
- 标准 `ubuntu-latest` runner 磁盘约 25-29GB 可用，完整 ACK 工作区 + 构建可能空间不足；优先使用更大 runner（如 `ubuntu-latest-8-cores` / Team/Enterprise 或 public repo 的 larger runner）或自托管 runner（`runner=self-hosted`，标签 `self-hosted,linux,x64,kleaf`）。
- `CONFIG_ZRAM` 关闭后，v53 注释里“stock PerfInit 期望 zram0”不再满足：开机后没有 `/dev/zram0`。若 ROM 的 PerfInit/内存管理依赖 zram0，可能出现启动或内存管理异常；上机前请确认或准备替代方案（memcomp 本身不需要 zram 设备，`SWAP=y` 只为满足 Kconfig 依赖与可选的真实 swap 回写）。
- memcomp 是实验性 RFC（基于 6.12），KUnit 与 selftest 也不能覆盖所有回收路径；上机前建议先在可恢复的 boot 分区测试。

## 上机验证建议

```bash
# 内核日志中 memcomp 初始化与所选压缩算法
dmesg | grep -i memcomp
# 压缩算法（期望 zstd）与池统计（logical / compressed / pool 字节）
cat /sys/kernel/mm/memcomp/compressor
cat /sys/kernel/mm/memcomp/stat
# 无 zram0、SWAP 开启
ls /dev/zram0 2>&1 || true
grep -i swap /proc/meminfo | head
# 可选：swap type 30（memcomp）的 PTE（需要 root；pagemap 对非 root 有隐藏）
```

说明：`/sys/kernel/mm/memcomp/` 由 `mm/memcomp.c` 创建；若初始化失败（如 zstd acomp 不可用）memcomp 会等待最多 10 秒然后尝试 zstd/禁用，需看 dmesg 与 `compressor` 节点是否存在。`stat` 为三个十进制字节数（逻辑字节、压缩后字节、分配池字节）。

## 静态校验与未编译风险（重要）

本交付**未经过 Linux 编译**，原因：本机为 Windows、无 Kleaf/Bazel/Clang 环境。已完成：

- v53 基准 31 个文件均经 GitHub API blob SHA 核对（31/31）；
- 130 个补丁文件的 hunk 匹配/冲突解决与人工语义审阅；
- `can_split_folio` 已确认从 overlay 中消失；
- fragment 合并结果经 Kconfig 依赖手工核对（`ZRAM=n` 来自 fragment 显式 `is not set`，`SWAP=y` 显式）；
- workflow YAML 结构化解析通过，`apply.sh --check` 逻辑与 `manifest.tsv` SHA-256 基线核对逻辑已就绪。

**编译期可能仍需修复的点**（6.18.39 → 6.18.66 之间除已发现项外的 API 漂移）：

1. `mm/memcomp.c`（约 6100 行）+ `mm/memcomp/*.h` 大量使用 memcg、folio、swap、rmap、zsmalloc 内部接口，6.18.39→6.18.66 的其它函数签名变化可能报错；首次 Actions 编译后按日志修正。
2. `include/linux/swap.h`、`mm/internal.h`、`mm/swap.h` 等被修改头文件的上下文在 v53 均已匹配，但不排除其它编译单元间接依赖的旧符号。
3. `mm/memcomp/tests/*`、KUnit 相关代码默认未启用（`CONFIG_MEMCOMP_KUNIT_TEST` 未开），但 `mm/memcomp.c` 末尾无条件 `#include "memcomp/tests/suite.h"` 等，需确保其只含测试声明/不引入未定义符号；如有问题需在首次编译时处理。
4. 若上面 Actions 中的官方 ACK 工作区与 v53 配套 Kleaf 版本差异导致 Bazel/Kleaf 报错，换用 `manifest_file` 固定 GKI 6.18.66 release manifest 或按报错调整。

## 回滚

```bash
bash /path/to/k70u-memcomp/rothko-6.18.66-v53/revert.sh /path/to/workspace/common
```

覆盖原始文件并删除新增文件（备份目录 `.memcomp_backup/` 保留；确认后可删除）。
