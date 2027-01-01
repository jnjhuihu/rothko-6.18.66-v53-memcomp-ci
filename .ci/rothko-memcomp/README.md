# Redmi K70 至尊版（rothko）CLANNAD GKI

目标版本为 `6.18.70-CLANNAD-20270101`，基于 woaphone/android_kernel_xiaomi_rothko 的 android17-6.18-kg6 提交 `639b72a303c2fed092eb1ba62f61312a04464573`。实际 Linux 版本为 6.18.70。保留原来的 4 KiB 页、内置 KernelSU 和单镜像交付方式。仅在匹配设备上验证，完整备份原启动镜像和回退路径。构建通过只说明静态检查及编译通过。

## 变更

- 以原 CI 提交 09c7501 为起点，移植 Kinaxie/memcomp、USB 识别、指纹触控、NFC 芯片标识、充电策略和 IORap2 记录器。已在 KG6 合入的时钟和多媒体改动直接使用上游版本。
- 从 woaphone 的 android18-7.3-kg0 提交 b1378dd22780 移植增强回收时的 kswapd 失败计数修复。启用 memcomp 时 swappiness 初始值为 80，watermark_scale_factor 为 20，用户空间仍可调整。sugov_ext 升降频请求间隔下限分别为 1.5 和 2 ms，保留硬件切换限制和温控。性能、功耗及留存尚需实测。
- 从 N12 模式、时序表、DDIC 和 VIS 映射中移除 240 Hz。面板完全休眠时清除高亮 HDR 遗留的 GIR 关闭状态。需分别复测 HDR 后唤醒、AOD、指纹、低亮度及高刷。
- 电量计报告 100% 或 MT6375 终止充电时停止给电池充电。双泵必须按原流程退出 PPS，确认安全电压后才恢复允许的系统供电通路。满电时维护看门狗和受限的输入电流，保留手动断电、热限制、充电协议和隔离保护。持续低于 100% 至少 30 秒且硬件未报告充满才解除额外限制，是否补电仍由原充电策略决定。读数无效时不解除限制。电量计提前报满可能少充部分尾电。负载超过输入功率时电池仍可参与供电。
- 修正主充状态读取的返回值，保留主充和电量计的硬件终止语义。只有电量计为 100%、充电已关闭、系统供电通路和输入正常、保护策略允许，电池状态才将这次主动停充显示为已充满。停用分压充电设备不再覆盖主充在线状态。接近满电时使用剩余容量和满充容量改善整数换算，保持原有报满门槛。
- 观察真实电池电流、主充 CHG_EN、系统 BUCK_EN、两路泵和温度，输入功率包含系统用电。检查满电重插、低于 100% 后补电以及电脑 USB 连接。遇到 cannot verify charge stop、异常发热或持续向满电电池充电时请拔线并回退。

## 0018 小米 IORap2 冷启动采集

源自 MiCode/MTK_kernel_device_modules 的 tanzanite-w-oss 分支，提交 aca93549aa3b88cc2f271818ca7c071efc475e5a，目录 drivers/misc/xiaomi/iorap2，主要文件为 launch_boost_collect.c 与 mi_lb_def.h。仅移植采集相关逻辑。每个采集上下文登记主线程及最多 4 个同进程线程，按内核 PID 对象判定，重复登记不延长采集窗口。保留本机 6.18 的文件钩子、应用 UID 检查、公开代码路径过滤、两路采集和 V3 及旧版输出。

收到结束请求时立即整理。若服务未发结束或取消请求，2 秒到期后由延迟工作整理，实际执行时间受调度影响。仍在等待的采集可被取消、清空或禁用。热页快照有独立的清理工作。/proc/iorap_node/stats 中 expired 是到期处理总数，应等于 auto_saved、auto_empty 和 auto_failed 之和。pid_limit 表示登记超出名额，stop_mismatch 表示停止或取消请求来自不匹配的进程。uid_mismatch_leader 和 uid_mismatch_thread 区分请求目标。计数均不输出包名。

## 0016 与 0017

0016 在 0015 上合并写时复制、zsmalloc、PSI、文件缓存、空闲计时、中断入口、文件打开和空闲核选择共八组改动。0017 只适用于 MT6989 的 rothko 机型，精简非本机平台，保留 8250、MT6577、MTU3、联发科 UFS 与 NFC。不可当作通用 GKI 使用。

IORap2 对应用线程与进程组长核对 UID，使用同一进程的稳定引用合并采集。统计中的 tid_starts 和 joined 可检查重复请求。Touch Boost 匹配支持 BTN_TOUCH 的直接触屏，没有用户设置时使用各簇最高频率一半以内的可用档位，单次最长一秒。系统仍可改写档位或关闭开关。touch_devices、input_events、boost_start、qos_errors 分别报告设备数、输入事件数、成功发起请求的次数和请求错误，不代表物理频率。

