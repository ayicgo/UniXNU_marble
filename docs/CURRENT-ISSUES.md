# marble iOS 18.7.11 当前问题清单

> 只记录已经发生且有证据的问题。每条给出现象、证据、已确认的根因（未确认则标注）和下一步。
> 日志来源以本文件末尾的“证据路径”为准。问题关闭时保留原条目，改为“已解决”并写明证据。
> 更新日期：2026-12-19 00:50 CST。当前 current 仍为 `native-metal-c759a86-fix2-mesa-v115-20261217`。

## 1. 关机后停在 XNU（不能正常关机）

**状态**：已复现，根因部分确认。

**现象**
- iOS 通过 `pymobiledevice3 diagnostics shutdown` 请求关机，`00:45:33` 下发。
- 约 5 s 后 Apple USB 断开（usbmux 不再列出 `00008020-9C4E7B1A2D3F5E61`）。
- 设备不再回到 iOS，而是出现 RootStage（`idProduct 0xd00d`，serial `marble`），并且 `fastboot devices` 可见。60 s 内 Apple USB 未返回。

**证据**
- 固件日志（`oem firmware-log` 读取，`cache/shutdown-probe/firmware-log-after-shutdown.bin`，UTF-16）最后几行：
  - `Resident panic:  initproc exited -- exit reason namespace 2 subcode 0xa description: none`
  - `DARWINBOOT: kernel returned; system disks retained`
  - `MarbleRTC: firmware UTC 1797612344 status Success`
- 因此 launchd（pid 1）在内核中退出，随后固件记录到内核返回，而不是断电。
- RootStage `getvar:returns` 为 `1`，`getvar:phase` 为 `firmware`。
- 关机前 `pre-shutdown-004514.txt`（live syslog）最后一行为 `00:45:34.531440`，之后 `pymobiledevice3` 报 `Connection was terminated abruptly`。
- 关机前电池：`ExternalConnected=true`、`IsCharging=true`、`Temperature=3200`、`CurrentCapacity=100`（`pre-battery.txt`）。关机前设备在充电。

**静态分析（22H384 XNU `11417.140.69`，`outputs/UniXNU_marble/ios18-port/power-v62-ios18/build/xnu`）**
- 关机路径：`host_reboot`（`osfmk/kern/machine.c:204`）→ `halt_all_cpus(FALSE)`（`osfmk/arm64/machine_routines.c:890`）→ `PEHaltRestart(kPEHaltCPU)`（`iokit/Kernel/IOPlatformExpert.cpp:1105`）→ `PEHaltRestartInternal`（`:985`）→ `IOPMrootDomain::handlePlatformHaltRestart`（`IOPMrootDomain.cpp:5810`）→ `gIOPlatform->haltRestart`（`IOPlatformExpert.cpp:339`）→ `PE_halt_restart`。
- 关机前有 30 s 超时计时器（`kShutdownTimeout`，`IOPlatformExpert.cpp:67`，可由 `halt-restart-timeout` 覆盖）。计时器在 ARM64 上直接 `panic("Halt/Restart Timed Out")`（`IOPlatformExpert.cpp:884`）。
- 日志中没有 `Halt/Restart Timed Out` 的 panic 文本，所以本次不是超时 panic。
- `initproc exited` 表示 launchd（pid 1）以 `exit reason`（namespace 2，subcode 0xa）退出。固件日志显示它出现在 `kernel returned` 之前，但两者之间是否为因果关系尚未证实。
- 仓库中 marble 平台没有设置 `PE_halt_restart`。`package/` 里没有 halt/restart 回调，关机最终落到固件设置的 `PE_halt_restart`（见 `package/RuntimeUsb.cpp:698` 的 `rebootBootloader`，它只做 SDAM 写入和 PSCI 复位）。

**已确认的事实**
- `initproc exited` 只在 `p == initproc` 时打印（`bsd/kern/kern_exit.c:1849-1853`）。这说明是 launchd（pid 1）在内核里退出，而不是关机序列里的正常结束。
- 固件在 launchd 退出后收到 `kernel returned`，随后回到 RootStage。
- 本次复现的 live syslog 在 `00:45:34` 之后中断，未捕获到 `kIOMessageSystemWillPowerOff`。因此不能证实关机请求是否进入了 `handlePlatformHaltRestart`。
- 在更早的 `p0dj2` 日志里（`/tmp/p0dj2_show.txt`）`kIOMessageSystemWillPowerOff` 出现 0 次，只出现过 `kIOMessageSystemWillSleep` / `WillPowerOn`。

**未确认（不能宣称已定位）**
- `PE_halt_restart(kPEHaltCPU)` 在 marble 上实际做了什么：是否调用了 PMIC 断电，还是只把控制权还给固件。
- `initproc exited` 为什么发生在关机序列中，与 launchd 的 shutdown 退出是否同一条路径。
- kernel mailbox（`kernel-mailbox-after-shutdown.bin`）只保存到 `UniXNU RootStage USB` 为止，后面是垃圾数据，没有留下内核侧的关机原因。

**2026-12-19 根因（已确认到调用链，修复待实施）**
- launchd（pid 1）在关机序列中收到 `SIGBUS`（`exit reason namespace 2`，subcode `0xa`；`0xa` = signal 10 = `SIGBUS`，`bsd/sys/signal.h:98`）。`bsd/kern/kern_exit.c:1849` 把 `p == initproc` 的退出转为 `panic_with_options(... initproc exited ...)`。
- 所有 panic 都经过 `osfmk/kern/debug.c` 的 `panic_trap_to_debugger()`。`patches/xnu-11417/arm64e.patch`（`XNU_ARM_DT_PLATFORM` 段）在这里调用 `native_resident_panic_return()`（`package/NativeResident.cpp:300`）。
- `native_resident_panic_return()` 在 `rootstage-runtime-usb != 3` 时调用 `native_resident_return()`（`NativeResident.cpp:330`），把控制权交回固件。固件 `DarwinBoot.c:1076` 打印 `kernel returned; system disks retained`，随后进入 `RootStage->WaitForHost` 并重新加载。
- 因此“关机”在 marble 上从未走到断电：关机请求最终以 initproc panic 的形式返回固件。
- 参照实现：`downloads/UniXNU-sheng-ref/package/BootReset.c` 的 `platform_halt_restart`：`kPEHaltCPU` → PSCI `SYSTEM_OFF`（`0x84000008`），`kPERestartCPU` → `SYSTEM_RESET`，并用 `PSCI_FEATURES` 先探测可用性。`BootPower.h` 规定通知阶段不得发出固件转换，只能在平台回调里、同步与驱动关闭之后发出。
- marble 当前仓库中没有 `SYSTEM_OFF`（`0x84000008`）调用，只有 `SYSTEM_RESET`（`package/NativeResident.cpp:273,283,289,326`；`package/RuntimeUsb.cpp:147,739`）。

**仍未证实（实施前必须补齐，否则修复可能打错地方）**
- 固件日志的 `subcode 0xa` 对应 `SIGBUS`，但 syslog 中未出现 launchd（pid 1）自身因 `SIGBUS` 退出的记录。`p0dj2`、`p0di4` 中 launchd 的 `exited due to SIG*` 条目只涉及子进程（`UARPUpdaterService*`、`gamed`、`AudioConverterService`）。因此 `SIGBUS` 的发送方与触发点未知。
- 本次 live syslog 在 `00:45:34` 截止，早于 launchd 关机清理，无法给出 launchd 退出瞬间的日志。
- 2026-12-19 01:03 复测（`cache/shutdown-probe/teardown-010347.txt`）：`syslog live` 在关机请求后约 1 s 即断开（仅 2 行，末行 `01:03:52`）。主机侧 syslog 无法覆盖 teardown，因此 launchd 的 `SIGBUS` 来源仍不可见。需要设备侧在关机路径里把日志落到固定位置（内核 `kernel.log` 或 RootStage mailbox），才能拿到退出瞬间的证据。
- 因此“shutdown → SIGBUS → initproc panic → 回固件”的链条中，第一段（谁给 launchd 发 `SIGBUS`）尚未证实。

**2026-12-19 01:15 纠正（改变修复方向）**
- XNU 关机顺序（`bsd/kern/kern_shutdown.c` `reboot_kernel`）：`sync` → `vfs_unmountall` → `host_reboot` → `halt_all_cpus` → `PEHaltRestart(kPEHaltCPU)`。`reboot()` 系统调用是唯一入口（`bsd/kern/kern_xxx.c:155`）。
- 固件捕获的失败发生在 `reboot_kernel` 内部（`initproc` 的 `SIGBUS` 退出 → `panic_with_options`），**早于** `halt_all_cpus`。因此仅在 `PE_halt_restart(kPEHaltCPU)` 里加 `SYSTEM_OFF` 不能修复当前观察到的失败，它只能处理已经走到 halt 的路径。
- `SIGBUS` 在 XNU 中由 `EXC_BAD_ACCESS` 且 code 不是 `KERN_INVALID_ADDRESS` 时产生（`bsd/uxkern/ux_exception.c:67-72`）。即 launchd 在关机清理时发生了一次内存访问故障。故障地址和指令未知。
- `halt_log_enter`（`kern_shutdown.c:234-273`，记录 `proc_shutdown` / `audit_shutdown` / `vfs_unmountall` 等阶段）已存在于内核，但 marble 没有把它接到固件可读的日志里。这正是需要的设备侧关机轨迹。
- 设备侧读取受限：iOS 运行时 RootStage USB 不可用（`pymobiledevice3` 的 host 侧日志在 teardown 时断开），`oem select:2` 只在固件阶段可用。

