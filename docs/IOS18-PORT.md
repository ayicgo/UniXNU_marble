# iOS 18.7.11（22H384）marble 移植现状

> 当前交付线：**原生 firmware resident USB 持久化项目** + 官方 NativeMetal `upstream/main 9ab2d5a` 合入 + 两项官方 AIR 优化启用（`native-metal-c759a86-fix2-mesa-v115-20261217`）。
> **候选（已上机验证：部分通过，current 仍为 fix2）**：`outputs/UniXNU_marble/ios18-port/native-metal/p0-all/` 已安装到 `boot_b` 并完成真机验证（2026-12-17 16:05 CST）：屏幕/16 GiB/P0-1 通过，P0-2 已消除 540/543 `newRenderPSO` 错误但 `cameracaptured` 仍因下一处 `color attachment texture is GPU read-only` 错误崩溃循环，锁屏约 6.3–6.5 s 休眠仍在（主屏空闲 >25 s，最终约 64.4 s 才休眠）。因未完全通过，未提升 current；设备当前运行 p0-all。详见 `records/persistent-ios18-20261217-native-metal-p0-all.json` 与 `records/persistent-ios18-20261217-native-metal-p0-all-candidate.json`。
> **最新静态候选（未上机；current 仍为 fix2）**：`outputs/UniXNU_marble/ios18-port/native-metal/p0-all-ro/`（2026-12-17 17:28 CST 构建）：针对 `color attachment texture is GPU read-only` 将全部 540/543 两平面 IOSurface 路由到可写 RGBA8/RGB10A2 shadow（提交前上传、retire 后回写 YCbCr），并在 fast/directRoot/slice 三处禁止 540/543 严格 RO 导入；增加仅失败时输出的 `RO-ATT` 诊断行。静态构建、FFI 42 项测试、schema 校验与 621 文件打包完成，尚未应用到设备；2026-12-17 18:15 CST 静态复核未发现新的阻塞性缺陷（三处 `wantRo` 调用点均已排除 540/543，视图继承 NO，`_ycbcrTarget` 上传/回写路径核对通过；预存缺口 `getBytes:` 对 `convMode!=0` 提前返回已记入 residual_risks），主机检查（FFI 42、schema、PAC、24 例 YCbCr 往返）重跑通过、候选产物哈希核对一致；详见 `records/persistent-ios18-20261217-native-metal-p0-all-ro-candidate.json`。
> **阶段 0 基线已固定（2026-12-17 14:40 CST）**：fix2 快照位于 `outputs/UniXNU_marble/ios18-port/native-metal/baselines/fix2-20261217/`，清单 `records/baselines/fix2-baseline-20261217.json`，校验器 `records/baselines/verify_fix2_baseline.py`，本地标签 `marble-fix2-baseline-20261217`（UniXNU_marble `a2771cfb3`、NativeMetal `78bc9b7`）；p0-all 上机验证后 current 仍为 fix2，未提升。
> 旧的临时 fastboot 基线、旧 `persistent-20261217` 与 fix1 基线数值已归档到 `records/archive/`，不再作为 current。
> 当前产物路径、字节数与 SHA-256 只认 [`docs/build-manifest.json`](build-manifest.json) 与 [`docs/verification-index.md`](verification-index.md)；最新 current 机读记录见 `records/persistent-ios18-20261217-native-metal-fix2.json`，最新候选真机记录见 `records/persistent-ios18-20261217-native-metal-p0-all.json`；设备安装副本见 `outputs/UniXNU_marble/ios18-port/native-metal/upstream-merge-c759a86-fix2-mesa-v115/persistent/install-backup/installation.json`（current fix2）与 `outputs/UniXNU_marble/ios18-port/native-metal/p0-all/persistent/install-backup/installation.json`（设备当前 boot_b p0-all），Mesa 兼容补丁见 `records/persistent-ios18-20261217-native-metal-fix2-mesa.patch`。

## 当前状态（2026-12-17）

