# marble iOS 18.7.11 (22H384) verification index

> 最新在前。current 产物与哈希只认 [`build-manifest.json`](build-manifest.json) 和本索引；旧临时项目与旧 persistent 基线数值归档于 `records/archive/IOS18-PORT-temporary-2026-12-16.md`、`records/archive/persistent-ios18-20261217.json`、`records/archive/build-manifest-persistent-20261217.json` 与 `records/archive/`。最新完整机读记录：`records/persistent-ios18-20261217-native-metal-fix2.json`；fix1 归档于 `records/archive/`。

## 2026-12-17 09:23 CST — 两项官方 AIR 优化启用与 fix2 真机验证（current）

- 官方基线保持：NativeMetal `upstream/main 9ab2d5a`（PR #74/#75）已合入 `c759a86`，FOX A725 `SP_CS_BASE` unlocked submit 修复保留在 `78bc9b7`；本地 `port/marble-a725-ios18` HEAD `78bc9b7`。UniXNU 官方 main 观察值 `036dcad…` 仍 pin Mesa `85fda3b…`（36 patches）；官方 NativeMetal 依赖的定制 Mesa hook 未公开发布。
- Mesa 兼容补丁 `records/persistent-ios18-20261217-native-metal-fix2-mesa.patch`（452 行，`10f35938…`）：在 FOX iOS18 Mesa 27.0.0-devel 源码上反向应用 `e7f4aa95` 恢复 `nir_intrinsic_load/store_global_ir3` 及 NIR/IR3 lowering（补 `ir3_ldg_stg.h` 分支、移除 `ir3_a4xx.c` 旧字段）；新增 `ir3_nir_cap_icache_loop_unroll`（默认 no-op；仅 `NM_AIR_ICACHE_UNROLL_CAP>0` 且总 NIR 指令数达到 `NM_AIR_ICACHE_UNROLL_MIN_TOTAL`（默认 900）时按 body 大小标记 dont_unroll）与 `ir3_sched_set_tight_sy_cap`（0 恢复默认 8；cap>0 覆盖 sy/ss outstanding producer 阈值）。
- 构建检查：Mesa 静态库重建成功，`nm -g libfreedreno_ir3.a` 显示 `_ir3_nir_cap_icache_loop_unroll` / `_ir3_sched_set_tight_sy_cap`，`nm -u air_ir3_pipeline.o` 显示两个符号均被引用；`build_ios18_native_metal.py` 打开 `NM_AIR_MESA_HAS_IR3_GLOBAL_INTRINSICS=1` / `NM_AIR_MESA_HAS_TIGHT_SY_CAP=1`；`NativeAdrenoMetal` 含 `NM_AIR_GLOBAL_IR3_ADDR` / `NM_AIR_ICACHE_UNROLL_CAP` / `NM_AIR_NO_TIGHT_SY_W128`；`cargo test -p backend-xnu-adreno a725_start_shader_tail` 2 passed，`cargo test --workspace` 130 passed / 0 failed，`python3 tools/verify_schemas.py` PASS，`git diff --check` clean。
- fix2 候选（`outputs/UniXNU_marble/ios18-port/native-metal/upstream-merge-c759a86-fix2-mesa-v115/`）关键产物：`marble_persistent_boot.img` 48,439,296 B `40f8830a…`；`firmware.bin` 48,423,210 B `eb2d30bc…`；`KernelSeed.bin` 73,256,960 B `eb421eb6…`；`root_manifest.bin` 4,096 B `58f50244…`；`merged.gpuaddon` 46,323,760 B / 621 文件 `4d781d0c…`；`persistent-boot.json` 3,884 B `d3395874…`；`kernel.macho` 60,882,944 B `d59a8b39…`；`volume.img` 51,380,224 B `277b8ce8…`；`metal.gpuaddon` 40,033,696 B / 115 entries `bccba71e…`；`userspace.json` 2,511 B `8f194eaf…`；`NativeAdrenoMetal` 9,342,272 B `06a4ec1d…`（cdhash `41f059b1…`）；`owner.trustcache` 72 B `cc13ed41…`。
- 通过 `install_ios18_ufs.py update --serial b8b252c5` 安装到 boot_b，installation `boot_image_sha256=40f8830a…`、`kernel_window_sha256=eb421eb6…`、`boot_slot=b`、`slot_marked_successful=true`；启动日志 `MarbleMetal: addon files=621 written=1 reused=620 failed=0 mount=5/0`、`MarbleGPU: Adreno 725 Metal accelerator published chip=7030002`、`native Metal initialization result=0`、`MarbleDisplay: transfer 1 status 0 bytes 10368000`。
- 真机 UI 验收：锁屏、主屏（App 图标/Dock/组件正常）、设置 → 通用 → 关于均正常；截图 `records/persistent-ios18-20261217-native-metal-fix2-lock.png`/`-home.png`/`-about.png`；关于显示 iOS 18.7.11、iPhone 15 Pro Max、Capacity 137 GB、Available 136.17 GB。
- 运行时指标：display transfers 1511 / frames 10 / ret 1511 / rej 0 / val 5；metal opens 94 / closes 86 / calls 6950 / reads 552；日志 `prepare_submit|InvalidArgument|submit #|submit rc=-2` 均 0 次。16 GiB 复测：`_mem_size=0x400000000`（17,179,869,184 B = 16 GiB）、`_max_mem=_max_mem_actual=0x36fffc000`（14,763,933,696 B，约 13.75 GiB usable）、`_page_size=0x1000`。
- 已知问题仍在：`cameracaptured` 540 2-plane 崩溃循环（日志 81 次退出）、`MercuryPosterExtension exit namespace=2 code=b` 5 次（伴随 AGXDeviceUserClient sandbox deny）、约 6 秒自动 `powerstate 0`、外设未逐项验证。剩余优化与官方/FOX 差异见 `records/persistent-ios18-20261217-native-metal-fix2.json` 的 `comparison`。

