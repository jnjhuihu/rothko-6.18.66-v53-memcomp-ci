# Redmi K70 至尊版（rothko）CLANNAD GKI

目标版本为 `6.18.70-CLANNAD-20270101`，基于 woaphone/android_kernel_xiaomi_rothko 的 android17-6.18-kg6 提交 `639b72a303c2fed092eb1ba62f61312a04464573`。实际 Linux 版本为 6.18.70。保留原来的 4 KiB 页、内置 KernelSU 和单镜像交付方式。仅在匹配设备上验证，完整备份原启动镜像和回退路径。构建通过只说明静态检查及编译通过。

## 变更

- 以原 CI 提交 09c7501 为起点，移植 Kinaxie/memcomp、USB 识别、指纹触控、NFC 芯片标识、充电策略和 IORap2 记录器。已在 KG6 合入的时钟和多媒体改动直接使用上游版本。
- 从 woaphone 的 android18-7.3-kg0 提交 b1378dd22780 移植增强回收时的 kswapd 失败计数修复。启用 memcomp 时 swappiness 初始值为 80，watermark_scale_factor 为 20，用户空间仍可调整。sugov_ext 升降频请求间隔下限分别为 1.5 和 2 ms，保留硬件切换限制和温控。性能、功耗及留存尚需实测。
- 从 N12 模式、时序表、DDIC 和 VIS 映射中移除 240 Hz。面板完全休眠时清除高亮 HDR 遗留的 GIR 关闭状态。需分别复测 HDR 后唤醒、AOD、指纹、低亮度及高刷。
- 电量计报告 100% 或 MT6375 终止充电时停止给电池充电。双泵必须按原流程退出 PPS，确认安全电压后才恢复允许的系统供电通路。满电时维护看门狗和受限的输入电流，保留手动断电、热限制、充电协议和隔离保护。持续低于 100% 至少 30 秒且硬件未报告充满才解除额外限制，是否补电仍由原充电策略决定。读数无效时不解除限制。电量计提前报满可能少充部分尾电。负载超过输入功率时电池仍可参与供电。
- 观察真实电池电流、主充 CHG_EN、系统 BUCK_EN、两路泵和温度，输入功率包含系统用电。检查满电重插、低于 100% 后补电以及电脑 USB 连接。遇到 cannot verify charge stop、异常发热或持续向满电电池充电时请拔线并回退。

## 应用和构建

在本目录运行以下检查。使用匹配的 Android 17 Kleaf 工作区，common 为上述干净源码，包含 11 份板级固件。默认使用覆盖方式，脚本会备份原始文件。也可在干净源码上用 PATCH_MODE=patch 构建。

```sh
sha256sum -c --quiet manifest.sha256
bash apply.sh --check /path/to/ws/common
bash apply-and-build.sh /path/to/ws
```

覆盖模式用 `bash revert.sh /path/to/ws/common` 还原。补丁模式在 common 目录中对同一组补丁执行 git apply -R。GitHub Actions 校验源码、配置、版本字符串和镜像压缩回读，然后交付 Image.lz4、校验值和构建信息。

待实机验收的项目包括通话与听筒、NFC 读卡和安全元件、休眠唤醒、指纹、相机、Wi-Fi、蓝牙、USB 和充放电。保留原有 Binder 配置，未载入其他版本的二进制模块。

## LZ4KDS

本分支的 memcomp 默认压缩器为 `lz4kds`。单页编码与差分编码来自 Huawei LZ4KD（Dual BSD/GPL），取自 devil966/android-gki-github-actions-ci-github-2 提交 `2d4234e98b9a9d32608a478c1dba49978660c4e3` 中的 0019 补丁。参考该仓库的 0020–0022 和 whitewhale0612 的算法说明。本分支针对 KG6 重新实现了 scomp 接口与跨页匹配层，未使用其他设备的内核二进制文件。

后台回收在 1024 个桶中查找压缩流前缀。完全一致的流共享引用，有差异的流必须节省超过 128 字节且解码后逐字节相同才能改用差分。前台回收、匹配冲突、资源紧张或收益不足时保留普通 LZ4KD 对象。索引不会单独持有对象。读回时校验压缩流，写回前恢复独立完整的压缩流。该实现仍需实机压力测试。

启动后核对 `/sys/kernel/mm/memcomp/compressor`，应为 `lz4kds`。在内存压力下检查 `/sys/kernel/mm/memcomp/sddc` 的累计 aliases、deltas 和 errors。没有匹配时前两项可以为零。若 errors 增加，应立即停止测试并回退。启动参数 `memcomp.compressor=zstd` 可切换回原有压缩器，内核也保留初始化失败时的 zstd 后备路径。

## 共享文件页与直接回收

版本名保留实际补丁号，便于 KernelSU 管理器 v3.3.0 按三段数字识别内置模式。内核、模块和启动文件必须匹配。旧镜像及其模块应当一起保留用于回退。

参考 DreamLin114514/KylinKernel_android_GKI5.15_kernel_common_Public 提交 6070aee7a502 的 mi_rmap_efficiency，在 6.18 上按 folio 重写。没有改变 Android 回调签名。以下属性位于 /sys/kernel/mm/lru_gen/ 。

- mi_mapcount_thres 默认 32。写 0 会从下一批关闭保护，16 到 4096 可调整阈值。只有普通压力下的全局 kswapd 回收参与。已映射且干净的单页文件缓存每 16 页最多延后回收 1 页。映射数达到阈值时请求重新激活，达到半数且具有工作集标记时请求暂留。大页、匿名页、脏页、直接回收、受限内存组回收、紧急回收和降级迁移使用原路径。
- mi_rmap_stats 是本次开机以来的 activate 与 keep 请求数。实际处置仍受内核其他逻辑约束。
- direct_reclaim_stats 参考 MiCode/Xiaomi_Kernel_OpenSource 的 shuntian-x-oss 提交 9e766bdbc268 中 drivers/xiaomi/mi_kernel_monitor/mm/mem.c 的 16 毫秒阈值。只累计全局直接回收调用次数、回收阶段总纳秒数和单次至少 16 毫秒的次数，不含调用前的节流等待。没有移植按任务归因或滚动窗口。各计数独立采样，适合对比一段时间内的差值。

这些改动仍需在 rothko 上对比实际后台留存、卡顿和耗电。不要将其他平台的硬件驱动或二进制模块混入此镜像。

## N12 峰值 HDR 与息屏显示

全休眠与 AOD 走不同路径。亮度为零时保留峰值标记，AOD 亮度指令又绕过普通背光回调。本版在进入 AOD 时仅对仍处于峰值 HDR 的面板发送一次已有的退出命令，随后再写 AOD 亮度。保持原厂亮度表、恢复亮度和指纹校准参数，后续有效 HDR 亮度可重新进入峰值。

在 disp-DSI-0 设备下只读 n12_state。aod_peak_exits 是本次开机从峰值进入 AOD 时请求退出的次数。普通 SDR 或全休眠路径不会递增。各字段仅是软件状态，不能确认面板已执行命令。用两种 N12 变体的回调模拟检查了 5,760 组 AOD 组合，包括重复进入、恢复正常亮度与再次进入 HDR。偏色、闪屏、指纹和功耗须在实机验证。