| 项目 | 状态 | 证据 |
|---|---|---|
| 设备/SoC/内存 | marble / SM7475-AB V53 / 16 GiB | `_mem_size=0x400000000` |
| 系统 | iOS 18.7.11 22H384；UI 身份 iPhone15 Pro Max（1602） | 设置 → 关于（`records/persistent-ios18-20261217-native-metal-fix2-about.png`） |
| 启动方式 | 持久化：`boot_b` 写持久化镜像，`unixnu` 存 KernelSeed/root_manifest；`boot_a` 未改 | fastboot + recovery ADB 安装记录 |
| 内核 | XNU 11417.140.69 / Darwin 24.6.0，`d59a8b39…` | `upstream-merge-c759a86-fix2-mesa-v115/persistent/assets/kernel.macho` |
| 持久化镜像 | 48,439,296 B，`40f8830a…` | `upstream-merge-c759a86-fix2-mesa-v115/persistent/assets/marble_persistent_boot.img` |
| UFS 系统窗口 | KernelSeed 位于 unixnu offset `11828985856`，`eb421eb6…`；root_manifest `58f50244…` | `install-backup/installation.json` 的 `kernel_window_sha256=eb421eb6…` |
| iOS Data | 128 GiB logical（137,438,953,472 B），UUID `931BD214-5A94-47D4-828F-9B782A272D55` | About 显示 Capacity 137 GB / Available 136.17 GB |
| Android 保留 | A 分区保留；userdata 保留 90.4 GB（22,072,311 blocks） | `storage_images.json` / `storage_plan.json` |
| 显示 | MarbleDisplay：transfers 1511 / ret 1511 / rej 0 / val 5；锁屏、主屏、设置、关于均正常 | `records/persistent-ios18-20261217-native-metal-fix2-home.png` |
| 原生 Metal | 官方 `9ab2d5a` 合入 + FOX SP_CS_BASE 修复 `78bc9b7`；addons publish marker 生效；`MarbleMetal` 挂载 `files=621 written=1 reused=620 mount=5/0`；`opens=94 calls=6950`；已启用 `nir_load/store_global_ir3` 与 `ir3_sched_set_tight_sy_cap` | 内核日志 + `_native_adreno_metal_diag` |
| 16 GiB 内存 | `_mem_size=16 GiB`；`_max_mem=_max_mem_actual=14,763,933,696 B`（约 13.75 GiB usable）；page 4 KiB | RootStage retained kernel 符号 + DarwinBoot 屏幕 `Kernel RAM: 0x400000000 bytes` |
| 相机捕获 | current fix2：`cameracaptured` 每约 7–10 秒退出一次（`code=0x100`），`newRenderPSO` 不支持 `MTLPixelFormat 540`；p0-all 候选实测已消除 540/543 `newRenderPSO`，但仍因 `color attachment texture is GPU read-only` 约每 5.5 秒退出；p0-all-ro 静态候选已改为 540/543 全走可写 shadow 并排除 540/543 严格 RO 导入，待上机验证 | [p0-all 真机记录](records/persistent-ios18-20261217-native-metal-p0-all.json) + p0-all-ro 候选记录 + 见下方“已知问题” |

## 启动参数与布局

- 最终 `boot_args` 不含旧项目的 `log-ui-policy=1`，保留 `marble-display-flip=1`、`sheng-vsync-fixed=1`、`msgbuf=1048576` 以及 UFS/GPU/UI 所需参数（完整字符串见 `docs/build-manifest.json`）。
- 当前 active slot 为 `b`；`boot_a` 未改；`unixnu` 容量 150,325,932,032 B；Data offset `12885929984`。
- fix2 安装：`install_ios18_ufs.py update --serial b8b252c5`，`boot_image_sha256=40f8830a…`、`kernel_window_sha256=eb421eb6…`、`boot_slot=b`、`slot_marked_successful=true`；`boot_b` 配置沿用同一套清洁启动参数。
- p0-all 候选安装（2026-12-17 15:37 CST）：`install_ios18_ufs.py update --serial b8b252c5`，`boot_image_sha256=15cc4a37…`、`kernel_sha256=d59a8b39…`、`kernel_window_sha256=eb421eb6…`、`root_manifest_sha256=58f50244…`、`boot_slot=b`、`slot_marked_successful=true`、`rtc_calibration=000…000`；设备当前运行 p0-all，current 仍为 fix2。
- 历史修复：`RootUsb.c` UEFI 镜像 64B `dc cvac` cache flush；`RootUsbCore.S` 4 KiB 对齐；`GunyahWatchdog.h` PSCI X3=0；`prepare_ios18_wallpaper.py` 补齐 wallpaper/event-timing addon；`build_ios18_native_metal.py` 强制生成 `addons/NativeAdrenoMetal.publish`。