**2026-12-19 01:30 设备侧关机轨迹（代码完成，未链接）**
- 新增 `package/MarbleShutdownTrace.cpp`：固定 2 KB 缓冲，无分配、无锁，供 `native_marble_shutdown_mark()` 与 `native_marble_shutdown_report()` 使用。
- XNU 补丁 `patches/xnu-11417/shutdown-trace.patch`（已加入 `patches/xnu/series` 末尾，位于 `native-rtc.patch` 之后）：在 `reboot_kernel`（`bsd/kern/kern_shutdown.c`）记录 `howto`，在 process exit 通知、`proc_shutdown` 前后、`sync` 之后、`vfs_unmountall` 前后、`host_reboot` 前记录；在 `PEHaltRestartInternal`（`iokit/Kernel/IOPlatformExpert.cpp`）记录 `type`/`details`。仅插入标记，不改变行为。
- 读出路径：`package/MarbleRuntime18.cpp` 的 `native_root_block_capture_log` 把轨迹追加进 `ROOTLOG1`（`oem select:2` 可读）。iOS 18 镜像实际使用的是该函数，而不是 `NativeRootBlock.cpp`（后者仅 `build_root_block.py` 构建）。
- 验证：三个改动源文件用内核真实 compile record 编译通过（`kern_shutdown.c`、`IOPlatformExpert.cpp` 用 RELEASE 记录；`MarbleShutdownTrace.cpp`、`MarbleRuntime18.cpp` 用 DEVELOPMENT 记录）。补丁在完整 series 之后的 `build/tree/.cache/xnu-work` 上正向可应用。
- **未完成（阻塞）**：`build_ios18_arm64e.py kernel` 在 `prepare` 之后的 `release` 步骤中，对 `IOHIDFamily` 执行 `checkout()`。当前目录 `build/IOHIDFamily` 是非 git 的源码快照，且 pin 版本 `e31e90a2…` 在本地不存在，因此无法在不绕过 pin 的情况下完成链接。尚未得到链接后的 kernel，因此未做任何设备启动测试。
- **范围说明**：`scripts/build_ios18_arm64e.py` 的 diff 包含两处。我本轮只添加了 `MarbleShutdownTrace.cpp`。另一处把 `MarbleSensors.cpp`、`MarbleSlpi.cpp`、`MarbleSsc.c` 加入构建，来自此前未提交的传感器工作，本轮未改动、未回退。

**2026-12-19 01:50 调试 USB 测试镜像启动后设备失联（未解决，需用户确认设备状态）**
- 构建：`build_ios18_native_metal_kernel.py --output native-metal/kernel-shutdown-trace` 成功（`kernel_sha256 d8fb4d96…`，`native_sha256 f5327122…`，fileset 无未定义符号，含 `reboot_kernel howto`、`shutdown: proc_shutdown/sync/vfs_unmountall/host_reboot` 标记）。此前用 `build_ios18_arm64e.py kernel` 失败，原因是它不编译 `libMarbleBoot.a` 的相机/视频源（`_marble_camera_commit`、`_native_marble_video_start` 未定义）。该入口不是文档记录的入口，已弃用。
- 依赖：`IOHIDFamily` 与 `IOStorageFamily` 原为非 git 快照，已按 pin 获取为真实 git 检出（`e31e90a2…`、`1b96f8f0…`，与 `build_ios18_arm64e.py` 中的 pin 一致）。原快照保留为 `*-snapshot-nongit`。
- 镜像：`native-metal/p0-st/persistent/assets/marble_persistent_boot.img`（`281f5a8a…`），以 `p0-cam-bt` 的调试 USB 配置（`usb_owner=firmware`、`runtime_usb_mode=3`、7 CPU、`firmware_usb_affinity=256`）打包。
- **更正（2026-12-19 02:00）**：此前写“只替换内核”不准确。逐项对比 `persistent-boot.json` 发现 `p0-st` 相对对照 `p0-cam-bt` 还有以下差异：`kernel_sha256`、`native_sha256`（预期）；`gpu_addon_sha256`、`haptics_runtime`、`wifi_runtime`（运行时版本不同）；boot_args 多出 `cpu_boot_timeout_secs=30`、`marble-camera=1`、`marble-sensors=2`、`marble-slpi=4`、`sheng-disable-jobs=com.apple.CommCenter,com.apple.lskdd,com.apple.fairplayd.H2`。因此失败原因不能归于内核，需二分定位。
- 对照实验：`p0-cam-bt`（同 USB 配置，未改）真机启动后 RootStage 约 16 s 上线（`RootStage2`，phase `kernel`）；`p0-st` 两次启动后 RootStage 与 Apple USB 均未枚举。
- 链接符号核对：`_reboot_kernel`、`_PEHaltRestartInternal` 在对照内核与新内核中均为 `s`（局部符号），链接可见性一致，不是失败原因。
- 操作：`fastboot boot` 成功（`Booting OKAY`，未写分区），但之后约 2 分钟内 RootStage（`0xd00d`）与 Apple USB（`0x05ac`）均未枚举，`fastboot devices` 为空，宿主机 USB 日志 6 分钟内无设备事件。
- 结论：未知状态，不是已确认的内核挂死。可能原因包括新内核早期挂起、USB 固件路径未起来、或设备掉电。尚未能从设备读取日志。需要用户确认设备的物理状态（是否亮屏/有响应、是否需要长按电源或按音量键进入 fastboot）后再继续。

**2026-12-19 02:20 调试 USB 静态分析（已排除三项假设，未定位根因）**
- 排除 1：地址冲突。传感器线程映射的 SMEM `0x80900000`（2 MiB，`no-map`）、IPCC `0xed18000`（0x1000）、AOSS 互斥量 `0x1f43000`（位于 `tcsr_mutex_block` `0x1f40000`+`0x20000` 内）与 DT（`firmware/inputs/marble_live.dts` 第 101、11001、11635 行）一致，且与 RootStage 邮箱 `0xB7000000` 不重叠。
- 排除 2：启动顺序冲突。`MarbleRootDisk.cpp` 顺序为 `marble_runtime18_start()`（472）→ `native_resident_usb_control(table)`（558，发布 `Ready=1`）→ `marble_ufs_start()`。传感器线程由 `MarbleHid18.cpp:92-93` 在 HID 初始化时启动，晚于 USB 握手发布。
- 排除 3：握手守卫差异。`native_resident_usb_control`（`NativeResident.cpp:218`）只在 `rootstage-runtime-usb==3` 且 `table->Version==ROOT_STAGE_VERSION` 时执行，两份镜像都满足。
- 仍未解决：两份失败镜像的 RootStage 不可达是动态现象，需设备日志才能区分。
- 发现的真实风险（待修）：`MarbleHid18.cpp:76-82` 在 `marble-sensors` 置位时直接创建并启动 3 个 motion 设备，没有硬件存在性检查；失败只打印日志，但 `native_hid_motion_allocate` 的返回值未做空指针以外的保护。

**2026-12-19 02:35 快门渲染静态分析（根因定位到 NativeMetal 加载器）**
- `ShutterLiquid.metallib` 存在于 22H384 系统镜像：`/System/Library/PrivateFrameworks/CameraUI.framework/ShutterLiquid.metallib`（23,856 B，挂载于 `/Volumes/CrystalUpdate22H384.N841OS`）。文件并非缺失。
- 文件格式为 **thin Mach-O**（magic `cffaedfe`，`LC_SEGMENT_64` 含 `__AIR_DATA` 与 `__TEXT`），真正的 AIR 库 `MTLB` 位于文件偏移 **10640**（版本 2.8，目标 OS 18.7，与 22H384 一致）。
- NativeMetal 加载路径：`newLibraryWithURL:`（`objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm:40823`）→ `_newLibraryFromMetallibNSData:`（40694）→ `nm_v2_extract_air_mtlb_data`（40642）。该函数只识别 **FAT**（`0xcafebabe`）容器；thin Mach-O 落入 `return [NSData dataWithBytes:bytes length:len]`，把整个 23,856 B Mach-O 交给 `nm_air_metallib_list_functions`（期望 offset 0 处是裸 `MTLB`），解析失败后返回 `nil`。
- 这与 CameraUI 日志 `Couldn't load pre-compiled metal library file: ShutterLiquid.metallib` 完全对应。`nil` 来自库加载，不是 `MTLBinaryArchive`。
- 仓库中无 thin Mach-O metallib 的处理或测试（已 grep `cffaedfe`/`0xfeedfacf`/`MH_MAGIC_64` 均无结果）。
- 修复方向：在 `nm_v2_extract_air_mtlb_data` 增加 thin Mach-O 分支，遍历 load commands 定位含 `MTLB` 魔数的段偏移（或直接扫描 `MTLB` 头并校验版本），返回该切片；并补充单元测试。`MTLBinaryArchive` 占位桩（`newBinaryArchiveWithDescriptor:` 返回 nil）与本问题独立，需单独处理。