## 2026-12-17 08:20 CST — 官方 NativeMetal 9ab2d5a 合入与 fix1 真机验证（current）

- NativeMetal 官方 `upstream/main` `9ab2d5a`（PR #74/#75）合并提交 `c759a86`；修复 FOX A725 unlocked submit 回归提交 `78bc9b7`：`prepare_submit_ib_segments_with_manifest` 补齐 `SP_CS_BASE_PKT4_HDR_2=0x48a9_b402` + 32 dwords IB2/IB1 校验，修复前 `backboardd` submit 全返回 `rc=-2 detail=prepare_submit_ibs failed: InvalidArgument("malformed or out-of-bounds IB2 patch")`，修复后真机日志 submit 失败 0 次。
- 静态/主机检查：`cargo test -p backend-xnu-adreno a725_start_shader_tail` 2 passed；`cargo test --workspace` 130 passed；`python3 tools/verify_schemas.py` PASS；`NativeAdrenoMetal.bundle/gpu-build.json` 记录 `native_metal_commit=78bc9b72…`。
- fix1 候选（`outputs/UniXNU_marble/ios18-port/native-metal/upstream-merge-c759a86-fix1/`）关键产物：`marble_persistent_boot.img` 48,435,200 B `0e9d66a9…`；`firmware.bin` 48,420,824 B `717267ef…`；`KernelSeed.bin` 73,256,960 B `eb421eb6…`；`root_manifest.bin` 4,096 B `58f50244…`；`merged.gpuaddon` 46,321,592 B / 621 文件 `6d4e56f6…`；`persistent-boot.json` 3,874 B `6e304091…`；`kernel.macho` 60,882,944 B `d59a8b39…`；`userspace/metal.gpuaddon` 40,031,528 B / 115 entries `6d864717…`；`userspace/userspace.json` 2,511 B `696fbca6…`；`NativeAdrenoMetal` 9,342,352 B `7cf67859…`（cdhash `32880650…`）；`owner.trustcache` 72 B `45373447…`。
- 通过 `install_ios18_ufs.py update --serial b8b252c5` 安装到 boot_b，installation 记录 `boot_image_sha256=0e9d66a9…`、`kernel_window_sha256=eb421eb6…`、`boot_slot=b`、`slot_marked_successful=true`；启动后日志 `MarbleMetal: addon files=621 written=3 reused=618 failed=0 mount=5/0`、`MarbleGPU: Adreno 725 Metal accelerator published chip=7030002`、`native Metal initialization result=0`。
- 真机 UI 验收：锁屏、主屏（原 App 图标与 Dock 正常）、设置 → 通用 → 关于均正常；截图 `records/persistent-ios18-20261217-native-metal-fix1-lock.png`/`-home.png`/`-about.png`；关于显示 iOS 18.7.11、iPhone 15 Pro Max、Capacity 137 GB、Available 136.19 GB。
- 运行时指标：display transfers 3244 / frames 10 / ret 3244 / rej 0 / val 5；metal opens 258 / closes 248 / calls 16502 / reads 1214；停止交互后仍约 6 秒 `powerstate 0`，持续触摸期间可保持唤醒。16 GiB 复测：`_mem_size=0x400000000`（17,179,869,184 B = 16 GiB）、`_max_mem=_max_mem_actual=0x36fffc000`（14,763,933,696 B）、`_page_size=0x1000`。
- 日志对照：fix1 中 `prepare_submit|InvalidArgument|submit #` 失败 0 次；仍存在 `cameracaptured` 因 540 2-plane 约每 7–10 秒退出（本次日志 219 次）与新增 `MercuryPosterExtension exit namespace=2 code=b`（6 次，伴随 `AGXDeviceUserClient` sandbox deny，旧 `/tmp/clean_klog.txt` 为 0 次，需后续定位）。
- 与官方最新及 FOX 差异对比、剩余优化项（MercuryPosterExtension、Mesa pin 更新启用 `nir_load/store_global_ir3` 与 `ir3_sched_set_tight_sy_cap`、RUSTFLAGS 警告清理、cffdump/主机 Metal 依赖、cameracaptured 540 2-plane、自动熄屏定位、A/B 启动参数）已写入 `records/persistent-ios18-20261217-native-metal-fix1.json` 的 `comparison`。