## 当前已知问题

1. **`cameracaptured` 崩溃循环（p0-all 仅完成 540/543 阶段；p0-all-ro 已静态修复 RO 下一错误，待上机）**：fix2 日志每约 7–10 秒退出（`code=0x100`），致命项 `newRenderPSO -> nil (unsupported color[0] mtlFmt=540 ...)`。p0-all 候选真机验证（2026-12-17 16:05 CST）：完整 msgbuf（10.73–1633.28 s）中 `newRenderPSO`/`unsupported color` 均 0 行，540/543 错误已消除；但 `cameracaptured` 仍 `namespace=0 code=0x100` 崩溃循环 292 次（首 38.31 s、末 1630.24 s，中位间隔 5.59 s），`metal_rows` 下一处错误为 `cameracaptur#1: driver error -1: color attachment texture is GPU read-only`，对应 `NativeAdrenoMetalV2.mm` 颜色附件 RO 校验（`tex->_gpuReadOnly || tex->_isImmutableGpuRo`，约 27432 行）。静态复核确认：`bindYCbCrRenderTarget` 仅在非严格只读 usage 时启用可写 shadow，严格只读 usage（`ShaderRead` / `ShaderRead|PixelFormatView`）的 540/543 走 `bindYCbCrCodes` 直接 TPL1 采样路径并标记 `_gpuReadOnly=YES`，随后被 `cameracaptured` 的 colorCube 管线作为颜色附件绑定时拒绝；Apple `MTLTexture.h` 明确 usage 只是驱动优化提示，且上游 NativeMetal `9ab2d5a`/各 fork 与此前检查均无现成补丁（UniXNU 设备记录仅在 asteroids 等用 `disable-jobs=com.apple.cameracaptured` 规避）。**p0-all-ro 修复**：新增 `nm_v2_is_rgb420_2p_mtl_format`，所有 540/543 两平面 IOSurface 无论 usage 全部走 RGBA8/RGB10A2 可写 shadow（上传 YCbCr→RGB，retire 后写回两平面 YCbCr），移除 540/543 的 `bindYCbCrCodes` 严格 RO 直连路径；fast/directRoot/slice 三处 `wantRo` 排除 540/543；颜色附件 RO 失败分支新增仅失败时输出 `RO-ATT fmt=... use=0x... WxH 4cc=... sh=... par=... imm=...`。静态验证通过（PAC audit PASS、`cargo test -p native-metal-v2-ffi --lib` 42 passed、schema PASS、621 文件打包、boot_args 与 p0-all 一致）；**尚未上机验证，current 仍为 fix2**。其余 `metal_rows` 为非致命 `MTLBinaryArchive`/`precompiled Apple pipeline library unsupported`（-5）。证据见 `records/persistent-ios18-20261217-native-metal-p0-all-klog.raw.gz`、`...-evidence.json` 与 `records/persistent-ios18-20261217-native-metal-p0-all-ro-candidate.json`。
2. **`MercuryPosterExtension` 唤醒时崩溃循环（p0-all 候选真机通过，current fix2 仍存在）**：fix2 启动日志 5 次 `MercuryPosterExtension[...] exit namespace=2 code=b`（pc 约 `1053–105b` 区段，ASLR），伴随 `Sandbox: MercuryPosterExtension deny(1) iokit-open-user-client AGXDeviceUserClient` 后重新拉起；静态根因是 Rust PAC 脚本误改写函数内跳转表 `br x13` 导致 `x16` 被 trampoline 覆盖。p0-all 已替换为官方 `c5e4924` 分支目标审计脚本；真机完整日志（10.73–1633.28 s）中退出 0 行（`MercuryPosterExtension` 进程 pid 283 存活 state 2），启动期仍有 10 行 AGXDeviceUserClient sandbox deny 但未导致退出；P0-1 通过，待 p0-all 提升后成为 current 结论。
3. **锁屏约 6 秒自动熄屏（p0-all 复核：仅锁屏态复现；Auto-Lock=1 minute，仍待定论）**：p0-all 未改电源代码；清洁计时测试两次锁屏无交互 `powerstate 1→0` 分别为 6.271 s（1442.64→1448.91）与 6.479 s（1449.87→1456.34）；解锁主屏空闲探测 25.47 s 无 `powerstate 0`，最终解锁主屏空闲约 64.4 s（1458.57→1523.01）才休眠。2026-12-17 18:05–18:10 CST 设备 UI 实测：Settings → Display & Brightness → **Auto-Lock = 1 minute**（`records/persistent-ios18-20261217-native-metal-p0-all-settings-autolock.png`），与主屏约 64.4 s 休眠一致；Settings 列表只有 `Passcode`、无 `Face ID & Passcode`（`...-settings-passcode-list.png`）。`MarbleCpuSleep.c` 无 6 秒定时器，`MarbleIdlePolicy` 仅在 `sheng-disable-jobs` 含 `com.apple.CommCenter` 时安装 idle hooks（当前启动参数不含）。约 6 秒休眠只出现在未解锁锁屏态，不是 Auto-Lock 造成，倾向 iPhone16,2 身份下的锁屏 idle 策略，尚不能判定为缺陷或修复通过。
4. **未验证外设**：Wi-Fi、蓝牙、音频、触觉、视频、相机等尚未逐项验证。
5. **官方 NativeMetal 同步与两项 AIR 优化**：官方 `upstream/main 9ab2d5a`（PR #74/#75）已于 `c759a86` 合入；FOX A725 特有的 FD725 `SP_CS_BASE` startup-shader patch 保留在 `78bc9b7`（`prepare_submit_ib_segments_with_manifest` 校验）。fix2 通过本地 Mesa 兼容补丁 `records/persistent-ios18-20261217-native-metal-fix2-mesa.patch` 恢复 `nir_intrinsic_load/store_global_ir3`、补 `ir3_nir_cap_icache_loop_unroll` 与 `ir3_sched_set_tight_sy_cap`，并以 `NM_AIR_MESA_HAS_IR3_GLOBAL_INTRINSICS=1` / `NM_AIR_MESA_HAS_TIGHT_SY_CAP=1` 重编 NativeMetal；官方定制 Mesa fork 尚未公开，当前 hook 为按接口/调用语义实现的本地版本。剩余优化：对照官方后续提交；若可获取官方 Mesa pin 则替换本地实现并重跑 AIR→NIR 回归；清理 `RUSTFLAGS=-D warnings` 基线警告；补齐 `cffdump` 与主机 Metal shader 编译器后跑全部官方主机测试；`MercuryPosterExtension` 已由 p0-all 消除，`cameracaptured` 已由 p0-all-ro 静态修复 `color attachment texture is GPU read-only` 但待上机验证，锁屏约 6 秒休眠需继续对照自动锁屏策略。详见 `records/persistent-ios18-20261217-native-metal-fix2.json` 的 `comparison` 与 `records/persistent-ios18-20261217-native-metal-p0-all.json`。