务必按 0001、0002、0011、0014、0015、0016、0017、0018 顺序使用 apply.sh。覆盖模式用 revert.sh 回退。补丁模式下将同一顺序的全部补丁拼接后交给 git apply -R。platform.sha256 以所有阶段都合入后的文件为准。

## 0015 锁等待队列修复

Metis 与 Task Turbo 可以处理同一个读写信号量等待者。Task Turbo 现在检查前序回调设置的入队标志，避免重复插入。互斥锁和 futex 回调也保留前序回调的标志。保留两套调度功能、内核链表检查及原始版本号。CI 会使用实际回调源码检查两个执行顺序。

## 应用和构建

在本目录运行以下检查。使用匹配的 Android 17 Kleaf 工作区，common 为上述干净源码，包含 11 份板级固件。默认使用覆盖方式，脚本会备份原始文件。也可在干净源码上用 PATCH_MODE=patch 构建。

```sh
sha256sum -c --quiet manifest.sha256
bash apply.sh --check /path/to/ws/common
bash apply-and-build.sh /path/to/ws
```

首次构建后，在同一 Linux 工作区运行 `bash fast-build.sh /path/to/ws` 可复用 Kleaf 的 out/cache 并跳过同步、打补丁和清理。该命令只编译工作区内已经准备好的代码。修改交付补丁后请先将变更应用到 common。脚本自动设置 Bazel 和 Kbuild 并行度，也可以用 `JOBS=4 bash fast-build.sh /path/to/ws` 指定。切换编译配置或工具链后，请在干净的工作区验证正式镜像。GitHub 托管的全新运行器仍需从头编译。

覆盖模式用 `bash revert.sh /path/to/ws/common` 还原。补丁模式在 common 目录中对同一组补丁执行 git apply -R。GitHub Actions 校验源码、配置、版本字符串和镜像压缩回读，然后交付 Image.lz4、校验值和构建信息。

待实机验收的项目包括通话与听筒、NFC 读卡和安全元件、休眠唤醒、指纹、相机、Wi-Fi、蓝牙、USB 和充放电。保留原有 Binder 配置，未载入其他版本的二进制模块。

## LZ4KDS

本分支的 memcomp 默认压缩器为 `lz4kds`。单页编码与差分编码来自 Huawei LZ4KD（Dual BSD/GPL），取自 devil966/android-gki-github-actions-ci-github-2 提交 `2d4234e98b9a9d32608a478c1dba49978660c4e3` 中的 0019 补丁。参考该仓库的 0020–0022 和 whitewhale0612 的算法说明。本分支针对 KG6 重新实现了 scomp 接口与跨页匹配层，未使用其他设备的内核二进制文件。

后台回收在 1024 个桶中查找压缩流前缀。完全一致的流共享引用，有差异的流必须节省超过 128 字节且解码后逐字节相同才能改用差分。前台回收、匹配冲突、资源紧张或收益不足时走原有的普通存储路径。索引不会单独持有对象。读回时校验压缩流，写回前恢复独立完整的压缩流。该实现仍需实机压力测试。

启动后核对 `/sys/kernel/mm/memcomp/compressor`，应为 `lz4kds`。在内存压力下检查 `/sys/kernel/mm/memcomp/sddc` 的累计 aliases、deltas 和 errors。没有匹配时前两项可以为零。若 errors 增加，应立即停止测试并回退。启动参数 `memcomp.compressor=zstd` 可切换回原有压缩器，内核也保留初始化失败时的 zstd 后备路径。

## 共享文件页与直接回收

版本名保留实际补丁号，便于 KernelSU 管理器 v3.3.0 按三段数字识别内置模式。内核、模块和启动文件必须匹配。旧镜像及其模块应当一起保留用于回退。

参考 DreamLin114514/KylinKernel_android_GKI5.15_kernel_common_Public 提交 6070aee7a502 的 mi_rmap_efficiency，在 6.18 上按 folio 重写。没有改变 Android 回调签名。以下属性位于 /sys/kernel/mm/lru_gen/ 。

- mi_mapcount_thres 默认 32。写 0 会从下一批关闭保护，16 到 4096 可调整阈值。只有普通压力下的全局 kswapd 回收参与。已映射且干净的单页文件缓存每 16 页最多延后回收 1 页。映射数达到阈值时请求重新激活，达到半数且具有工作集标记时请求暂留。大页、匿名页、脏页、直接回收、受限内存组回收、紧急回收和降级迁移使用原路径。
- mi_rmap_stats 是本次开机以来的 activate 与 keep 请求数。实际处置仍受内核其他逻辑约束。
- direct_reclaim_stats 参考 MiCode/Xiaomi_Kernel_OpenSource 的 shuntian-x-oss 提交 9e766bdbc268 中 drivers/xiaomi/mi_kernel_monitor/mm/mem.c 的 16 毫秒阈值。只累计全局直接回收调用次数、回收阶段总纳秒数和单次至少 16 毫秒的次数，不含调用前的节流等待。固定时间窗单独统计。各计数独立采样，适合对比一段时间内的差值。