**2026-12-19 02:26 debug USB 重启链路静态分析与对照测试**
- 宿主机测试全部通过（`scripts/test_root_usb_reboot.py`、`test_root_usb_watchdog.py`、`test_root_usb_reconnect.py`、`test_runtime_usb_takeover.py`、`test_runtime_usb_reconnect.py`），说明 RootStage 重启与看门狗的状态机逻辑本身正确。
- 固件侧看门狗分支（`ios18/sources/DarwinBoot/DarwinBootPkg/Driver/Resident.c`）：`DarwinResidentRun` 若在 EFI 配置表中找到 RootStage 服务则**不**武装 VM 看门狗（`mWatchdogArmed=FALSE`），否则以 bark/bite 32000 ms 武装（`ArmVmWatchdog`，第 138–152 行）。该分支决定 kernel 启动时是否带有 32 s 咬合计时器。
- 内核侧：`MarbleBootWatchdog.cpp` 的 `watchdogWorker` 每 1 s 调用 `0x86000007` 喂狗（第 136 行）；但它由 `STARTUP(THREAD_CALL…)` 晚启动，存在启动早期窗口。
- 对照实测（`p0-cam-bt`，从 fastboot 启动）：RootStage 17 s 上线（`RootStage2`，phase `kernel`）；`getvar:watchdog` = `0x0 : 0x80000001 : 0x0`，即 status 0、控制位 bit0 置位（已武装）、pet 计数 0；`kernel-ready=pending`，`usb-session=2`。探测结束后设备约 130 s 内回到 fastboot。
- 未完成：未能在同一会话内采样第二次 pet 计数，因此“内核是否持续喂狗”仍未确认。这是下一步的唯一需要的动态证据。
- 结论（待验证）：RootStage 的 USB 在 kernel 阶段断开、设备回到 fastboot 的现象，与武装中的 32 s 看门狗在内核未及时喂狗时咬合一致。需用 `getvar:watchdog` 的 pet 计数随时间变化来确认。

**2026-12-19 02:45 RootStage 回归定位与修复（源码已改，待内核重建与真机验证）**
- 对照基线：`git log` 中最近一次验证通过的 persistent USB 版本为 `5b93fc181`（2026-12-17，`feat(marble): persistent iOS 18.7.11 USB boot…`）。`package/MarblePkg/RootUsb.c`、`RuntimeUsb.cpp`、`MarbleBootWatchdog.cpp`、`Bootstrap.c`、`MarbleKernelUsb.inc` 与该版本逐字节一致，固件侧没有回归。
- 回归位置：`package/NativeResident.cpp` 的 `native_resident_usb_needs_poll()`。
  - 验证版本：`return !usbDoorbell` 的对应函数 `native_resident_usb_has_doorbell()` 为 `return usbDoorbell`，调用方 `MarbleCpuSleep.c` 使用 `needs_mailbox_timer = !native_resident_usb_has_doorbell()`。
  - 工作区（回归）：`return usb_host && !usbDoorbell`。`usb_host` 只在 `native_resident_usb_control()`（第 224 行）中赋值，而该函数在 `MarbleRootDisk.cpp:558` 才调用。因此从内核启动到 RootStage 邮箱挂接之前，`usb_host` 为空，策略返回 false，关掉遗留邮箱定时器，内核可能在挂接窗口内睡过固件的 RootStage 命令。
- 修复：`native_resident_usb_needs_poll()` 改为 `return !usbDoorbell`，与验证版本的语义一致（函数名保留，比旧名更准确）。`scripts/test_apple_usb_cable.py` 的第一条断言同步改为挂接前返回 true，原断言本身就编码了回归行为。
- 验证：
  - 宿主测试全部通过：`test_root_usb_reboot.py`、`test_root_usb_watchdog.py`、`test_root_usb_reconnect.py`、`test_runtime_usb_takeover.py`、`test_runtime_usb_reconnect.py`、`test_apple_usb_cable.py`。
  - `NativeResident.cpp` 用内核 DEVELOPMENT 编译记录加 `-I package -I package/MarblePkg/Include` 编译通过。注意：`Protocol/RootStage.h` 位于 `package/Protocol/`，不加该路径会失败，这不是代码问题。
- 未完成：尚未重建内核、未上真机。需在设备回到 fastboot 后，用修复后的内核打包并验证 RootStage 在 kernel 阶段保持在线。

**2026-12-19 02:40 回退到 8 核官方 USB 基线（待上机验证）**
- 决定：debug USB（firmware 持有、7 核）暂停，回退到 8 核官方 Apple USB 状态（`--usb-owner kernel`）。
- 回退基线：`native-metal/p0-dj`（`marble_persistent_boot.img` `787f2f4c…`，`kernel-update.sparse 5faba67a…`，内核 `1752b92e…`）。该镜像此前已上机验证能进入 iOS。核对参数：`usb_owner=kernel`、`runtime_usb_mode=1`、`rootstage-runtime-usb=1`、`marble-native-services=1`、`cpus=8`、`smp=1`。
- 源码：`package/NativeResident.cpp` 的 `native_resident_usb_needs_poll()` 与 `scripts/test_apple_usb_cable.py` 的修改属于 firmware 持有路径，8 核官方路径（`--usb-owner kernel`）不经过该函数，本次保留不回退，避免影响已验证的代码。
- 注意：`p0-dj` 仍带有 `marble-camera=1`、`marble-sensors=2`、`marble-slpi=4` 调试参数。作为回退基线保持原样，是否移除需用户确认。
- 修复版 `p0-rf`（`kernel 7fdbd254…`）未上机验证，不作为回退基线。

**2026-12-19 02:42 8 核官方 USB 真机验证通过（p0-dj 回退基线）**
- 启动：`fastboot boot p0-dj/persistent/assets/marble_persistent_boot.img`（`787f2f4c…`，未写分区）。
- 结果：启动后 36 s usbmux 枚举到 `iPhone16,2`，iOS `18.7.11`（`22H384`），UDID `00008020-9C4E7B1A2D3F5E61`；`lockdown info` 正常返回。
- 稳定性：40 s 采样内 usbmux 与 IORegistry 中 `iPhone` 持续在线，无断开。
- 系统状态：SpringBoard、backboardd、launchd 运行中；截图 `/tmp/official-usb-home.png` 为正常主屏（图标齐全、状态栏充电图标，非全黑）。
- 结论：8 核官方 Apple USB 路径（`--usb-owner kernel`）正常。debug USB（firmware 持有）暂停，不影响该结论。
- 注意：本次验证镜像仍带 `marble-camera=1`、`marble-sensors=2`、`marble-slpi=4`，未验证这些参数对官方 USB 的影响，需单独确认。

**2026-12-19 03:00 静态推进：温控（TSENS）数据层完成，内核端待真机**
- 成熟参考：`downloads/UniXNU-sheng-ref`（SM8550，三个 TSENS v2 控制器）的 `ThermalProbe.h` 与 `tests/thermal_host.c`。上游 UniXNU 源码树与其他机型仓库（nuwa、whyred、sm7475-common）中没有 TSENS 驱动，仅 sheng 有。
- 复用：sheng 的 tsens-v2 状态字解码（温度 bits 11:0、有效位 21、阈值位 16–20、SROT 版本/控制字、分组取最热）经核对与 marble 的 `tsens-v2` DT 布局一致，已抽取为 `package/Thermal/MarbleThermalTable.h` 的纯算术部分。
- 不复用：sheng 的 SM8550 TM/SROT 地址（0x0c27x000）与分组表。marble 的地址来自 `firmware/inputs/marble_live.dts`：tsens0 TM `0xc263000`、SROT `0xc222000`；tsens1 TM `0xc265000`、SROT `0xc223000`。
- marble 传感器映射：32 个 `thermal-sensors` 引用全部对应真实区名（tsens0 = `0x5d` 16 个，tsens1 = `0x6b` 16 个），已写入表。
- trip 点（DTS 实测）：CPU 簇区 passive 124000/124000/115000/110000 m°C，无轮询延迟，走 TSENS uplow 中断；`gpuss-0` 为唯一轮询区（10 ms）。**整个 DTS 没有 `critical` 类型 trip**，硬件关机点是 TSENS critical 中断（tsens0 `0x1fc`、tsens1 `0x1fd`），不是区温度。
- 更正：此前一版把 115000 当作 critical 常量，是误读，已删除。
- 验证：`package/Thermal/tests/thermal_table_host.c` 用 `cc -std=c11 -Wall -Wextra -Werror` 编译通过并运行通过（状态算术、32 个区名、分组、trip 常量）。
- 未完成：内核端 `ThermalProbe`（读取寄存器、注册 IOLog、接 uplow/critical 中断）尚未实现，需要真机验证寄存器读数。