## 官方分支同步（2026-12-17）

- 官方基线：`FoxLinne/UniXNU_marble` 的 `port/ios18.7.11-marble` 最新提交 `29784c995`（`docs(storage): describe the 240 GiB Data layout and migration`，2026-12-16）；相对共同基线 `2c2fdca20` 的 31 个官方变更文件已通过三方合并补入（提交 `8dddf97de`），并按官方 `66b464c8c` 清理旧的 `ios17/`、`ios18/stack`、`ios18/sources/metal2vulkan`、`ios18/source/drivers/{AdrenoMetal,Adreno740}`、`ios18/source/kits/{ArmSmmu4K,AdrenoPM4,AdrenoFirmware}` 与旧 `patches/{metal2vulkan,AdrenoMetal,Adreno740}`（提交 `7ed36bdcf`）。
- 保留的本地适配（有意差异）：`board.toml`/profile 的 16 GiB DarwinBoot 窗口与 `owned_memory_excluded_ranges`、`use_contiguous_hint=0`；`build_ios18_native_metal.py` 的本地 Mesa fallback 与两项 AIR 宏；`marble.py`/`pack_ios18_ufs.py` 的 `--usb-owner` 默认值为 `kernel`（八核 Apple USB），持久化打包需显式传 `--usb-owner firmware`（p0-all-ro `persistent-boot.json` 为 `usb_owner=firmware`）；`scripts/build_ios18_{arm64e,gpu,native_metal_kernel}.py` 的 `marble_toolchain` 路径；`ios18/sources/Mesa` 因包含 fix2 本地 AIR hooks 继续保留；README/docs 的 240 GiB/八核 Apple USB 描述未覆盖本地 128 GiB 持久化文档。
- 静态与主机检查：全部脚本 `py_compile` 通过；`scripts/test_marble.py`、`test_marble_sources.py`、`test_marble_package.py`、`test_apple_usb_cable.py`、`test_marble_debug.py`、`test_root_*`、`test_runtime_*`、`test_native_usb_*`、`test_scanout_kernel_mmio.py`、`check_marble_gpu_scanout.py`、`scripts/tests/check_*.py` 通过；`git diff --check` 无空白错误；`./marble status` 仍指向 fix2 候选。`test_marble_debug.py` 的信号用例在默认阻塞 SIGHUP/SIGTERM 的宿主 shell 中需先解除信号屏蔽后执行（已验证通过）。