## 2026-12-17 01:56 CST — 记录对齐与优化对比（旧 persistent-20261217 基线，已归档）

- 新建 `docs/build-manifest.json`、`docs/verification-index.md`、`records/persistent-ios18-20261217.json`；更新 `persistent/install-backup/installation.json` 的 `boot_image_sha256` 为最终 `f95f99e4…`，保留旧值 `previous_boot_image_sha256=ee0a9e…`。
- 核对 `kernel/gpu/metal.gpuaddon` 与 `userspace/metal.gpuaddon`、`kernel/gpu/userspace.json` 与 `userspace/userspace.json` 为同一 inode（相同 SHA-256），`userspace.json` `publish:true`。
- 真机快照：display transfers 1473 / frames 4 / ret 1473 / rej 0 / val 0；metal opens 118 / calls 7461。
- 与官方 NativeMetal `origin/main e6fc480`（PR #69/#70）及 FOX 旧记录差异/优化候选写入 `records/persistent-ios18-20261217.json` 的 `comparison`：优先评估官方并行 MTLCompiler/shader cache 与 r6/r7 缓存优化；旧记录中的 `sheng-metal-flow=1`、`sheng-dpu-scanout=2` 等作为后续 A/B 项，默认保持当前清洁启动参数。

## 2026-12-17 01:44 CST — 干净最终持久化镜像真机验证（device-verified）

- 最终镜像参数移除了 `log-ui-policy=1`；`persistent-boot.json` 关键参数含 `marble-display-flip=1 sheng-vsync-fixed=1 msgbuf=1048576`。
- 最终资产 SHA-256：`marble_persistent_boot.img` 48,058,368 B `f95f99e41ba0bb659ee604b0283ffd8e094a492cb02e46d485895560ecdcfaae`；`KernelSeed.bin` 73,256,960 B `93e101123d10027ed2d7772e41add4a710a356f0d3b079e4d426e165b1ee537e`；`root_manifest.bin` 4,096 B `db12319f2d9f59b84e21b164d28719dfed0ae1fa5676341b7d2439b14061c1cc`；`merged.gpuaddon` 45,946,016 B / 621 文件 `3d99b6ef25c496521aa132eab43ed133f02829f1da8f3f822e96a0682da19d81`；`firmware.bin` 48,043,171 B `0a862b9c3903ea3c4ecf4037d8f5a2d374d87b8c9823f6bcec260009081ef77f`；`kernel.macho` 60,882,944 B `d59a8b3993590cac28e52252280908eb9986c52fd3c5cc7e4173a72054863641`。
- 干净启动日志确认：`MarbleMetal: addon files=621 written=0 reused=621 failed=0 mount=5/0`、`MarbleGPU: Adreno 725 Metal accelerator published chip=7030002`、`native Metal initialization result=0`、`MarbleDisplay: transfer 1 status 0 bytes 10368000`，且无 `MarbleUI dyld/environment` 刷屏。
- 唤醒解锁主屏成功：`records/persistent-ios18-20261217-home.png`（SHA-256 `1a16684b…`）；进入设置→通用→关于成功：`records/persistent-ios18-20261217-about.png`（SHA-256 `c59d94a2…`，显示 iOS 18.7.11、iPhone 15 Pro Max、Capacity 137 GB、Available 136.41 GB）。
- 16 GiB 内核级确认：`_mem_size=0x400000000`（17,179,869,184 B = 16 GiB）、`_max_mem=_max_mem_actual=0x36fffc000`（14,763,933,696 B，约 13.75 GiB usable）、`_page_size=0x1000`；与 DarwinBoot 屏幕 `Kernel RAM: 0x400000000 bytes` 一致。