**2026-12-19 03:20 静态推进：传感器逐项结论（ALS / 接近 / 运动 / 指纹）**
- 更正：此前写“DTS 无指纹硬件”是错误的。搜索正则漏掉了节点。marble DTS 实际有 `fingerprint_fpc`（`fpc,fpc1020`，行 32152）、`fingerprint_goodix`（`goodix,fingerprint`，行 32165）、`xiaomi-fingerprint`（行 32173）。两颗候选共用 GPIO 复位 `0x3c/0x29`、中断 `0x3c/0x28`，且 `status = "ok"` 都成立，说明同一台设备只装一颗，但内核无法从 DT 判断是哪颗，必须靠真机读芯片 ID 探测。
- **环境光（ALS）**：消费端完整（`MarbleDisplayFeatures.h` 的 `marble_display_sample_state` 与亮度映射，有测试通过）。断点两处：(1) `MarbleDisplay.cpp:341` 把 `ambient_sensor` 硬编码为 0，使自动亮度与 True Tone 关闭；这是诚实结果，不改为 1，否则会在没有样本时谎报可用。(2) 生产端缺失：没有任何代码产生 `MarbleAmbientLightSample`。SLPI 侧 `ambient_light` 只有 survey 查询（`MarbleSlpi.cpp:267`），事件未解析。**阻塞**：ALS 事件数据格式（float32 或整数、单位）在仓库和成熟参考中都没有协议依据，无法静态确定解码。
- **接近（proximity）**：仅有 survey 名（`MarbleSlpi.cpp:267`），无消费端、无生产端。**阻塞**：同 ALS，数据格式无依据。
- **运动（加速度 / 陀螺 / 磁力）**：加速度计有完整路径（SUID 发现、`configure`、事件解析、`marble_sensors_feed`，`MarbleSlpi.cpp:331`）。陀螺仪与磁力计只有 survey 名，没有端口常量（`kPortAccel = 0x4002` 是 SLPI 服务表分配的）。**阻塞**：陀螺/磁力端口号必须来自 SLPI 服务表，仓库中没有，不能编造。
- **通用阻塞（关键）**：8 类 SUID 查询全部 `n=0`（见 `verification-index` 历史记录），所以 ALS、接近、陀螺、磁力的事件处理即使写好也不会被触发。这是动态问题，静态无法确认修复。
- **指纹**：成熟参考（sheng、ios26-legacy、ck、nuwa、upstream）中没有 fpc1020 或 goodix 指纹驱动（唯一命中是 porting.toml 的文字）。**阻塞**：驱动协议与芯片身份都需要真机，静态无法完成。
- 结论：传感器静态可完成的仅是“接口与状态机”，数据通路（SUID 返回、事件格式、端口表）全部依赖动态验证或协议来源。已如实记录，不写不可验证的解码。

**2026-12-19 03:35 静态推进：发热 / 卡顿（成本定位与排除项）**
- **已确认的静态成本**：GPU 管线没有 binary archive 缓存。上游 `NMV2BinaryArchive`（`objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm:22443`）的全部方法是占位桩，每次返回 `MTLBinaryArchive is unsupported`。`newRenderPipelineStateWithDescriptor:`（第 43319 行）因此每次都从头编译，无法复用。这是启动卡顿与界面切换时 CPU 开销的直接来源。它是成本，不是已证实的发热主因。
- **为什么不能直接把桩改成成功**：上游 `Contract 7` 明确禁止伪造空 archive。真正的修复需要一个真实缓存：序列化已编译的 IR3/AIR 字节，持久化到 Data 分区，命中时读回，未命中照常编译。该实现涉及 GPU 持久化状态，写错会留下不一致的缓存并导致渲染错误，必须真机验证，静态不写。
- **排除的热源（代码结构可证）**：
  - 触摸（`MarbleTouch.cpp:406–431`）：`touchInterruptDriven` 为真时只在 IRQ 后读数据，`IOSleep(1)` 仅在中断未装上时执行。降级条件（`armInterrupt()` 是否成功）需真机确认。
  - 显示扫描（`MarbleScanout.cpp:297–354`）：`IOSleep(1)` 都位于有界等待中（50 ms 或 25 ms 上限），只在刷新未完成时执行，不是空闲持续轮询。
  - 触摸与扫描的 `IOSleep` 与显示刷新同步，空闲时不持续唤醒。
- **待验证的热源**：空闲时的周期唤醒频率（历史记录中 CPU3/CPU4 每秒约 460–490 次定时器中断，见 `verification-index` 2026-12-18 01:10）。频率需要唤醒计数或功耗数据，静态无法给出。已在前序记录中指向 `IOSleep` 与 RTC/ADSP 轮询，本轮未新增证据。
- **未做的静态修复及原因**：binary archive 真实缓存（需真机，见上）；空闲唤醒频率的削减（需先用计数数据确定哪一路贡献最大，否则是猜测）。

**2026-12-19 03:50 静态推进：卡顿与显示**
- **已核对（无静态缺陷）**：显示刷新切换 `MarbleDisplay.cpp:350–360`：`displayRefreshHz = requestedHz ? 60 : 0`，60 是面板启动默认值；只有 `native_marble_panel_set_refresh()` 成功才发布 120。失败路径有 `IOLog`（请求值、发布值、状态码），不是静默。是否真能切到 120 需真机确认。
- **已确认的卡顿机制（修复需真机数据）**：`MarbleScanout.cpp` 的 `panelControl()`（第 378–394 行）在持有 `scanoutLock` 期间调用 `flip()`。超时：面板刷新切换 1 s（第 386 行），其他面板操作 500 ms，`flip()` 默认 100 ms（第 344 行）。普通翻页（`scanoutFlip`，第 447 行）也要等同一把锁，因此一次慢的面板切换会让界面卡顿最长 1 s。
- **为什么不改超时值**：超时缩短会把真正慢的切换误判为失败；把面板操作移出锁需要重新证明与翻页的互斥。两者都改变显示正确性，缺少真机耗时数据时不能静态决定。已记录为“需测量后再定”。
- **显示 ALS 状态（前序）**：`ambient_sensor` 硬编码 0 是诚实的保守值，见传感器节。

**2026-12-19 04:10 快门 metallib 加载修复（NativeMetal 源码，静态验证通过，待真机）**
- 根因（前序已定位）：`ShutterLiquid.metallib` 为 thin Mach-O（`cffaedfe`），AIR 库 `MTLB` 在偏移 10640；`nm_v2_extract_air_mtlb_data` 只处理 FAT，thin Mach-O 整体交给 `parse_mtlb`，因要求 MTLB 位于偏移 0 而失败，`newLibraryWithURL:` 返回 nil。
- 修复位置：NativeMetal 仓库。**注意**：`FOX/work/upstream/NativeMetal` 工作区有他人未提交改动（`NativeAdrenoMetalV2.mm` 的 YCbCr 渲染目标 shadow，`rust/.../lib.rs`），修复不直接写入该脏工作区，而是在干净 worktree（基于 `78bc9b7`）中完成，产出独立补丁 `/tmp/nm-thin-macho-metallib.patch`（144 行，含 2 个文件）。该补丁已确认可干净应用到 `78bc9b7`。
- 修复规则：在 FAT 分支之后，若前 4 字节为 `cffaedfe`，扫描 `MTLB` 魔数，以版本（1–4 / minor≤32 / OS major≥10）校验，取头部 `declared_size` 字节（精确长度，不取剩余全部）。
- 验证（全部为真实执行，非打印）：
  1. `NativeAdrenoMetalV2.mm` 用 iPhoneOS 27.3 SDK 语法检查（`-fsyntax-only`，`-DNM_V2_HOST_TEST=1`，包含 `schema/include` 与 `cpp/air-to-nir/include`）：0 error。13 个 warning 全部位于修改范围之外（`MTLBufferSparseTier` 的 iOS 26 可用性，既有代码）。
  2. 新增回归测试 `cpp/air-to-nir/tests/test_thin_macho_mtlb.cpp`：合成 thin Mach-O（MTLB 位于 `__TEXT` 中段，偏移 8928），以合成 MTLB 夹具（合法 bitcode：`kBcSiblingV1/V2`）构造，断言切片长度精确、`parse_mtlb` 解析 2 个函数。**通过**。
  3. 变异测试：(a) 取剩余全部字节 → 断言失败（rc 134）；(b) 去掉 thin 分支（原 bug）→ 断言失败（rc 134）。测试确实能区分正确与错误实现。
  4. **真实文件**：`CameraUI.framework/ShutterLiquid.metallib`（23856 字节）按同一规则切片，MTLB 在 10640，切片 13212 字节，版本 2.8，OS 18.7，`parse_mtlb` 成功，列出 `ShutterLiquidVertex`（stage 0）与 `ShutterLiquidFragment`（stage 1）。两个名字与 CameraUI 字符串表中的名字一致。