## 官方上游对照（2026-12-17 18:15 CST）

- 官方 `UniXNU/UniXNU` main 已到 `036dcad`（相对本项目 pin `8542980` 增加 100 个提交）：以 macOS 27 / sheng / metal2vulkan AdrenoMetal / Adreno740 / GopFramebuffer / DarwinBoot 等 pin 更新与文档为主，无 marble 或 iOS 18.7.11 相关改动。
- 已对齐项：`ios18/source/scripts/rust-pac-rewrite.py` 及其单元测试与官方 `036dcad` 逐字节一致（`80e375d5…` / `bb35d23d…`）；官方 `devicetree.py` 的 `owned_memory_size` 上限已放宽到 16 GiB，与本项目 `0x400000000` 一致。
- 未采用项：官方 `adreno_abi_sha256` 内核/GPU addon ABI 校验仅服务 Adreno740 + metal2vulkan 组合（本项目为 NativeMetal，不直接适用）；`scripts/patch-xnu-entry-probe.py` 差异仅状态色块绘制与工具解析。
- NativeMetal `upstream/main` 仍为 `9ab2d5a`（已合入 `c759a86`，FOX A725 `SP_CS_BASE` 修复 `78bc9b7`）；`origin/os27` 分支仍保留旧 540/543 `bindYCbCrCodes` 路径，无 RO 修复可借鉴（p0-all-ro 为本地原创修复）。

## 复现入口

- 打包：`scripts/pack_ios18_ufs.py`（16 GiB DarwinBoot 窗口已固定；当前输出 `persistent/` 对应非 temporary 持久化布局）。
- 设备安装：`scripts/install_ios18_ufs.py`；当前最终 KernelSeed/root_manifest 通过 recovery1 ADB 写入并读回校验。
- 实时状态：`source /Volumes/Untitled/marble/FOX/env.sh` 后用 `PYTHONPATH=scripts` 调 `root_ui.py` / `observe_ios18_boot.py`；不要使用在当前 kernel phase 会因无 staged data 报错的 `root_control.py logs`。