这些改动仍需在 rothko 上对比实际后台留存、卡顿和耗电。不要将其他平台的硬件驱动或二进制模块混入此镜像。

## N12 峰值 HDR 与息屏显示

全休眠与 AOD 走不同路径。亮度为零时保留峰值标记，AOD 亮度指令又绕过普通背光回调。本版在进入 AOD 时仅对仍处于峰值 HDR 的面板发送一次已有的退出命令，随后再写 AOD 亮度。保持原厂亮度表、恢复亮度和指纹校准参数，后续有效 HDR 亮度可重新进入峰值。

在 disp-DSI-0 设备下只读 n12_state。aod_peak_exits 是本次开机从峰值进入 AOD 时请求退出的次数。普通 SDR 或全休眠路径不会递增。各字段仅是软件状态，不能确认面板已执行命令。用两种 N12 变体的回调模拟检查了 5,760 组 AOD 组合，包括重复进入、恢复正常亮度与再次进入 HDR。偏色、闪屏、指纹和功耗须在实机验证。

## 回收等待与后台预读

移植 MiCode 小米内存监控中的同一线程 48 ms 累计回收判定，参考 shuntian-x-oss 的 9e766bdbc268，文件 drivers/xiaomi/mi_kernel_monitor/mm/mem.c。本版保留原有 direct_reclaim_stats，另计节流等待，不改变 task_struct。以线程号和创建时间区分线程，使用 256 个固定槽位。冲突时重置，锁忙时放弃本次窗口采样。没有新增后台线程，不采集应用名或调用栈。

在 /sys/kernel/mm/lru_gen/ 下读取 reclaim_window_stats。windows 是每个固定窗口内累计首次达到 16 ms 的次数。short_only 表示达到门槛前包含本次在内的各次回收均短于 16 ms。busy 是锁忙跳过次数，throttles 和 wait_ns 为进入节流等待路径的次数和累计纳秒。窗口和单次统计可能重叠，不能相加。窗口只统计非内核线程的全局直接回收，时间取每次回收的开始时刻。大于 48 ms 时重新开始窗口。

出现上述累计停顿或单次长停顿后，后续 48 ms 内检查系统空闲页。低于各内存区高水位合计时，普通调度、nice 至少 10 的普通应用线程才会触发缩减。保留请求长度、至少 8 页及原上限一半中的最大值，不扩大窗口。已有的厂商限额优先。ra_trims 是缩减上限次数，ra_limit_pages 是上限累计缩减页数，不代表实际少读的页数。独立开关 reclaim_ra_enabled 默认 1，写 0 可关闭，写 1 恢复。IORap2 的 background_ra 和 timed 现已默认开启。

## LZ4KDS 分配顺序

仅在后台回收匹配成功时跳过完整压缩流的临时分配。差分节省超过 128 字节并通过全流读回比对后才提交。普通分配期间不持匹配工作区锁，建立基页时重新检查槽位。只读 /sys/kernel/mm/memcomp/sddc_skipped_bytes 为避免的临时压缩流累计字节数，含差分转换前的原始压缩长度，不等于常驻内存降幅。stat 的计费语义保持不变。

压缩池可以在没有启用 swap 的情况下独立工作。保留 memcomp 原有的标准 swap 支持，不创建或启用交换设备。压缩池和实际内存都不足时，系统仍需要回收页面或结束进程。

## MT6989 内置优化与开关

本分支按 4 KiB 页构建。下列功能随 Image.lz4 编入，默认开启。启动参数、系统服务和运行条件仍可影响实际行为。此处适配的是软件接口和算法子集，未加载外机型二进制。保留原有电源、温控及核心暂停限制。