- **未证明（不能宣称快门已修好）**：(a) 设备上 CameraUI 是否真的使用该库完成 `CAMLiquidShutterRenderer` 初始化；(b) `MTLBinaryArchive` 占位桩仍然存在，若 CameraUI 同时依赖 archive，崩溃可能换个位置出现；(c) 需要真机验证崩溃栈是否消失。
- 测试覆盖缺口（已记录）：仓库原有 AIR 测试（`test_air_cache`、`test_corpus_parse` 等）只覆盖 FAT 与裸 MTLB，没有 thin Mach-O 用例；本次新增的是第一个。
- 脏工作区处理：未覆盖、未回退 NativeMetal 中他人的未提交改动。

**2026-12-19 04:25 MTLBinaryArchive 占位桩：已反汇编确认，不是快门崩溃原因（纠正前序假设）**
- 调用点（CameraUI 反汇编，`cache/dsc22H384/.../CameraUI`，`otool -tV`）：`00000001e5bc37ac` 处 `bl _objc_msgSend$newBinaryArchiveWithDescriptor:error:`。
- 返回值处理：`cbnz x22, 0x1e5bc3818`——非零（成功）直接继续；为零（nil，失败）只进入日志分支（构造 `com.apple.camera`/`Camera` 日志对象，输出 `Couldn't load pre-compiled metal library file: ShutterLiquid.metallib`），随后仍执行 `0x1e5bc3814` 之后的代码，**不 abort、不 panic、不返回错误**。
- 结论：CameraUI 把 `MTLBinaryArchive` 视为可选缓存，失败容忍。占位桩返回 nil 不会直接导致快门崩溃。前序“archive 可能是崩溃第二原因”的假设不成立，已纠正。
- 占位桩的真实影响：每次启动、每个 PSO 都从头编译（见发热/卡顿节），即性能成本，不是正确性或崩溃问题。
- 同时确认：CameraUI 字符串表中没有 `addRenderPipelineFunctionsWithDescriptor` 或 `serializeToURL`，即它只创建 archive 描述符、不向其添加函数或序列化，因此只有 `newBinaryArchiveWithDescriptor` 这一个调用点需要兼容。
- 因此，本问题的优先级：快门崩溃以 metallib 加载修复为主（已完成静态部分）；archive 真实缓存是性能项，单独立项，需真机验证。

**2026-12-19 04:40 静态推进：官网对照（显示生命周期 / boot args）**
- 官网对照来源：`downloads` 之外的 `FOX/work/upstream/UniXNU/docs`（UniXNU 官网源），本轮读取 `porting/display.md`、`xnu/boot-arguments.md`。
- **display.md 规则 “Check swap completion and IOSurface lifetime”**：marble 主显示路径是固件保留邮箱（`MarbleScanout.cpp` 第 3 行注释），不是官网描述的 `NativeGOPWire`/`NGPSwap`/`NGPComplete`（GOP 路径，位于 `ios18/sources/GopFramebuffer`）。两套协议不能混用，因此对应的检查是：超时路径必须有确定的完成/错误状态，且不能让固件继续读取已被调用方视为失败的 slot。
- **已确认的生命周期风险**（`package/MarbleScanout.cpp`）：
  - `flip()`（第 344–358 行）超时返回 `kIOReturnTimeout`，但不撤销已写入邮箱的 `slot` 与 `requested`；固件可能仍读取该 slot。
  - `native_gop_scanout_present()`（第 409–423 行）在 `scanoutFlip` 失败时置 `failed=true`，之后所有呈现返回 `kIOReturnNotReady`。
  - `failed` 唯一的清除路径是 `native_gop_scanout_restore()`（第 443–449 行），它用 `0xffffffff` 发起一次 `scanoutFlip`。该恢复本身受同一超时影响，因此固件若持续不响应，系统无法自愈。
  - 结论：机制存在，但没有超时后的重试、降级或 slot 撤销。严重程度需真机数据（固件是否真的会卡住），静态不能下结论。
- **refresh_hz 策略与官网一致**：`display.md` 写明 “The reference requests 120 Hz with `vsync=120`”，我们 `sheng-vsync=120` 一致，`displayRefreshHz` 先报 60 后切换的逻辑符合官网描述。
- **boot-arguments.md 格式规则**：参数须匹配 `[A-Za-z0-9_.-]+(=[A-Za-z0-9_.,-]+)?`，整行 ≤1000 字节，DarwinBoot 缓冲 1024 字节。实测 `p0-dj` 967 字节、`p0-cam-bt` 816、`p0-rf` 830，全部合规，但 `p0-dj` 余量仅 33 字节。
- **参数读取核对（全树搜索，排除厂商与文档目录）**：49 个参数中，10 个以上确认有读取点（`offline-legacy-*` 在 `NativeLegacyDisplay.cpp`，`armcpu-*` 在 `ArmCpu`，`no-lc` 在 launch-constraints 补丁，`sheng-gpu-ttbr` 在 `NativeAdreno.patch`，`cpu_boot_timeout_secs` 在 XNU `processor.c`）。**确认死参数 1 个：`sheng-fb-bgra`**（XNU 树与 marble 树均无读取点）。可安全删除，但删除会改变镜像，需随下次打包上机验证，本轮不改。
- **文档缺口**：官网 `boot-arguments.md` 明确要求板级参数记入设备页面。marble 有 43 个参数不在官网表内（大多为 `marble-*`、`sheng-*` 与 `rootstage-*` 板级参数），需补到 marble 的设备文档。本轮标记，未逐一补写。
- 之前前序的“offline-legacy-pm 无读取点”判断是搜索范围不全导致的错误，已更正为有读取点（`ios18/sources/GopFramebuffer/NativeLegacyDisplay.cpp`）。

**2026-12-19 04:55 静态推进：官网 power.md 第 5 节（频率与功耗）对照，发热根因分析**
- 官网依据：`porting/power.md` 第 5 节（SM8550 governors）与 “Fence waits” 规则：等待者应睡到 fence 中断，上限 1 ms（`gpu-pause-us`），**而不是轮询**。CPU 调频每 16 ms 采样，域跟随最忙 CPU，带 1.25 余量，4 个安静窗口后降档。
- **marble 显示翻页等待（`package/MarbleScanout.cpp:344–358`）**：`flip()` 用 `IOSleep(1)` 轮询 `mailbox->completed`，循环上限 100 ms（默认）或 500 ms / 1 s（面板操作）。这与官网 “睡到中断” 的写法不一致。
- **不能直接按官网修复的原因（协议限制）**：`package/MarbleScanoutWire.h` 中的邮箱结构体没有中断字段、信号位或中断号定义；`completed` 只能轮询读取。`MarbleScanout.cpp` 中也没有 `assert_wait`、`thread_block` 或中断注册。因此官网的“睡到中断”在当前固件协议下没有可挂接的中断源。
- **对发热的意义**：翻页期间 `IOSleep(1)` 每毫秒唤醒一次。若界面持续翻页，这是一个持续的唤醒源。它的功耗贡献需要唤醒计数或功耗测量，静态无法定量。这是与前序“空闲唤醒频率”同一类待测项，且具体代码位置已确定。
- **可静态做的缓解方向（未改代码，需真机验证）**：(1) 在 `flip()` 中先做一段较长的初始等待（例如按上一次翻页耗时估计），再进入 1 ms 轮询，减少无效唤醒；(2) 若固件协议后续增加完成中断，改为睡眠等待。两者都改变显示时序，缺少真机耗时数据不能静态决定参数。
- 与 `power.md` 第 5 节对照，我们尚未实现的官网功能：CPU/GPU 调频 governor（GPU governor 在 `GpuPowerProbe.cpp`，marble 树中无对应实现）、触摸 boost（`cpufreq-boost-ms`）、帧驱动的 CPU 下限。这些是发热的正式控制手段，缺失意味着 marble 目前没有任何动态功耗控制，热量只能由固件与硬件保护兜底。
- 温控数据层（TSENS，本轮已完成）是 governor 的输入，但在没有 governor 消费它之前，不会改变任何频率。这是发热问题的核心缺口：**有传感器读数、没有策略**。