## 2026-12-17 01:40 CST — UFS 最终同步与读回校验

- 通过 `fastboot set_active a` → Android recovery1（ADB serial `b8b252c5`，shell uid=0）把最终 `KernelSeed.bin` 写入 `/dev/block/by-name/unixnu` offset `11828985856`（`bs=4096 seek=2887936 conv=notrunc,fsync`），写 `root_manifest.bin` 到 unixnu block 0；读回 SHA-256 分别一致 `93e10112…`、`db12319f…`。
- `boot_b` 前 48,058,368 B 读回 SHA-256 `f95f99e4…` 一致；随后 `fastboot set_active b` 启动。
- 写入前 header 备份：`/tmp/unixnu_header_before_final.bin`；持久化安装备份目录还保留 `boot_b.before.img`、`root_manifest.before*.bin`、slot metadata 备份。

## 2026-12-17 01:20 CST — cameracaptured 崩溃循环静态 + 运行时定位（未修复，记为已知限制）

- 现象：`MarbleUI: cameracaptured[...] exit namespace=0 code=100 pc=1e146c10c` 约每 7–10 秒一次；日志 `metal_rows` 显示 `backboardd#0:driver error -5: MTLBinaryArchive is unsupported`，`cameracaptur#0/2/3:driver error -5: precompiled Apple pipeline library unsupported`（均为非致命回退），`cameracaptur#1:newRenderPSO -> nil (unsupported color[0] mtlFmt=540 vs=colorCubeVertex fs=color...)`。
- 静态：`NativeAdrenoMetalV2.mm` 的 `newRenderPSO` 用 `nm_v2_map_mtl_pixel_format()` 映射颜色附件；`rust/native-metal-v2-ffi/src/lib.rs` 中 540/543 返回 `NM_FMT_NONE`。`sysmem_3d.cpp` 的 `map_color_format()` 只处理单平面硬件格式；`newTextureWithDescriptor:iosurface:plane:` 的 YCbCr 420V/F 采样路径可用，但 Adreno RB 不能直接渲染到 2-plane 420 目标。
- 结论：UI/显示/存储不受影响；强行把 540 伪映射为 RGBA8 只会在渲染目标绑定阶段失败，不做伪支持；后续若要修复相机需设计 YCbCr 阴影渲染+回写或按需禁用相机服务。

## 2026-12-16 — 持久化启动前置修复（已稳定，进入本轮基线）

- UEFI RootStage CPU1 执行时代码缓存未刷导致 `Marble boot checkpoint 10: Time out`：`RootUsb.c` 在 `UsbServiceEnter()` PSCI CPU_ON 前扫描 PE `MZ/PE\0\0` 并按 `SizeOfImage` 每 64B `dc cvac` flush + `dsb sy; isb`；`RootUsbCore.S` 保持 4 KiB 对齐；`GunyahWatchdog.h` PSCI X3=0。
- `SystemOS preparation failed 2 @kern_exec.c:7323`：`scripts/prepare_ios18_wallpaper.py` 补齐 wallpaper/event-timing 到 addon，重 pack 后 merged addon 挂载成功。
- 16 GiB DarwinBoot 窗口：`scripts/pack_ios18_ufs.py` 固定 `0x400000000`、`use_contiguous_hint=0`。
- UFS KernelSeed 旧 boot_args 覆盖（`marble-display-flip=0` 覆盖新镜像 `flip=1`）：通过 recovery ADB 重写 unixnu KernelSeed/root_manifest 并修复；随后 `MarbleScanout`/`MarbleDisplay` 120 Hz、`MarbleBacklight` 正常，显示 transfer 增长。
- UI 黑屏根因：`NativeAdrenoMetalV2.mm` 的 `initWithAcceleratorPort:` 要求 bundle 旁存在 `/System/Library/Extensions/NativeAdrenoMetal.publish`；新项目 `scripts/build_ios18_native_metal.py` 缺失 marker 导致回退 IOGPU 全黑。补 `addons/NativeAdrenoMetal.publish`（`1\n`, 0644）并更新 addon/userspace.json 后，原生 Metal 插件加载、调用增长，UI 正常显示。