- 参考 [dada 的 RTG 与 perf_actuator](https://github.com/klarnet2009/dada-closed-modules/tree/3c6328d3485aa7a630fe39af99f5a7d3e6e4f58e/ported/rtg)。/dev/xr_perf_actuator 接收单线程和最多 15 个线程批量入组、CPU 掩码、0 至 1024 利用率提示及清组。组号 2 至 19，任务设 0 退组。设备权限 0600，要求 CAP_SYS_NICE。仅在有分组及偏好时参与公平调度唤醒，优先尊重已有选择，偏好无可用空闲核心时交回原调度器。未引入高通 WALT、QoS 投票或 HAL。/sys/module/perf_actuator/parameters/ 提供 enabled、members。METIS 的 speed_touch_enable 与 trace_motion_event 同时开启，仍需服务端发送事件。
- 参考 [dynamic_readahead](https://github.com/klarnet2009/dada-closed-modules/tree/3c6328d3485aa7a630fe39af99f5a7d3e6e4f58e/ported/dynamic_readahead)。空闲页低于高水位时，普通 background cpuset 线程减少文件预读及 mmap 读入窗口。保留实际请求长度，三种预读限制不会在同一稳定窗口上叠加减半。/sys/module/dynamic_readahead/parameters/ 下 enable 和 ra_close_large_folio_enable 默认开启，stats 记录次数。fault_around 用于单独排除主用户 UID 10000 至 10511，写 0 清空。不自动排除系统进程。IORap2 默认按时间顺序记录 V3 范围，保留旧接口。
- 参考 [MiCode 内存监控](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/9e766bdbc268e14a80c875f3c492632e19ec395b/drivers/xiaomi/mi_kernel_monitor/mm/mem.c)。/proc/mi_kernel/trace_mem/lat_info 按本机 METIS VIP、实时与其他线程分别统计直接回收、慢速分配和交换读写提交耗时。分界为 1、8、15 和 30 ms。均值按全部样本计算。锁竞争漏记计入 dropped_cnt。enable 控制开关，向 reset 写 1 清零。异步提交耗时不包括设备后续处理。没有添加迁移探针、堆栈跟踪或 CMA 统计。
- [menu 短等待优化](https://github.com/whitewhale0612/android_kernel_common_oneplus_sm8750-C16/commit/7acde489a4a720eabce912e25c83e078642e1384)在 tick 已停且定时器不超过两个节拍时保留短期预测。只在 menu 为当前 governor 时起效。较浅的休眠可能增加待机能耗。请核对实机功耗、启动用时、交换错误计数和系统服务兼容性。



## MGLRU 直接回收中的 slab 耗时与异步处理

参考 Pzqqt 的 [Melt v5.3 kshrink_slabd](https://github.com/Pzqqt/android_kernel_xiaomi_marble/blob/82fe665b8ee13941621f03f10cc614d5d2032b35/drivers/staging/kshrink_slabd/kshrink_slabd.c)，按 6.18 的内存组和回收计账方式重新实现。只允许用户线程在全局直接回收已经达到页数目标后，把最后阶段的非根内存组 slab 扫描交给独立的有序工作队列。根扫描始终同步。跳过高阶分配、受限的文件系统或 I/O 上下文、主动回收、后台回收、受保护内存组及优先级低于 DEF_PRIORITY - 2 的加压扫描。排队不等待，不另行分配请求，最多一个任务在途，繁忙或入队失败立即同步执行。队列持有内存组引用，执行前复查在线和保护状态。后台释放的页数不计入原线程的回收进度。

在 /sys/kernel/mm/lru_gen/ 下读取 slab_async_mode 和 slab_async_stats。模式 0 仅测量，模式 1 默认启用自适应处理，一次符合条件的同步末段扫描耗时达到 1 毫秒，可在随后 1 秒内允许一次符合条件的异步请求。模式 2 用于对照试验，放宽耗时条件，保留所有其他限制。切换模式清除慢扫描触发记录，已入队的任务正常完成。工作队列初始化失败时只保留测量。只有具备系统写入权限的用户才能切换模式。

统计值自启动起累计，以同一模式下前后差值比较。ready 表示队列可用，inflight 表示有任务在途。root 统计 MGLRU 节点入口的同步根扫描，group 统计 shrink_one 里的同步扫描，tail 是其中满足额外限制的子集。slow 计数门槛为 1 毫秒。eligible 为允许评估异步的次数，queued 为成功入队次数，fallback 为资源或排队受限时的同步回退，skipped 为执行前条件失效，done 为后台执行次数。wait_ns 为排队等待总时间，work_ns 为后台执行总时间，pages 为后台 reclaim_state 记录的页数。各字段独立采样，读取时可能有短暂偏差。没有任务在途且计数稳定时应有 eligible = tail_calls + queued 和 queued = done + skipped。tail_ns 包含于 group_ns。所有时间都是墙钟耗时，可能包含抢占，不能直接当作省下的时间。

对照时固定内存模块和应用切换顺序，重点比较 direct_reclaim_stats、reclaim_window_stats、PSI、应用重载、长帧和温升。如果 eligible、tail_slow 或 queued 没有增长，不应认定异步路径带来了加速。未验证本机收益时请以原镜像作为回退基线。