**2026-12-19 08:45 真机实现：温控探测（内核 + 上机，进行中）**
- 实现：`package/MarbleThermal.cpp`（新增）。映射两个 TSENS 的 TM 与 SROT 窗口（`0x200`，DT reg `0x1ff`，不越界到 `0xc221000` MPM2 计数器），使用 `kIOMapInhibitCache`（寄存器必须不缓存，与 `MarbleAdsp.cpp` 的 `mapWindow` 一致），只读，不写控制寄存器。读取 SROT 版本与控制字，逐传感器读取 TM 状态字（最多 3 次，取第一个有效读数），结果发布到平台节点属性 `marble-thermal`（`zones` 为 2×16 的毫摄氏度数组，`valid`、`enabled` 计数）。boot arg `marble-thermal=1` 开启。
- 接入：`scripts/build_ios18_arm64e.py` 源文件列表；`package/MarbleHid18.cpp` 在 `native_marble_sensors_start()` 之前调用 `native_marble_thermal_start()`。
- 编译与符号：用内核 DEVELOPMENT 编译记录编译，0 错误、0 自身警告；`MarbleHid18.o` 对 `_native_marble_thermal_start` 为未定义引用，`MarbleThermal.o` 导出该符号，可配对。
- 链接：完整 native-metal 流水线，`kernel-thermal2`，`kernel_sha256 306ddf70…`，无未定义符号。内核含 `marble-thermal` 属性名与 `MarbleThermal: tsens0` 日志字符串。
- 打包：`native-metal/p0-th2`，与 `p0-dj` 基线逐项对比，boot args 只新增 `marble-thermal=1`（984 字节，仍 ≤1000）。其余输入与 `p0-dj` 一致（8 核、`usb kernel`）。
- 纠正（本轮发现的设计缺口）：第一版探测只写 IOLog 与 RootStage 全局变量，iOS 运行时无法读到结果，所以第一次上机没有可用证据。已改为发布到 IORegistry 属性 `marble-thermal`，iOS 下可用 `pymobiledevice3 diagnostics ioregistry` 读取。
- 纠正（日志查询方法）：`syslog collect` 归档对 `log show` 的时间过滤不可用（报告 “partial or missing metadata”，窗口内只有 4 行），3.5 GB 文本导出也未覆盖本次启动。因此不能用日志归档判断温控是否运行，改用 IORegistry 属性。前序中“温控 0 次”的结论是导出未覆盖本次启动所致，已撤回。
- 上机状态：`p0-th2` 尚未启动。设备当前在 iOS（usbmux 可见）。八核官方模式下从 iOS 返回 fastboot 没有已验证的软件途径（`DEBUG.md` 规定用实体按键；RootStage 不在线）。等待用户把设备放入 fastboot 后，执行 `fastboot boot p0-th2`，再读取 `marble-thermal` 属性并与电池温度（`diagnostics battery single`，本轮读数 30.3°C）对照。

**2026-12-19 08:58 切换调试 USB：已打包，等待设备进入 fastboot**
- 当前设备：iOS 18.7.11（22H384），8 核官方 Apple USB（usbmux 可见）。
- 调试 USB 基线（已验证）：`p0-cam-bt`，`usb firmware`、`rootstage-runtime-usb=3`、`marble-native-services=0`、7 核，内核 `05a65a85…`，启动后 RootStage 约 17 s 上线（phase `kernel`）。
- 调试 USB 候选（温控内核，纯 USB 对照）：`native-metal/p0-th-usb-clean`，`usb firmware`、模式 3、7 核、CPU 列表与对照一致，内核 `306ddf70…`，boot args 与 `p0-cam-bt` 相比仅差打包器默认值 `marble-camera=1`、`marble-slpi=3`，**未加入** `marble-thermal`。目的：隔离“USB 切换”与“温控内核”两个变量。
- 另有 `native-metal/p0-th-usb`（同内核，但 boot args 加入温控与 SLPI/传感器参数）。它与 `p0-st` 失败时的参数集相近，作为第二步使用，不是首个验证对象。
- 纠正：之前“完整 boot args 与 `p0-cam-bt` 只差温控开关”的判断对 `p0-th-usb` 不成立，它多出 `cpu_boot_timeout_secs`、`marble-camera`、`marble-sensors`、`marble-slpi`、`marble-thermal` 与 `sheng-disable-jobs`。
- 操作步骤（设备进入 fastboot 后）：(1) `fastboot boot p0-th-usb-clean`；(2) 轮询 RootStage `getvar:version`（上线即成功）；(3) 若成功，再 `fastboot boot p0-th-usb`，验证温控与传感器参数对 RootStage 的影响。
- 上机状态：尚未启动任何调试 USB 镜像。设备在 iOS，回到 fastboot 需用户实体按键。

**2026-12-19 09:03 调试 USB 纯对照 `p0-th-usb-clean` 上机结果（部分通过，设备随后离线）**
- 启动：`fastboot boot native-metal/p0-th-usb-clean`（`fastboot` 报 `Finished`）。
- 结果一（通过）：启动后 5 秒 RootStage 上线，`RootStage2`，phase `kernel`；在同一会话内读取：`kernel-ready=pending`，features 完整（含 `firmware-reboot`、`firmware-log`），看门狗 `0x0:0x80000001:0x0`（已武装，pet=0），`usb-session=2`，`returns=0`。与对照 `p0-cam-bt` 一致。**结论：调试 USB 切换（firmware 持有、7 核）在温控内核上可以工作。**
- 结果二（未通过）：会话结束后设备约 50 秒回到 fastboot（第一次），但第二次启动后，我在 kernel 阶段结束时又做了一次失败的连接（`RuntimeError: Marble RootStage USB is unavailable`），随后设备**离线超过 3 分钟**：无 fastboot、无 iPhone、无 RootStage，宿主机 USB 只剩集线器。
- 未判定原因。可能性：(a) 看门狗在 kernel 阶段未被喂导致静默挂起（pet 计数仍未采到，无法确认）；(b) 失败连接在 RootStage 握手中途造成的状态混乱；(c) 设备掉电。**不能用“等待”解释**：此前回 fastboot 约 50 秒，本次超过 3 分钟仍无响应。
- 方法缺陷（已修正）：多次独立连接会在 kernel 阶段留下不一致状态；看门狗 pet 采样必须在同一会话内完成。新增 `/tmp/rs_session.py`（单会话读取）与 `/tmp/rs_watchdog.py`（单会话多次采样）。
- 上机状态：设备离线，需要用户按实体按键重新进入 fastboot 后再做单会话采样。

**2026-12-19 09:06 `p0-th-usb-clean` 三次启动对照（上线不稳定，需先排查）**
- 时间线（同一镜像 `p0-th-usb-clean`，`fastboot boot` 相同）：
  - 第 1 次（08:57）：启动后 5 s RootStage 上线（`RootStage2`，phase `kernel`）。随后会话结束，约 50 s 回到 fastboot。
  - 第 2 次（08:59）：启动后会话成功，单会话读取 `getvar:version/phase/features/watchdog` 正常。随后我做了一次失败的重连，设备离线超过 3 分钟；约 09:04 回到 fastboot（用户按键）。
  - 第 3 次（09:04）：启动后约 25 s 单次连接失败（`Marble RootStage USB is unavailable`），设备随即离线（09:05 起无 fastboot、无 iPhone、无 RootStage）。
- 观察：第 1、2 次 RootStage 在 5 s 内上线；第 3 次在 25 s 仍未上线。说明 kernel 阶段的 RootStage 上线不稳定，**不是**“上线后断开”那么简单。
- 排除：USB 切换本身（已两次成功读出 `firmware` 持有 + 模式 3 的 RootStage 状态）；温控内核的符号与编译（已验证）。
- 未排除：(a) 启动阶段偶发的 DWC3/RootStage 握手失败；(b) 看门狗在 kernel 阶段未喂导致静默挂起（pet 计数仍未在同一会话内采到）；(c) 失败连接后的状态残留。
- 方法约束（本轮执行）：每次只做一次连接；连接失败不重试，只做只读的 USB 检查。这样避免制造新的离线状态。
- 下一步前提：需要在同一会话里拿到 pet 计数随时间的变化，这是判断 (b) 的唯一直接证据。但第 3 次说明启动并不总能进入可采样状态，因此下一步先判断 `p0-cam-bt`（已验证的对照）在相同时间线下是否同样不稳定，避免把镜像问题误判为温控内核问题。

**2026-12-19 09:20 静态分析：`p0-th-usb-clean` 不是纯 USB 对照（前序结论需修正）**
- 方法：逐文件 SHA-256 对比两份持久镜像产物，并对比 `persistent-boot.json` 与运行时 `report.json`。
- 结果：8 个产物中 7 个不同（仅 `BootShim.bin` 相同）：`KernelSeed.bin`、`firmware.bin`、`kernel.macho`、`merged.gpuaddon`、`root_manifest.bin`、`volume.img`、`marble_persistent_boot.img`。
- 根因（静态确认）：`p0-th-usb-clean` 相对 `p0-cam-bt` 同时改了四类输入，USB 只是其中之一：
  1. **内核**：`05a65a85…` → `306ddf70…`（温控版，预期差异）。
  2. **WiFi 运行时**：`wifi` → `wifi-p0cc`。唯一内容差异是 `xpc/launchd.plist` 中 `com.apple.iconservices.iconservicesagent` 的 `EnvironmentVariables`（空 → `CI_ENABLE_METAL_GPU=0`、`FORCE_SOFTWARE_RENDERER=0`）。该守护进程 `RunAtLoad: False`，不随启动运行，已排除为 RootStage 失败原因。
  3. **触觉运行时**：`hal` → `hal-p0cf`，仅 `MarbleHaptics` 二进制不同（其余 504 个文件相同）。
  4. **基线元数据**：`p0-cam-bt` 记录 `baseline_candidate=p0-cam-bt-baseline`，`p0-th-usb-clean` 为 `None`（打包命令与基线的关联未留痕）。
- 结论：此前把 `p0-th-usb-clean` 称为“纯 USB 对照”不成立。它同时引入了 WiFi、触觉的运行时版本差异，以及温控内核。USB 切换的结论（两次成功读出 `firmware` 持有的 RootStage 状态）仍然有效，但**不能据此排除运行时差异**，因为三次启动的失败/成功也可能来自这些差异。
- 修正后的对照设计（待执行，本轮不上机）：以 `p0-cam-bt` 为唯一基线，只替换 `kernel.macho`（温控内核），其余产物（`wifi`、`hal`、`bluetooth`、`merged.gpuaddon` 的来源路径）全部沿用 `p0-cam-bt` 的输入，并记录 `baseline_candidate`。只有这样，单次失败才能归因于内核。
- 另一个必须先修的点：`merged.gpuaddon` 与 `firmware.bin` 也随运行时输入变化，需确认替换内核不会改变它们（以哈希对比验证）。

**修复方向（待实施）**
1. 在 initproc 退出前的关机序列中区分“正常关机”与“崩溃 panic”：关机路径应使 `native_resident_panic_return()` 不回到固件，而是调用 PSCI `SYSTEM_OFF`。
2. 按 sheng 设计安装平台 `PE_halt_restart`：`kPEHaltCPU` 发 `SYSTEM_OFF`，并用 `PSCI_FEATURES(0x84000008)` 探测；不可用时保持当前行为，不引入新的未验证断电。
3. 保留真实 panic 的 RootStage 捕获路径不变。

**下一步**
1. 在 `package/` 中加入关机探针：在 `PEHaltRestartInternal` 的 kPEHaltCPU 路径写入 IMEM/SDAM 标记并记录，关机后固件读回。
2. 确认 `halt-restart-timeout` 与 `kShutdownTimeout` 的实际值，并抓取 `initproc` 退出前 30 s 的 launchd 日志。
3. 复现时分别记录“正常关机”“关机时插电/不插电”两种情况，排除充电状态的影响。

## 2. 相机 Camera.app 启动即崩溃（CameraUI 快门渲染器）

**状态**：已定位到 Metal 桩返回错误，尚未确认 CameraUI 的具体调用点，修复未开始。

**现象**
- `developer dvt launch com.apple.camera` 后，Camera 在 `AVCaptureSession` 配置完成后退出，异常为 `NSInvalidArgumentException: attempt to insert nil object`。
- 崩溃位置：`CAMLiquidShutterRenderer initWithDevice:commandQueue:pixelFormat:` 调用 `[NSArray arrayWithObjects:count:]` 时收到 nil。

**证据**
- 日志：`nmv2-err #0: driver error -5: MTLBinaryArchive is unsupported`、`Couldn't load pre-compiled metal library file: ShutterLiquid.metallib`（`handoff §16.2`）。
- 崩溃报告 `/tmp/Camera-2026-12-18-075810.ips`。

**根因（已确认到库层面，CameraUI 调用点待确认）**
- NativeMetal 上游 `objc/NativeAdrenoMetalV2/NativeAdrenoMetalV2.mm:45063` 的 `newBinaryArchiveWithDescriptor:error:` 有意返回 `nil` 并写入 `MTLBinaryArchive is unsupported`（注释 `Contract 7 honesty: do not return a fake empty binary archive`）。这是上游设计，不是 bug，不能改成返回假 archive。
- CameraUI 二进制（`cache/dsc22H384/.../CameraUI.framework/CameraUI`）同时引用 `newBinaryArchiveWithDescriptor:error:`、`newDefaultLibraryWithBundle:error:`、`newRenderPipelineStateWithDescriptor:error:` 与字符串 `Couldn't load pre-compiled metal library file: ShutterLiquid.metallib`。`ShutterLiquid.metallib` 不在 dsc 缓存中，应在 CameraUI 资源包内。
- 因此问题是：CameraUI 在拿到 `nil` archive/库后没有回退到运行时编译，而是把 nil 放进 `arrayWithObjects:count:`。修复方向是 CameraUI 侧的回退（或为 `ShutterLiquid` 提供可用库），而不是让 NativeMetal 伪造 archive。
- `NativeAdrenoMetalV2.mm` 中 `NMV2BinaryArchive` 的 `addComputePipelineFunctionsWithDescriptor:`、`addRenderPipelineFunctionsWithDescriptor:`、`addFunctionWithDescriptor:library:error:`、`serializeToURL:error:` 为 0x48 字节桩，返回错误串 `MTLBinaryArchive is unsupported`（来自 `records/...` 与 `handoff §16.4`）。
- 崩溃栈显示 nil 出现在 `CAMLiquidShutterRenderer` 构造期，但具体是哪一次 `newLibraryWithURL:` / `newBinaryArchiveWithDescriptor:` 返回 nil，尚未反汇编确认。

**下一步**：在 CameraUI 中确认 `CAMLiquidShutterRenderer` 的 `newLibraryWithURL:` 与 `newBinaryArchiveWithDescriptor:` 调用点；在 NativeMetal 中为 `MTLBinaryArchive` 提供可用实现，或让 CameraUI 在无预编译库时回退到运行时编译。

## 3. 其他已记录但未关闭的问题

| 编号 | 问题 | 现象/证据 | 状态 |
| --- | --- | --- | --- |
| 3.1 | 相机数据通路已通，但 Camera.app 无法加入后置内置设备 | 已通过 source-info 伪装解决（`p0-dj`）；后续崩溃见第 2 节 | 部分解决 |
| 3.2 | 内部传感器未启动 | SSC 服务 400 可达，但 8 类 SUID 查询 `n=0`，`sensorspd` 未起（`handoff §4.2`） | 未解决 |
| 3.3 | 真实相机硬件未移植 | 只有 H6ISP 合成测试图，没有 OV64B40/S5K3P9SP04/IMX355/GC02M1 驱动（`handoff §4.3`） | 未解决 |
| 3.4 | 基带（modem）未启动 | 备份已在 `backup-baseband-2026-12-18/`，modem 分区不写入 iOS 移植 | 未开始 |
| 3.5 | 发热/卡顿 | `MTLBinaryArchive unsupported`、`precompiled Apple pipeline library unsupported (-5)`、WebKit `prepare_submit_ibs rc=-2`（`handoff §4.5`） | 未解决 |
| 3.6 | CoreAnalytics 定时器噪声 | 日志中 `CoreAnalyticsHub::handleNagTimerExpiry` 每秒约 1 次，`messageClients of 6 available events`（p0-dj2 约 5 万条） | 待分析 |
| 3.7 | `lskdd` 反复启动退出 | `MarbleUI: lskdd[*] exit namespace=0 code=ff595c00`，每秒数次（p0-dj2 约数千次），`lskdd` 被 Sandbox `apply-protobox` 拦截 | 待分析 |
| 3.8 | `launchd` 反复退出 | `MarbleUI: launchd[*] exit namespace=... pc=...dd...`（p0-dj2 约 8,000 次，与第 1 节的 `initproc exited` 是否同源未确认） | 待分析 |
| 3.9 | `cameracaptured` 反复退出 | `MarbleUI: cameracaptured[*] exit ...`（p0-dj2 约 224 次） | 待分析 |
| 3.10 | `heard` 卡在 BT 关机检查 | `-[AXHeardController shutdownIfPossible]: BT not yet ready, delaying shutdown check`，每秒一条，持续数分钟 | 待分析 |
| 3.11 | APFS 拒绝 class open | `apfs_is_valid_class: rejecting class open ... not content protected`（约 600 条） | 待分析 |
| 3.12 | HFI 命令失败 | `MarbleGPU: HFI command=... status=... error=...`（约 775 条） | 待分析 |
| 3.13 | RTC 启动时间异常 | 日志时间戳显示 `1972-09-13`（p0-dj2 固件 UTC 与设备时间不一致） | 待分析 |
| 3.14 | 蓝牙/Wi-Fi | 按用户要求本轮不处理 | 冻结 |

## 4. 证据路径

- 关机复现（本轮）：`cache/shutdown-probe/`（`pre-shutdown-004514.txt` live syslog、`pre-battery.txt`、`firmware-log-after-shutdown.bin`、`kernel-mailbox-after-shutdown.bin`）
- p0-dj 日志：`/tmp/p0dj_show.txt`、`/tmp/p0dj2_show.txt`
- 固件日志解码方法：`firmware-log` 是 UTF-16LE 文本，用 `oem firmware-log` + `read_back()` 读取（`scripts/root_control.py`）


## 5. 2026-12-19 09:15–09:40 温控真机结果（p0-th2）与 p0-th3 诊断修复候选

**p0-th2 真机启动（8 核官方 Apple USB + `marble-thermal=1`）**
- `fastboot boot native-metal/p0-th2/persistent/assets/marble_persistent_boot.img`（OKAY；未写分区），约 30 s 后 usbmux 枚举 `iPhone16,2` / 18.7.11 22H384；系统在线稳定，电池温度 `diagnostics battery single` = 32.6 °C（3260）。

**结果：`marble-thermal` 属性未出现在 IORegistry（探针未发布）**
- 查询证据（均为设备侧 diagnostics relay 返回）：`--ioclass ArmDTPlatform` 返回属性仅有 `IOClass/IOMatchCategory/IOMatchedAtBoot/IONameMatch/IONameMatched/IOPlatformMaxBusDelay/IOProbeScore/IOProviderClass/KernelConfigTable/Platform Memory Ranges`，**无 `marble-thermal`**；`--ioclass IOPlatformExpertDevice` 同样无；`--plane IOService` 全树（171 KB）grep `thermal/tsens` 0 命中；`--plane IODeviceTree` 全树（10 KB）0 命中。
- 说明 ioregistry 协议本身能返回属性（同接口 `--ioclass IOPMPowerSource` 正常返回 Temperature 等），所以是探针未写入成功。
- 可能原因（本机无法从内核日志确认，syslog 归档不含本次启动内核行，live syslog 只有用户态）：
  1. `MarbleThermal.cpp` 的 `mapRegisters()` 用 `IOMemoryDescriptor::withAddressRange(..., kIODirectionInOut | kIOMemoryMapperNone)` + `map(kIOMapAnywhere | kIOMapInhibitCache)`，与已验证可用的 `MarbleAdsp.cpp` 的 `IODeviceMemory::withRange(base,size)->map(kIOMapAnywhere|cache)` 写法不同，可能 map 返回 null 走了 `mapping failed` 早退；
  2. 或 `PE_parse_boot_argn("marble-thermal", &mode, 4)` 未命中（其余同名带连字符参数工作正常，可能性较低）。
- 无论哪种，原实现早退时**不发布任何属性**，宿主无从判断失败阶段（这是设计缺陷，须修）。

**p0-th3 修复（源码 + 内核 + 打包已完成，待上机）**
- 源码 `package/MarbleThermal.cpp`：
  - `mapRegisters()` 改为 `IODeviceMemory::withRange(address, pageRoundUp(size))->map(kIOMapAnywhere | kIOMapInhibitCache)`（与 MarbleAdsp `mapWindow` 一致）；四个窗口基址均 4KB 对齐，按页取整不越界到 0xc221000（MPM2 计数器）。
  - 不再静默早退：`publishZones()` 无论 map 成功与否都写入 `marble-thermal` 字典，字段含 `zones`(2×16 毫摄氏度，无读数为 -1)、`valid`、`enabled`、`mode`、`mapped`、`failed`、`rounds`、`version0/1`、`control0/1`；宿主即可据此判断断在 boot-arg 还是 map。
  - 用内核 DEVELOPMENT compile record + `-Werror` 编译通过（0 warning/0 error）。
- 内核：`kernel-thermal3`（`kernel_sha256 960775f1…`, `native_sha256 580b70ee…`），无未解析符号。
- 打包：`native-metal/p0-th3`（`--root pack-roots/p0th3-root --baseline pack-roots/p0th3-baseline --usb-owner kernel --skip-setup` + 与 p0-th2 相同的 runtime 继承与 kernel-arg）：`boot_args` token 集合与 p0-th2 完全相同（984 字节，仅 token 次序不同）；`kernel.macho.adt`、`kernel.macho.trustcache`、`kernel.macho.gpuaddon`（`ab796520…`）、`UniXNU.efi`、`DarwinBoot.efi` 与 p0-th2 **逐字节一致**（单变量对照成立）。产物：`kernel.macho 960775f1…`、`KernelSeed.bin 205c74c8…`、`root_manifest.bin 1ee3ac7c…`、`volume.img 53ee434b…`、`marble_persistent_boot.img 63a33840…`、`firmware.bin 11634d49…`。
- 上机状态：**未启动**。设备当前停在 p0-th2 的 iOS（usbmux 在线），从 iOS 回 fastboot 需要用户实体按键；设备进入 fastboot 后执行
  `fastboot -s b8b252c5 boot native-metal/p0-th3/persistent/assets/marble_persistent_boot.img`，再查 `pymobiledevice3 diagnostics ioregistry --ioclass ArmDTPlatform | grep marble-thermal`（同时比对 `diagnostics battery single` 温度）。
- 记录：`records/persistent-ios18-20261219-p0-th3-candidate.json`；`docs/verification-index.md` 2026-12-19 09:45 节。


## 6. 2026-12-19 09:36–09:58 p0-th3 真机结果与 p0-th4 诊断加固候选

**p0-th3 真机（`fastboot boot`，boot.img sha `63a33840…`，kernel `960775f1…`）**
- 09:36:16 `fastboot boot` OKAY；约 50 s 后（09:37:09）usbmux 枚举 `iPhone16,2` / 22H384，系统在线。
- **`marble-thermal` 仍不存在**：`--ioclass ArmDTPlatform`（仅 10 个平台属性）、`--ioclass IOPlatformExpertDevice`、`--name device-tree`、`--name ArmDTPlatform`，以及 `--plane IOService` 全树（176 KB）grep `marble|thermal|tsens|temp` 均无温控属性/节点（仅有 MarbleWatchdog/WifiDiagnostics/RootDisk/CameraLog 等旧节点）。
- 对照验证查询机制正常：`--ioclass NativeLegacyDisplay` 能返回 `marble-display-features`/`marble-ambient-light-state`/`marble-color-pipeline` 等 `marble-*` 属性 → 自定义属性与嵌套 dict 序列化没问题；`--ioclass ArmDTPlatform` 的返回里 `Platform Memory Ranges`/`KernelConfigTable` 也是运行期属性 → 平台节点属性可读。结论：p0-th3 的 publish 确实没有落到平台节点上。
- 静态核对内核二进制：`kernel-thermal4` 前身 `kernel-thermal3/kernel.macho` 含 `MarbleThermal: register window mapping failed`/`no platform node`/`version0`/`control0`，`native_marble_thermal_start` 符号 fffffff008607f90，`native_marble_hid_start` 在 0xfffffff0085dd438 有 BL 调用它；函数体内确实调用 `PE_parse_boot_argn`、`IODeviceMemory::withRange`、`publishZones`（含 `IOService::getPlatform`、`OSDictionary::withCapacity`、`OSNumber::withNumber`）。说明“新内核没带代码/没调用”可基本排除；剩下候选是 publish 所在的平台节点写属性没生效或属性被注册表序列化忽略。
- 取证限制：当前 boot 的内核 IOLog 未进入设备持久化 log archive（archive 最新只到旧 boot 的 `MarbleHID: Goodix digitizer started`）；`syslog live` 只能收到连接之后的 kernel NOTICE（能看到 MarbleGPU/MarbleDisplay/MarbleWatchdog 行，但看不到启动时 IOLog）。设备时钟仍在旧日期（live 02:38 Dec 19）。

**p0-th4（诊断加固，已编译打包，未上机）**
- `package/MarbleThermal.cpp::publishZones()` 在保留 `platform->setProperty("marble-thermal", dict)` 的基础上增加：
  1. `platform->setProperty("marble-thermal-magic", OSNumber 0x54484d4c)` 标量属性（区分“探针没跑”与“dict 没序列化”）。
  2. 新建专用 `IOService` 节点 `MarbleThermal`（attach 平台专家 + `registerService(kIOServiceSynchronous)`），节点上挂 `marble-thermal` 字典（与 NativeLegacyDisplay 的发布路径一致，宿主可用 `--name MarbleThermal` 读取属性）。
- 编译：以基础树 ios-obj DEVELOPMENT record 单文件 `-Werror` 通过（rc=0）；`scripts/build_ios18_native_metal_kernel.py --output $NM/kernel-thermal4` rc=0（1m43s）：`kernel_sha256 6d8bb94d950613a5c961e5c387592e5cd3b81d754d30a3f5b7787ca893361730`，`native_sha256 0b44a819a4c817068672811bd3b2117432966fd4af868809682027c3cd7116d0`。
- 打包 `$NM/p0-th4/persistent/assets/`（同 p0-th3 参数，`--baseline pack-roots/p0th4-baseline`；与 p0-th3 相比仅 kernel/KernelSeed/root_manifest/volume/firmware/boot.img/storage_images.json 变化，adt/trustcache/gpuaddon/efi 逐字节一致，boot_args 984 B 完全相同）：`kernel.macho 6d8bb94d…`、`KernelSeed 89e6374f…`、`root_manifest b777431e…`、`volume.img cb218e2b…`、`marble_persistent_boot.img 61321fc8f4e6eea2a5cb94f4c871125b18d493d84f50924f4d5e38ecf699b3fa`、`firmware.bin 3e9a1bde…`。
- 注意：尝试 `build_ios18_arm64e.py kernel` 全量重建在 `prepare-xnu-source.py` 下载阶段超时失败（6 min，无副作用；共享基础树未被改坏），正确轻量路径是 `build_ios18_native_metal_kernel.py`（其内部会 `build_board` 重编全部设备源含 MarbleThermal.cpp）。`kernel-thermal4` 的 `marble-boot/MarbleThermal.o` 已由 build_board 重新编译。
- 上机命令：设备回 fastboot 后 `fastboot -s b8b252c5 boot $NM/p0-th4/persistent/assets/marble_persistent_boot.img`；然后查 `diagnostics ioregistry --name MarbleThermal`、`--ioclass ArmDTPlatform`（找 `marble-thermal` 与 `marble-thermal-magic`）与 `--plane IOService`（找 `MarbleThermal` 节点），并用 `diagnostics battery single` 对照温度。
