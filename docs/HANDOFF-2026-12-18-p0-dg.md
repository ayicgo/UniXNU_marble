# HANDOFF — 2026-12-18 21:10 CST · p0-dg 真机验证与当前全部卡点

> 面向后续接手者（人类或其他模型）。本文只写**已发生的事实**与**可复现命令**；推断一律标注“推断”，未验证一律标注“未验证”。
> `current` 仍是 `native-metal-c759a86-fix2-mesa-v115-20261217`（只认 `docs/build-manifest.json` 与 `docs/verification-index.md`）。p0-dg 是**候选**，不是 current。

---

## 0. 一句话结论

- **相机图标（桌面没有 Camera.app）已修复且真机复验通过**：`/arm-io/isp` 的 `camera-front`/`camera-rear` + MobileGestalt 缓存刷新。
- **相机数据通路仍未打通**：p0-dg 这一 boot 里探针确实建了 `FigCaptureSession` 并 `StartRunning`，但服务端仍算 `bg:1 → shouldRun:0`，客户端收到 `AVCaptureSessionWasInterrupted(reason=VideoDeviceNotAvailableInBackground)`，0 帧。**p0-dg 针对 `_setUpClientInfoWithAuditToken:` 的 swizzle 没有改变结果**（是否执行未证实，见 §4.1）。
- 内部传感器、真实相机硬件（CSI/CSIPHY/IFE）、旋转的 App 级验证、热/卡顿/显示遗留项：**均未解决，状态与上一轮一致**。
- 蓝牙/Wi-Fi 按用户要求**不处理**。

---

## 1. 设备与构建环境（复现前提）

| 项 | 值 |
|---|---|
| 机型 | Redmi Note 12 Turbo / POCO F5（marble） |
| SoC | SM7475-AB **V53** |
| RAM | 16 GiB（`_mem_size=0x400000000`） |
| iOS | 18.7.11 **22H384**，arch arm64e |
| Data | 128 GiB，UUID `931BD214-5A94-47D4-828F-9B782A272D55` |
| fastboot 序列号 | `b8b252c5` |
| Apple USB UDID | `00008020-9C4E7B1A2D3F5E61` |
| 文档身份 / 实测 | 记录写 `iPhone18,1`；**usbmux 实测 `ProductType=iPhone16,2`**（未确认影响，见 §4.6） |

```bash
source /Volumes/Untitled/marble/FOX/env.sh      # 否则 mdir/mtype/fastboot 不在 PATH
REPO=/Volumes/Untitled/marble/FOX/work/UniXNU-marble
NM=/Volumes/Untitled/marble/FOX/outputs/UniXNU_marble/ios18-port/native-metal
FB=/Volumes/Untitled/marble/FOX/tools/marble-build/bin/fastboot
PB=/Volumes/Untitled/marble/FOX/tools/marble-build/venv/bin/pymobiledevice3
```

`root_control.py` / `runtime_control.py` 必须用上面这个 venv 的 python（系统 python 缺 `usb` 模块）。

---

## 2. 本轮做了什么（时间线）

1. 设备在 fastboot（`fastboot devices` = `b8b252c5`，`getvar product` = marble）。
2. 构建 `camera-p0dg`（内核不变，插件改为 swizzle `_setUpClientInfoWithAuditToken:` 强制 `_hasBackgroundCameraAccess`）。
3. 打包 p0-dg（`--skip-setup`），写入 `unixnu` + `boot_b`，`--set-active=b`，`fastboot boot`。
4. 约 45 s 后 Apple USB 枚举成功，8 核、22H384。
5. 真机取证：`springboard state get`、`processes pgrep`、两段 `syslog collect`、`developer dvt screenshot`。
6. 未改内核、未改 shared cache、未做物理 patch。

---

## 3. 已解决（有真机证据）

| 项 | 证据 |
|---|---|
| 8 核 XNU + 内核 Apple USB 启动 | `IODeviceTree:/cpus` 返回 cpu0..cpu7 共 8 个节点；Apple USB 枚举成功（`cpu_boot_timeout_secs=30`） |
| **桌面 Camera 图标** | `springboard state get` 中 `com.apple.camera` 出现 **2 次**（bundle 项 + 桌面布局项）；syslog 中 `Icon is not visible ... com.apple.camera/still-camera` 计数 **0**，剩余隐藏仅 Bridge/FeedbackAssistant/Sidecar |
| `still-camera` 根因修复 | `/arm-io/isp` 写入 `camera-front=01000000`、`camera-rear=01000000`（MG 读的就是这两个属性）；`marble-refresh-display-cache=1` 在 SpringBoard 前移走 3 份 MobileGestalt plist |
| 空闲写放大 / 定时器压力 | `hal/MarbleHapticsPlugIn.c` 静音周期跳过：`writes/s 187.5→0`、`frames/s 48001→0`，CPU3 定时器中断 469→381/s、CPU4 494→74/s |
| 540/543 YCbCr 颜色目标 | 全走 RGBA8/RGB10A2 可写 shadow（p0-all-ro）；`newRenderPSO` / `unsupported color` 0 行 |
| SLPI 启动 | 阶段 14 `StService`，`slave-kernel=0x6`，119 ms，GLINK 收 76/发 50，QRTR HELLO 往返，SSC 服务 400 在 `0xb:0x9` |
| lskdd / fairplayd.H2 循环 | `processes pgrep lskdd` 为空；只剩 `fairplaydeviceidentityd` |
| locationd 回归 | 本轮 pid 66 在跑（p0-dd 曾误禁用，已修） |
| trustcache / cdhash 校验流程 | 三条新 cdhash 均在 `volume.img::/EFI/UniXNU/Payloads/kernel.macho.trustcache`（81,556 B）内 |

本轮额外确认：`cameracaptured` 单 pid 57，无崩溃循环；电池 `Temperature=3290`（32.9 °C）、`CurrentCapacity=100`。

---

## 4. 未解决（逐项：现象 → 证据 → 已试 → 判断 → 下一步）

### 4.1 相机数据通路（最高优先级）

**现象**
- 探针建会话成功，但 `shouldRun:0`，被中断，0 帧；相机 App 侧同样拿不到流。

**决定性日志（本 boot，`/tmp/p0dg2.logarchive`，设备时钟 04:38–04:45）**

```
04:38:31.989 launchd  Successfully spawned marble-probe[48] because speculative
04:40:02.436 cameracaptured[57] FigCaptureSessionCreate: Creating session for PID 48
04:40:02.436 cameracaptured[57] FigCaptureSessionCreate: <0x123790000[48][org.unixnu.marble.probe]> New session created.
04:40:02.452 cameracaptured[57] captureSession_updateRunningCondition: ClientStartedSession:0 Cam/Audio:0/0 bg:1 ... shouldRun:0
04:40:02.476 marble-probe[48]     AVCaptureSession _buildAndRunGraph: Setting fcs config(1) ... runWhileMultitasking: 0
04:40:02.490 cameracaptured[57] captureSession_StartRunning: Called
04:40:02.490 cameracaptured[57] captureSession_updateRunningCondition: ClientStartedSession:1 Cam/Audio:1/0 bg:1 ... shouldRun:0
04:40:02.490 cameracaptured[57] Posted notification DidStopRunning
04:40:02.491 marble-probe[48]     AVCaptureSessionWasInterruptedNotification (reason: VideoDeviceNotAvailableInBackground)
04:40:22.624 cameracaptured[57] captureSourceServer_servedObjectRefconDestructor: ... (pid 48) wasn't found
04:40:22.630 cameracaptured[57] captureSession_stopRunningInternal: ... status is Idle, nothing to do
04:40:22.631 cameracaptured[57] Fig assert: "( storage && ! storage->invalid )" at bail (FigCaptureSession.m:4022) - (err=0)
```

**关键事实（21:45 静态核对后已修正，见 §4.1-补）**
- `bg:1` 来自 `-[FigCaptureClientApplicationStateMonitor _resolveApplicationState]`（0x1a6c675d0）的返回值；探针 `clientType=7`（`Unsupported Nonstandard`）、BKS 状态 `Unknown`(0)、layout `No Apps`(0)，两条判定路径（BKS 0x1a6c67b6c / layout 0x1a6c67ac8）对 type 7 都恒返回 1（Backgrounded），`hasBackgroundCameraAccess`（+0x5f）只对 clientType 1/2/3/5 生效。
- **`probe start` 在本 boot 04:40:02 是正常出现的**（`[cam] ios: probe start` + `marble-probe[48] probe start`）。缺的只有 `probe bg-access`：cameracaptured 04:38:33.790 打印 `MarbleCamera: _setUpClientInfoWithAuditToken: missing; probe hook skipped` → `class_getInstanceMethod(..., "_setUpClientInfoWithAuditToken:")` 返回 NULL，hook 从未装上。（上一版“日志被吞”的判断是错的。）

**已试且失败的方案（不要重复）**
1. p0-de：swizzle getter `hasBackgroundCameraAccess` 返回 YES → 真机无效（消费者不读 getter）。
2. p0-dg：swizzle `_setUpClientInfoWithAuditToken:` 强制 ivar → 真机 `bg` 仍为 1，无效或无效力。

**下一步（按顺序，先静态后上机）**
1. **静态**：定位 `captureSession_updateRunningCondition` 实现（在 CMCapture 里搜该函数符号/字符串交叉引用），看 `bg` 位从哪个结构体/字段算出；再定位 `FigCaptureSession` 读取 client info 的位置，确认它读的是 `+0x5f` 还是别的偏移。**在没搞清 `bg` 来源前不要再改 hook。**
2. **静态**：查 `shouldRun` 的判定式里是否有“client 必须在 foreground 或 layout state 非 No Apps”的独立条件（上一轮日志有 `layout state "No Apps"`）；如果有，后台权限根本不是唯一门槛。
3. **诊断通道改造**：把 hook 的“我执行了”证据从 os_log 改成**落盘文件**（例如写 `/private/var/mobile/Library/Logs/marble-probe.marker` 或 Data 分区固定路径），避免日志被限流吞掉；同时用 `os_log_fault`（默认级别）发一条静态字符串。
4. **更强路径（推荐先评估成本）**：让采集发生在**真实 App bundle + 前台**环境，而不是无 bundle 的 root 探针。可选：
   - 用 `developer dvt launch com.apple.camera` 拉起相机 App（需要屏幕亮/解锁，当前不可用）；
   - 或把探针包成带 `Info.plist`/bundle id 的 `.app`，由 SpringBoard 前台启动（同样需要解锁）。
5. 若确认 `bg` 与权限无关，则改走“会话配置层”：检查 `FigCaptureSessionConfiguration` 是否有“允许后台运行”的字段（当前日志里 `runWhileMultitasking: 0` 是另一回事），以及 `AVCaptureSession` 是否提供 `beginConfiguration` 之外的开关。

### 4.2 内部传感器（未解决，且无成熟仓可抄）

- 现状：SLPI 已起，SSC 服务 400 可达，但 8 类 SUID 查询（accel/gyro/mag/ambient_light/registry/device_orient/proximity/pressure）**全部 `n=0`**，连 `registry` 都没有 → `sensorspd` 没起来。
- 缺的东西：APPS 侧 **FastRPC listener**（`fastrpcglink-apps-dsp` GLINK 通道 + 对 `/vendor/etc/sensors/` registry/JSON 的 `fopen/fread` 反向调用），以及静态 PD/共享内存映射。
- 已查成熟仓：gts7xlwifi、PaganiSensors、dby-w09、whyred、nuwa、raphael、sheng-ref —— **均无此实现**。这不是“移植一下就有”的活。
- 当前唯一数据源：`package/MarbleSensors.cpp` 合成重力（`marble-sensors=2`，约 10 Hz，8 秒轮换）。
- 下一步：要么实现 FastRPC listener（工程量大、需协议取证），要么给 sensorspd 预置 registry 路径绕过反向调用（需确认固件是否接受）。**禁止猜常量上机。**

### 4.3 真实相机硬件（未移植）

- 只有 H6ISP 合成测试图（`mediacapture/H6ISP.mediacapture`），没有真实 sensor 驱动。
- 硬件（此前整理，未在本轮复核）：主摄 OV64B40、超广角 S5K3P9SP04、前摄 IMX355、微距 GC02M1；需要 CCI/I2C、CSIPHY、CSID、IFE 一整套。
- 依赖 §4.1 先通（否则即使 sensor 出图，会话也不许跑）。

### 4.4 旋转（方法问题未闭环）

- 内核→HID 通路已通：三台 HID 设备 `state=2`，加速度/陀螺 2406 报告，合成重力约 10 Hz，朝向切换 50→53 次。
- 但主屏 `springboard orientation` 恒为 1；`backboardd{BackBoardHIDEventFoundation}: destinations for Orientation event: ()` 无订阅者。
- **重要**：iPhone 主屏本身不旋转。此前用主屏判“旋转失败”的方法不成立。必须在支持横屏的 App 内验证（`developer dvt launch`），当前受锁屏/息屏阻塞。

### 4.5 发热 / 卡顿 / 显示遗留

- `MTLBinaryArchive is unsupported`
- `precompiled Apple pipeline library unsupported (-5)`
- WebKit `prepare_submit_ibs rc=-2`
- 以上三项本轮**未新增运行态改动**，也未定位到可移植的成熟实现。

### 4.6 屏幕全黑 / 身份不一致（未确认）

- `developer dvt screenshot` 返回 `1080×2400`，`getbbox()=None`（全黑）。p0-f 阶段 `MediaSafetyNet` 报 `UI(Lock)`；p0-dg 阶段 syslog 出现大量 App 启动（compass/Preferences/Notes/InCallService/journal），但截图仍全黑 → **不能区分“锁屏/息屏”与“合成器不出图”**。
- `runtime_control.py`（VID `0x18d1`/PID `0xd00e`）在 iOS 占用 Apple USB 后不可达，无法注入触摸解锁。
- `ProductType` 实测 `iPhone16,2`，记录写 `iPhone18,1`，是否影响 MG/UI identity 未确认。

---

## 5. 静态分析地址表（22H384，供后续直接复用）

**CMCapture** `/Volumes/Untitled/marble/FOX/cache/dsc22H384/System/Library/PrivateFrameworks/CMCapture.framework/CMCapture`（14 M；`__TEXT` vmaddr `0x1a6bcb000`，filesize `8,536,192`；经典 rebase，**不是** chained fixups，selrefs 不能用朴素指针搜索）

| 符号/位置 | 地址 | 说明 |
|---|---|---|
| `-[FigCaptureClientApplicationStateMonitorClient hasBackgroundCameraAccess]` | `0x1a6c67ac0` | `ldrb w0,[x0,#0x5f]; ret` |
| `_setUpClientInfoWithAuditToken:` | `0x1a6cfd5f0` | 唯一写入点；`x1` 是 audit token 指针（`ldp q0,q1,[x20]` 读 32 B） |
| `_FigCaptureClientIsAllowedToRunInBackground` | `0x1a6cfdc98` | 唯一调用点 `0x1a6cfd714`；检查 `com.apple.private.avfoundation.background-camera-access` |
| 置位指令 | `0x1a6cfd734` | `strb w8,[x19,#0x5f]` |
| ivar `_hasBackgroundCameraAccess` | 数据值 `0x5f` | — |
| `applicationID` getter | `0x1a6c65b70` | — |
| `pid` getter | `0x1a6c65b78` | — |
| `isXPCService` | `0x1a6df6bf4` | — |
| 唯一另一处读 `#0x5f` | `0x1a6e9c934` | `BWMemoryAnalyticsPayload.graphContainsDepthDataPipeline`，无关 |

**libMobileGestalt**（`0x19ead7000` 基址；分发表 `0x1f1951de0`，entry `0xa0`）

| 项 | 地址 |
|---|---|
| `_MobileGestalt_get_cameraCapability` | `0x19eb0e474` |
| `still-camera` 实现 | `0x19eaf2838` |
| 辅助函数 | `0x19eb0ae98` / `0x19eae10ac` / `0x19eadded8` / `0x19eadd120` |
| 旧假设（`/product/camera`） | `0x19eae3724`（**不是** still-camera 来源） |

Key token：`still-camera=nv4RoLkNoPT0/rsO8Yaiew`、`camera-front=Yk5H+MlMreeaBLjv6PPFDw`、`camera-rear=X9NA3D+PguwY0i0Uffl07Q`。

**参考设备树**：`$NM/ios18_arm64e/ipsw/22H384/DeviceTree.n841ap.im4p`，解压 `/tmp/n841ap.dt`；`/arm-io/isp` 有 52 个属性含 `camera-front`/`camera-rear`。
ADT 读写函数：`scripts/build_ios18_arm64e.py` 的 `read_adt()` / `write_adt()`。

---

## 6. 复现命令

**打包（p0-dg 模板，已验证跑通）**

```bash
cd $REPO
R=$NM/pack-roots/p0dc-root
PYTHONPATH=$PWD/scripts python3 scripts/pack_ios18_ufs.py \
  --root "$R" --assets "$NM/p0-dg/persistent/assets" \
  --images "$NM/inputs/storage_images.json" \
  --baseline "$NM/pack-roots/p0-cam-bt-baseline" \
  --kernel "$R/kernel.fileset.macho" --usb-owner kernel \
  --gpu-addon "$NM/p0-cam-bt/metal.gpuaddon" \
  --camera-runtime "$NM/camera-p0dg" \
  --slpi-firmware "$NM/slpi-firmware" \
  --bluetooth-runtime "$NM/bluetooth-p0cb" --bluetooth-firmware "$NM/bluetooth-firmware" \
  --wifi-runtime "$NM/wifi-p0cc" --wifi-firmware "$NM/wifi-firmware" \
  --haptics-runtime "$NM/hal-p0cf" --video-firmware "$NM/video-firmware" \
  --firmware-binaries "$FB" \
  --kernel-arg log-bluetooth=2 --kernel-arg marble-slpi=4 --kernel-arg enable-acsleep=1 \
  --kernel-arg marble-sensors=2 --kernel-arg cpu_boot_timeout_secs=30 \
  --kernel-arg marble-refresh-display-cache=1 \
  --disabled-jobs com.apple.CommCenter,com.apple.lskdd,com.apple.fairplayd.H2 \
  --skip-setup
```

**构建相机运行时**

```bash
python3 scripts/build_marble_camera.py --output $NM/camera-p0dg \
  --probe-base-cache $NM/bluetooth-p0cb/xpc/launchd.plist
```

**刷写（已验证）**

```bash
source /Volumes/Untitled/marble/FOX/env.sh
fastboot -s b8b252c5 flash unixnu  $NM/p0-dg/persistent/assets/kernel-update.sparse
fastboot -s b8b252c5 flash boot_b $NM/p0-dg/persistent/assets/marble_persistent_boot.img
fastboot -s b8b252c5 --set-active=b
fastboot -s b8b252c5 boot      $NM/p0-dg/persistent/assets/marble_persistent_boot.img
# 不要用 installer 的 reboot
```

**取证**

```bash
$PB --no-color diagnostics ioregistry --plane IODeviceTree
$PB --no-color processes pgrep cameracaptured
$PB --no-color springboard state get | tr ',' '\n' | grep -c com.apple.camera
$PB --no-color syslog collect /tmp/new.logarchive
log show /tmp/new.logarchive --style compact | grep -aE "PID 48|probe bg-access|Creating session|shouldRun|VideoDeviceNotAvailableInBackground"
$PB --no-color developer dvt screenshot /tmp/home.png     # 当前仍全黑
```

**trustcache 校验**

```bash
mtype -i $NM/p0-dg/persistent/assets/volume.img ::/EFI/UniXNU/Payloads/kernel.macho.trustcache
```

---

## 7. 产物与 SHA-256

p0-dg 全套在 `$NM/p0-dg/persistent/assets/`（**已刷入 unixnu + boot_b，已启动**）：

| 文件 | SHA-256 |
|---|---|
| `kernel.macho` | `1752b92ee221fc6b09acbfae02b467371e6c2dbcb4ed0cc971c8eb6feb52fe2f` |
| `merged.gpuaddon` | `2e0add6908aedae43c1ef1f64df798f4615920e09bc7647df34808d7beafbee0` |
| `KernelSeed.bin` | `cf72357a42d0d5209c5306e63a852ef75bb9fcb86f62b024a849bdd0d3a15612` |
| `root_manifest.bin` | `cb3fb93fab2e04e9f4853fd11d04ba0be7fba5dcb31bc14ddcdf7dab984da6bf` |
| `kernel-update.sparse` | `5faba67a7d44375544b77e61790f03b4e92c72a003d6a6275f3376919af0dd0a`（73,261,120 B） |
| `marble_persistent_boot.img` | `8f5918bd0d35e05b2525fb9a97f554f945aeb0d562a2964742f2b33640d41571` |
| `volume.img` | `45f7f86eae54d1d4748b1cbddc48189a32aad0e1fa57dc67099cc11fe0140854` |
| `firmware.bin` | `eea3fe471484d85343bee065d5633e7c5bbc2d104b489729750b37613ef4e32b` |
| `kernel.macho.adt` | `6a7d1cf2dea839d35a07441b38066857471e2908af8f73196b40fcea748e6028` |

相机运行时 `$NM/camera-p0dg/`：插件 `af3d4117ec1829c450ee7e66e9f523aa6127c55d4fc2d7a7590ed9b38d838b7b`，`bin/marble-probe` `110f3a5061491d12adfb09cf4a4162c3b432f90aba7b0c6a24498c7a0792512e`，`xpc/launchd.plist` `19868b1d99781f90aea136095ad3cf0e633573f50ebee34cc867da64d7cb25bf`；cdhash `7ecdf86f…`（插件）/`f9aff3d9…`（probe）/`bc366f2c…`（cache）。

源码当前哈希：`package/MarbleCamera/MarbleCameraProvider.m` `07db29977e3902d55ffc6412865e0be0976bcbdc9eaab2c92db0ab7262ed8c93`；`package/MarbleProbe/MarbleProbe.m` `e42bd7d7a0b69c68209d493b13c4c3cdc90e116773a425554d6c6957edec5788`。

---

## 8. 坑（照抄会翻车）

1. **`root_manifest.bin[1024:1048]` 的 RTC 校准 24 B** 会被 pack 脚本清零，必须写回 `4d42525443414c31c76e0f66000000003891f099ffffffff` 并重算 `header[4064:]=sha256(header[:4064])`；p0-de 就是漏了这步，**不要刷 p0-de**。
2. **trustcache**：任何新插件/probe/cache 的 cdhash 必须确认在 `volume.img` 的 trustcache 内，否则进程会被杀。
3. **sparse 生成**：`storage_images.json` 只有 OS/SystemOS/KernelSeed 三项；sparse 头是 `<I4H4I` + 12 字节 chunk 头 + manifest + skip + KernelSeed，逻辑在 `scripts/install_ios18_ufs.py` 的 boot 分支。
4. **不是日志被吞**（21:45 更正）：`probe start` 在 04:40:02 正常出现；p0-dg 的 hook 没装上是因为 `class_getInstanceMethod(monitorClient, "_setUpClientInfoWithAuditToken:")` 返回 NULL（cameracaptured 04:38:33.790 `_setUpClientInfoWithAuditToken: missing; probe hook skipped`）。下次改 hook 先在安装处打印 `class_getInstanceMethod` 结果与 method 数量，不要假设 NULL 是日志问题。
5. **`bg` 的来源不是 +0x5f**：`bg`(session+0x170) 来自 `_updateClientStateCondition` 传到 block 的 `applicationState`（1=Backgrounded, 2=Foregrounded），由 `_resolveApplicationState` 算出；探针 clientType=7 时两条路径恒为 1，改 getter/ivar 都无效。
6. **CMCapture 内部调用是静态绑定**（`bl`/`b` 直接跳函数地址，不走 objc_msgSend）：`_resolveApplicationState`、`_updateClientStateCondition:`、`_setUpClientInfoWithAuditToken:` 的调用都被编译器去虚化；可 swizzle 的只有经 `objc_msgSend$` stub 派发的消息（如 `applicationAndLayoutStateHandler` getter @0x1a6c67024 → stub 0x1a73b3a00）。
5. **探针无 bundle**：`This process is not the executable of a bundle`，applicationID 白名单永远判后台；这是 §4.1 的结构性障碍。
6. **主屏不旋转**：不要再用 `springboard orientation` 判旋转。
7. **`runtime_control.py` 在 iOS 占用 USB 后不可达**，触摸注入这条路当前不通。
8. **不要先做内核或 shared cache 物理 patch 试错**；先静态核对再上机（用户硬性要求）。

---

## 9. 建议的下一轮顺序（验收标准写死）

1. **静态**：`captureSession_updateRunningCondition` 的 `bg` 位来源 + `FigCaptureSession` 读 client info 的偏移 → 输出一份地址/结构体说明；**没有这份说明不写代码**。
2. **诊断**：hook 增加落盘 marker + `os_log_fault` 静态字符串；重打包、刷写，确认 hook 是否执行。
3. **按 §4.1 的结论二选一**：
   - 若 `bg` 可由 client info 强制 → 精确改那一个字段并验证 `shouldRun:1` + 帧数 > 0；
   - 若 `bg` 是独立条件 → 转向“真实 App bundle 前台采集”，先解决亮屏/解锁（或让 Camera.app 前台）。
4. **验收**：`FigCaptureSessionCreate ... PID <probe>` 之后出现 `shouldRun:1`、`probe capture: session frames>0`，且 syslog 不再有 `VideoDeviceNotAvailableInBackground`。
5. 相机通了再谈真实 sensor 驱动（§4.3）与传感器（§4.2）。
6. 热/卡顿/显示三项各自单独取证，不要混在一次 boot 里改多个变量。

---

## 10. 记录与索引

- 本文件：`docs/HANDOFF-2026-12-18-p0-dg.md`
- 机读记录：`records/persistent-ios18-20261218-p0-dg-verified.json`
- 上一份候选记录：`records/persistent-ios18-20261218-p0-dg-camera-bg-ivar.json`（sha256 `3f8c57d0…`，内容早于本轮刷写，仅作追溯）
- 索引：`docs/verification-index.md` 顶部 2026-12-18 21:10 章节
- 归档日志：`/tmp/p0dg.logarchive`、`/tmp/p0dg2.logarchive`；截图 `/tmp/p0dg_home.png`（全黑）
---

## 11. 2026-12-18 21:50 CST 更新 — bg 来源查清、p0-dh（applicationAndLayoutStateHandler 包装，未刷写）

### 11.1 `bg` 的完整来源（22H384 CMCapture 静态，已核对）

- `-[FigCaptureClientApplicationStateMonitor _updateClientStateCondition:newValue:]` `0x1a6c66c88`
  → `_resolveApplicationState` `0x1a6c675d0` 得 applicationState（1=Backgrounded, 2=Foregrounded）
  → `_resolveAggregateLayoutState` `0x1a6c674ec` 得 layoutState（0=No Apps）
  → 存 monitor+0x5c / monitor+0x7c
  → `0x1a6c67024` `objc_msgSend$applicationAndLayoutStateHandler`（stub `0x1a73b3a00`，getter `0x1a6c67d60` 返回 client+0x88 的 block）
  → `0x1a6c6704c` `blraa` 调用 block（x1=pid, w2=appState, w3=layoutState）。
- block `0x1a6c67d10` → `captureSession_updateSessionStateWithApplicationAndLayoutState` `0x1a6c3bc98`：
  `[session+0x170]=bg=(appState==1)`，`[0x171]=multitasking=(layout 3/4)`，`[0x172]=(layout==3)`，`[0x173]=pip=(layout==4)`。
- `captureSession_updateRunningCondition` `0x1a6cea9f0`：`ClientStartedSession=1 && Cam=1 && bg=0 && 其余标志 0`（`0x1a6ceab54..0x1a6ceabd8`）→ `shouldRun=1`。
- 探针真机值：clientType=7 (`Unsupported Nonstandard`)、bksApplicationState=0 (`Unknown`)、layoutState=0 (`No Apps`)。
  `_resolveApplicationState`：BKS 分支 `0x1a6c67b6c`（state 0 只有 type 6/8 给 2）→ 1；`0x1a6c67670` appState!=2 → `0x1a6c67678 w20=1` → `0x1a6c67684 cmp clientType,#3; b.ne 0x1a6c6792c` → 直接返回 1。
  layout 分支 `0x1a6c67ac8` 只有 type 1/2/3/5 用 backgroundCameraAccess；type 7 → `0x1a6c67b40` 恒 1。**改 getter/ivar 都无效。**

### 11.2 为什么 p0-dg 的 hook 没执行

cameracaptured 04:38:33.790：`MarbleCamera: _setUpClientInfoWithAuditToken: missing; probe hook skipped`
→ `class_getInstanceMethod(FigCaptureClientApplicationStateMonitorClient, "_setUpClientInfoWithAuditToken:")` 返回 NULL。
且该方法的调用是直接 `bl`（0x1a6cd6e24），即便装上 swizzle 也不会被调用（CMCapture 内部函数调用被去虚化）。
`probe start`/`probe hid*` 在 04:40:02 正常出现（此前“日志被吞”的结论作废）。

### 11.3 p0-dh 改动（`package/MarbleCamera/MarbleCameraProvider.m`，sha256 `49cc16ef…`）

swizzle `-[FigCaptureClientApplicationStateMonitorClient applicationAndLayoutStateHandler]`（`method_setImplementation`，该 getter 走 objc_msgSend stub）：
仅当 client 的 `applicationID` == `org.unixnu.marble.probe` 时返回包装 block（`Block_copy` 原 block）；wrapper 在 `appState==1` 时改成 2 再调用原 block；其他 client 原样返回。
日志：安装成功 `MarbleCamera: probe layout-state hook installed`；包装 `probe layout-state handler wrapped`；首次强改 `probe layout-state: app 1->2`（走 `mbc_kernel_line`，进 kernel log + os_log）；缺失时 `... applicationAndLayoutStateHandler missing; probe layout-state hook skipped`。

### 11.4 p0-dh 产物（未刷写）

目录 `$NM/p0-dh/persistent/assets/`（+ `$NM/camera-p0dh/`）：
- 插件 `8d0ebbd66a31af3a64ab8b502cc1bf044f1e41537af9ee9c5703d45e4f77ea9a`，cdhash `52798053015f9ae5a6c99209415af596364a8f7f`（在 volume.img trustcache 内；probe/cache cdhash 不变）
- `merged.gpuaddon` `25f837de615ce06404eef56a2f8f5ea8e81320cdc3ac8233f03a4ac18cf22d26`
- `firmware.bin` `fb93f5c45e795e94aff7ef91d90edbae5adbb44fdae6ece61e3831934ac4715b`
- `volume.img` `9e9bb6054a0fa11fc663aee9231fb0e4817690f66407a1e3cdcb5cc0da77f000`
- `marble_persistent_boot.img` `a208b3041b39914016f366bb432522143865431e193338a37061db428ad1bf09`
- `root_manifest.bin` `cb3fb93fab2e04e9f4853fd11d04ba0be7fba5dcb31bc14ddcdf7dab984da6bf`（RTC 24 B 已写回 + 头 SHA 重算）
- `KernelSeed.bin` `cf72357a42d0d5209c5306e63a852ef75bb9fcb86f62b024a849bdd0d3a15612`
- `kernel.macho` `1752b92ee221fc6b09acbfae02b467371e6c2dbcb4ed0cc971c8eb6feb52fe2f`（不变）
- `kernel-update.sparse` `5faba67a7d44375544b77e61790f03b4e92c72a003d6a6275f3376919af0dd0a`（73,261,120 B，与 p0-dg 相同）
- `stage/EFI/UniXNU/Payloads/kernel.macho.adt` `6a7d1cf2…`（不变）、`kernel.macho.gpuaddon` `25f837de…`、`kernel.macho.trustcache` `36e91323…`
- boot_args 与 p0-dg 完全一致；storage_images.json 仅 source 路径由 p0-dg 变 p0-dh。

### 11.5 刷写（等设备进 fastboot 后执行）

```bash
source /Volumes/Untitled/marble/FOX/env.sh
fastboot -s b8b252c5 flash unixnu  $NM/p0-dh/persistent/assets/kernel-update.sparse
fastboot -s b8b252c5 flash boot_b $NM/p0-dh/persistent/assets/marble_persistent_boot.img
fastboot -s b8b252c5 --set-active=b
fastboot -s b8b252c5 boot      $NM/p0-dh/persistent/assets/marble_persistent_boot.img
```

### 11.6 验收

1. syslog：`MarbleCamera: probe layout-state hook installed` → `probe layout-state handler wrapped` → `probe layout-state: app 1->2`。
2. `FigCaptureSessionCreate ... PID <probe>` 后 `captureSession_updateRunningCondition` 里 `bg:0` 且 `shouldRun:1`，出现 `captureSession_StartRunning` 的后续启动日志（无 `DidStopRunning` / 无 `VideoDeviceNotAvailableInBackground`）。
3. 探针日志 `probe capture: session frames>0`。
4. 若 `applicationAndLayoutStateHandler missing` 仍出现 → `class_getInstanceMethod` 在该类上就是不可用，改走别的钩点（例如 swizzle client 的 `applicationID` getter 无效；考虑 `FigCaptureClientApplicationStateMonitorClient initWithAuditToken:...` —— 它是 objc_msgSend stub 调用，0x1a6cd6d6c）。

### 11.7 当前阻塞

设备在 p0-dg iOS（Apple USB），本机没有 0x18d1 RootStage/runtime USB；系统规则禁止重启/关机；`fastboot devices` 为空。需要用户实体按键把设备切到引导加载器 fastboot（八核运行时唯一入口，见 docs/DEBUG.md 第 98 行）。到 fastboot 后按 11.5 刷写即可。

## 12. 2026-12-18 22:15 CST — p0-dh 真机结果与 p0-di 候选（IOSurfaceRootUserClient 沙箱放行）

### 12.1 p0-dh 真机（已刷写 `unixnu`/`boot_b`，`--set-active=b`，`fastboot boot`；日志 `/tmp/p0dh.logarchive`、`/tmp/p0dh2.logarchive`，设备时钟 05:44–05:47）

- 启动成功：Apple USB `00008020-9C4E7B1A2D3F5E61` 枚举，8 核，22H384，`cameracaptured` pid 57，探针 pid 48。
- `05:44:15.289 plug-in loaded`、`probe layout-state hook installed`、`provider start rc=0`。
- 探针 05:45:44：`probe layout-state handler wrapped` → `probe layout-state: app 1->2` → `captureSession_updateRunningCondition … bg:0 … shouldRun:1` → `Idle -> Starting Running` → `05:45:44.409 MarbleCamera: stream start` → `05:45:44.411 MarbleCamera: frames=1 dropped=0 mode=1920x1080`。
- `05:45:46.350 FigCaptureFrameCounter First frame!`（`BWMultiStreamCameraSourceNode 'Front Camera' (PrimaryScaler)` 与 `Video Data Remote Queue Sink`）；`BWRemoteQueueSinkNode … Received first video buffer`；`Starting Running -> Running (1994.6ms)`；探针 `SessionDidStartRunningNotification`、`startRunning returned`。
- `05:45:54.398` Remote Queue Sink `Total frames 37, interval frames 37, fps 30`；`05:45:56.349` source node `Total frames 41, fps 30.76`。**帧流到客户端 sink，30 fps。**
- 非致命错误（记录在案，未证伪其影响）：`MultipleOutputSupportEnable (err=-12787)`、`VideoOutputHandlers (err=-12780)`×6、`MemoryPoolID (err=-12787)`、`sensorIDDictionary != NULL`（BWFigVideoCaptureDevice.m:2680）、`(portType && sensorIDString)`（BWFigCaptureStream.m:782）、`FigCaptureCameraParameters success`、`FigSharedMemPool "hdr"` + `FigRemoteOperation err=-12786`（05:45:57 起，探针退出后）。
- **探针 0 帧的直接原因（决定性）**：`05:45:46.360 kernel [com.apple.sandbox.reporting:violation] System Policy: marble-probe(48) deny(1) iokit-open-user-client IOSurfaceRootUserClient` → `IOUC IOSurfaceRootUserClient failed MACF in process pid 48, marble-probe` → 探针 `FigRemoteQueue Fig assert: "surface" at bail (FigRemoteQueue.c:1172)`；`capture: session frames=0 running=1 interrupted=0`、`FigCaptureFrameCounter … Total frames 0`。
- 附：`com.apple.camera`（pid 332）本 boot 也建了会话（`Foregrounded`、`bg:0`、`shouldRun:1`），但 `05:45:29.179 captureSession_commitInflightConfiguration: no configuration to commit, we must have coalesced because new configurations came too fast` → `Fig assert: "storage->bwGraph.graph" at bail (FigCaptureSession.m:10457)` → `Error (-12780) is fatal` → `DidStopRunning`，pid 332 随后退出。**独立问题，尚未处理。**

### 12.2 静态定位（22H384 `kernel.macho`）

- `is_io_service_open_extended` `0xfffffff008500754`：先 `bl 0xfffffff0084ffbf0`（本仓 `native_sandbox_grant(service)`，读 provider 的 `NativeSandboxGrantProcess` 逗号列表/`*`，与 `proc_selfname` 比对，见 `patches/xnu-11417/arm64e.patch` IOUserClient.cpp 段），命中才跳过 `mac_iokit_check_open_service` `0xfffffff00857f5fc`（调用点 `0xfffffff008500848`）与 `mac_iokit_check_open` `0xfffffff00857f810`（调用点 `0xfffffff008501058`，失败打印 `IOUC %s failed MACF in process %s`）。
- `IOSurfaceRoot` 服务没有该属性 → 探针 open 走 sandbox → System Policy 拒。`diagnostics ioregistry --ioclass IOSurfaceRoot`：class `IOSurfaceRoot`（`com.apple.iokit.IOSurface`，`IOMatchedAtBoot=true`）；注册表名 **`IOCoreSurfaceRoot`**（`--name IOCoreSurfaceRoot` 命中，`--name IOSurfaceRoot` 为 null）。

### 12.3 p0-di 改动

`package/MarbleCameraIos.cpp`（sha256 `ad53906e3bc06bbe3169e1f2c88e1ac8385f49545796a398ffd4f667f1451a90`）匿名命名空间新增：

```cpp
bool grantSurfaceRoot() {
    OSDictionary *matching = IOService::nameMatching("IOCoreSurfaceRoot");
    IOService *surface = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
    if (matching) matching->release();
    if (!surface) return false;
    bool granted = surface->setProperty("NativeSandboxGrantProcess", "cameracaptured,mediaserverd,marble-probe");
    surface->release();
    return granted;
}
```

`marble_camera_commit()` 发布两个相机服务后调用：`kprintf("[cam] ios: AppleH6CamIn published%s\n", grantSurfaceRoot() ? ", surface grant" : ", surface grant missing");`。不改 XNU 源码补丁；不改 boot_args（967 B 与 p0-dh 全同）；相机运行时仍 `camera-p0dh`（插件 cdhash `52798053…`，未改）。

### 12.4 p0-di 产物（已构建+打包，未刷写）

`$NM/kernel-p0di/`（内核构建）、`$NM/pack-roots/p0di-root/`（= p0dc-root 的 kernel 文件替换为 kernel-p0di + gpu 符号链接 `p0-cam-bt`）、`$NM/p0-di/persistent/assets/`：

| 文件 | sha256 |
|---|---|
| `kernel.fileset.macho` / `kernel.macho` | `88a98a3244c1b890026f22704a82959587ad87208dfc748afb316e086ed7f78a`（`strings` 含 `surface grant`） |
| `kernel.native.macho` | `002d11793f1525c935de1d442056c8c31735120c09e3ece851eb5a0671f61e63` |
| `KernelSeed.bin` | `828ed2b1d5271867c44f78cfdb4c1edda4deed048552a81870752d4acbffa145` |
| `root_manifest.bin` | `9b43b917c3275a46043787166a6cc5d8a7753b34f65cd6fb350e97f721679029` |
| `kernel-update.sparse` | `bc1ca9924beb4ff739534eb25a2934b3e71205650dbfa5e60605e372c8cd10d7`（73,261,120 B） |
| `marble_persistent_boot.img` | `694d0dd74283feb22434c7e77c1add18d90d268256674835598318493fd4b0c3` |
| `volume.img` | `4e3e12cbadc75b48687720ec8970ae345fa750c4d263ea2f34c103d84d625779` |
| `firmware.bin` | `23116fabb9a5d3340688896384f121459e04dadc27dd1b650064795fbcd70651` |
| `merged.gpuaddon` | `25f837de615ce06404eef56a2f8f5ea8e81320cdc3ac8233f03a4ac18cf22d26`（不变） |
| `stage/EFI/UniXNU/Payloads/DarwinBoot.efi` | `1b404181387394c36f6eae75d6136ebb608d69317340d47ce8dcc2a091e10fda` |
| `stage/EFI/UniXNU/Payloads/kernel.macho.adt` | `6a7d1cf2…`（不变） |
| `stage/EFI/UniXNU/Payloads/kernel.macho.trustcache` | `36e91323…`（不变） |

`root_manifest.bin` 的 RTC 24 B `[1024:1048]` 写回 p0-dh 的 `4d42525443414c31c76e0f66000000003891f099ffffffff` 并重算头 SHA；同法复算 p0-dh 得 `cb3fb93f…` / sparse `5faba67a…` 与记录一致。`persistent-boot.json` 中 boot_args 与 p0-dh 全同（967 B）。

### 12.5 刷写（等设备进 fastboot 后执行）

```bash
source /Volumes/Untitled/marble/FOX/env.sh
NM=/Volumes/Untitled/marble/FOX/outputs/UniXNU_marble/ios18-port/native-metal
fastboot -s b8b252c5 flash unixnu  $NM/p0-di/persistent/assets/kernel-update.sparse
fastboot -s b8b252c5 flash boot_b $NM/p0-di/persistent/assets/marble_persistent_boot.img
fastboot -s b8b252c5 --set-active=b
fastboot -s b8b252c5 boot      $NM/p0-di/persistent/assets/marble_persistent_boot.img
```

### 12.6 验收

1. kernel log：`[cam] ios: AppleH6CamIn published, surface grant`。
2. 探针运行后 cameracaptured：`app 1->2`、`shouldRun:1`、`DidStartRunning`、`First frame!`（与 p0-dh 相同）之外，**不再**出现 `System Policy: marble-probe(…) deny(1) iokit-open-user-client IOSurfaceRootUserClient`、`IOUC IOSurfaceRootUserClient failed MACF`、`FigRemoteQueue Fig assert: "surface"`。
3. 探针日志：`capture: frame 1` / `frame 2` / `frame 3` … `capture: session frames=N`（N>0）。
4. 若仍报 `failed MACF`：确认 property 是否真的落在 `IOSurfaceRoot` 实例（`diagnostics ioregistry --ioclass IOSurfaceRoot` 是否出现 `NativeSandboxGrantProcess`），或 `is_io_service_open_extended` 的 service 实参是否是另一个对象。

### 12.7 当前阻塞

设备运行 p0-dh iOS（Apple USB），`fastboot devices` 为空；系统规则禁止重启/关机。需用户实体按键把设备切到引导加载器 fastboot（八核运行时唯一入口，docs/DEBUG.md 第 98 行）。刷完 p0-di 后按 12.6 验证；随后再查 `com.apple.camera` 的 `bwGraph.graph`（-12780）问题。

## 13. 2026-12-18 22:40 CST — p0-di 真机验证：相机测试图链路端到端闭环（探针 604 帧 / 30 fps）

### 13.1 刷写与启动

`fastboot -s b8b252c5 flash unixnu p0-di/.../kernel-update.sparse` → `flash boot_b marble_persistent_boot.img` → `--set-active=b` → `fastboot boot`。约 10 s 后 Apple USB 枚举（`00008020-9C4E7B1A2D3F5E61`，22H384，8 核，`cameracaptured` pid 57，探针 pid 48）。日志：`/tmp/p0di2.logarchive`（`log show … > /tmp/p0di2_show.txt`，20,401,654 行，本 boot 设备时钟 06:21–06:25）；`/tmp/p0di.logarchive` 仅采到 06:21:46（错过探针 06:22:43 触发，留作对照）。

### 13.2 已证实的验收点

- `06:22:22.064 kernel [cam] ios: AppleH6CamIn published, surface grant`
- `diagnostics ioregistry --ioclass IOSurfaceRoot` 返回 `"NativeSandboxGrantProcess": "cameracaptured,mediaserverd,marble-probe"`。
- `06:22:43.581 probe layout-state handler wrapped` → `probe layout-state: app 1->2` → `06:22:43.599 captureSession_updateRunningCondition … bg:0 … shouldRun:1` → `captureSession_startRunningInternal: sessionShouldRun: 1` → `Idle -> Starting Running`。
- `06:22:43.681 FigCaptureFrameCounter First frame!`（source node + `Video Data Remote Queue Sink`）；`06:22:43.702 marble-probe FigCaptureFrameCounter First frame!`（`Marble Camera Test Pattern -> AVCaptureVideoDataOutput`）。
- `06:22:43.703/.713/.746 capture: frame 1/2/3`；`06:22:46.983 frame 100`；`06:22:50.316 frame 200`；`06:22:53.646 frame 300`；`06:22:56.983 frame 400`；`06:23:00.316 frame 500`；`06:23:03.649 frame 600`；`06:23:03.815 probe capture: session frames=604 running=1 interrupted=0`（20.11 s → 30.0 fps）。
- 本 boot 日志中 `IOSurfaceRootUserClient`、`FigRemoteQueue`、`failed MACF`(marble-probe) 出现 **0** 次（p0-dh 的 System Policy deny → MACF → FigRemoteQueue "surface" 链路消失）。
- 探针其余阶段照常：`hid0..4`、`motion accel=0 gyro=1 mag=0`、`avcapture video devices=0 auth=3`。

### 13.3 仍在的非致命日志（照录，不掩盖）

`MultipleOutputSupportEnable (err=-12787)`、`VideoOutputHandlers (err=-12780)`×6、`MemoryPoolID (err=-12787)`、`sensorIDDictionary != NULL`（BWFigVideoCaptureDevice.m:2680）、`(portType && sensorIDString)`（BWFigVideoCaptureStream.m:782）、`CMIOExtensionFigCaptureStream: "! stream->streaming"`（06:23:03.848，探针退出停流）、`FigCaptureSession "( storage && ! storage->invalid )"`（06:23:03.856）、`FigCaptureDevice _setProperty failed`（06:23:03.851）。本 boot 未出现 `com.apple.camera` 会话。

### 13.4 下一步

1. `com.apple.camera` 的 `bwGraph.graph`（-12780）：p0-dh 里 `captureSession_SetConfiguration` 后立即 `ConfigurationDidBecomeLive`、没有任何 `captureSession_buildGraphWithConfiguration`；`StartRunning` 时 `captureSession_commitInflightConfiguration: no configuration to commit, we must have coalesced because new configurations came too fast` → `captureSession_startGraph` 断言 `storage->bwGraph.graph`。静态查 FigCaptureSession.m:10457 附近与 `captureSession_SetConfiguration`/`captureSession_commitInflightConfiguration` 的 defer 条件。
2. 内部传感器（APPS 侧 FastRPC listener / sensorspd）与真实相机硬件（OV64B40/S5K3P9SP04/IMX355/GC02M1 + CCI/CSIPHY/CSID/IFE）：继续对照 UniXNU 官方/其他机型仓（本地：`work/UniXNU` 官方、`downloads/UniXNU-sheng-ref`、`refs/UniXNU-nuwa`、`refs/UniXNU-whyred`、`refs/UniXNU-sm7475-common`）。
3. 热/卡顿/显示遗留、基带。

## 14. 2026-12-18 22:55 CST — Camera.app 真实启动失败根因（p0-di 上 DVT launch 复现）：没有内置后置相机设备

- 设备在 p0-di iOS；`pymobiledevice3 developer dvt launch com.apple.camera` 拉起 pid 559（06:43:31 设备时钟，Foreground）。日志 `/tmp/p0di3.logarchive`（采集在 launch 瞬间断）、`/tmp/p0di4.logarchive`（`log show ... > /tmp/p0di4_show.txt`）。
- 过程：06:43:31.442 `Re-using prewarming session for com.apple.camera`（0x13d420000，旧 pid 340）→ `Detached -> Attached`、`clientType: Application`、`bg:1`；06:43:31.755 `captureSession_SetConfiguration ... ID 1` → `Notifications disabled, dropping ConfigurationDidBecomeLive notification`；06:43:31.786–811 Camera：`Failed to get device from ... AVCaptureDeviceTypeBuiltInTripleCamera ... position:1`、`... BuiltInWideAngleCamera ... position:1`、`Failed to find device BackTriple for mode Photo. Falling back to BackWide`、`Failed to find device BackWide ...`、`Attempting to configure a mode with out a preset or device format!`、`AVCaptureDeviceInput initWithDevice: (null) failed (-11814)`、`Attempting to use an unsupported session preset AVCaptureSessionPresetInputPriority on device (null)`；06:43:31.848 `NSInvalidArgumentException ... -[__NSPlaceholderArray initWithObjects:count:]: attempt to insert nil object from objects[0]`，pid 559 退出。
- 对照 p0-dh 05:45:29 Camera pid 332（fresh session）：同样找不到后置内置设备，随后 `commitInflightConfiguration: no configuration to commit … coalesced` → `Fig assert: "storage->bwGraph.graph"`（FigCaptureSession.m:10457）→ `-12780 fatal` → `DidStopRunning`。
- 共同起点：我们的 H6ISP CMIOExtension 设备在 AVCaptureDevice 里是 `AVCaptureDeviceTypeExternal`、`pos=0`（探针 `probe capture: dev type=AVCaptureDeviceTypeExternal pos=0 connected=1 video=1`）。Camera.app 的 Photo 默认设备查询只要 built-in（Triple/WideAngle，position:1）。
- 未做/下一步：静态查 CMCapture 对 CMIOExtension 设备的 deviceType/position 赋值路径（`-[BWFigCaptureDeviceVendor _updateCMIOExtensionDevices]` 0x1a6d6860c、`CMIOExtensionFigCaptureDeviceCreateInternal` 0x1a6e2dae4、`cmioefcd_cmioExtensionPropertyForDevicePropertyKey` 0x1a6e2ed20），确认能否把该设备对外表现为内置后置（或 Camera.app 是否根本不接受 External 设备）。p0-di 探针链路（604 帧）不受影响。

### 14.1 追加（静态）：AVCaptureFigVideoDevice 的 deviceType / position 映射

- `-[AVCaptureFigVideoDevice deviceType]`（AVFCapture `0x1a272bd24`）读 FigCaptureSource 属性 `kFigCaptureSourceAttributeKey_DeviceType` 的整数值，跳表 2..20 映射到 AVCaptureDeviceType（CFString 在 __AUTH_CONST，经 chained fixup 0x180000000+low36 解析）：
  2/11 `BuiltInWideAngleCamera`；3 `BuiltInTelephotoCamera`；4 `BuiltInDualCamera`；6/12 `BuiltInTrueDepthCamera`；7 `BuiltInUltraWideCamera`；8 `BuiltInDualWideCamera`；9 `BuiltInTripleCamera`；10 `BuiltInTimeOfFlightCamera`；13 `BuiltInLiDARDepthCamera`；14 `DeskViewCamera`；15 `External`；16 `ContinuityCamera`；17/18 `BuiltInWideAngleMetadataCamera`；19 `BuiltInUltraWideAngleMetadataCamera`；20 `BuiltInInfraredMetadataCamera`；其它走 default（0x1f1e8d950 对象，Unknown）。
- `-[AVCaptureFigVideoDevice position]` 直接返回 ivar（`0x1a2738618`），在 `_initWithFigCaptureSource:` 时由 `figCaptureSourcePosition`（`0x1a274d7e0`，读属性 `Position`）填充。
- Camera[559] 只查询 `BuiltInTripleCamera`/`BuiltInWideAngleCamera`，`position:1`（后置）。因此要让 Camera.app 认到测试图相机，source 必须报告 DeviceType=2（或 9）且 Position=1（Back）；CMIOExtension 设备当前是 15（External）、pos 0。

### 14.2 追加（静态）：source 序列化路径（deviceType 属性从哪里发给客户端）

- `captureSourceServer_createSerializedSource`（`0x1a6bd3f3c`）按客户端请求把 cameracaptured 的 FigCaptureSource 序列化成 source info dict：`0x1a6bd4070..0x1a6bd4078` 取 `kFigCaptureSourceAttributeKey_DeviceType`（槽 `0x1e7b4e3e0`）后转整数 `w24`；`0x1a6bd4094: sub w8,w24,#0xf; cmp w8,#2; cset w24,lo` 得“15/16（External/Continuity）”标志并合入 `w25`（`0x1a6bd411c orr w25,w24,w23`）；`0x1a6bd40f0` 另读一个属性槽 `0x1e7b4e8e8`（未定名，值为集合，随后被遍历）。
- 调用者只有 `captureSourceServer_handleCopySourcesMessage`（`0x1a6c38568`）和 `captureSourceServer_handleCopyProxySourceMessage`（`0x1a6f03800`）。
- 客户端侧 `FigVideoCaptureSourceCreateWithSourceInfo` 的唯一调用者是 `FigCaptureSourceCopySourcesForClientAuditToken`（`0x1a6c5fb7c`）——即每个客户端查询 sources 时在 cameracaptured 里由序列化字典重建 FigVideoCaptureSource，AVCaptureFigVideoDevice 再从这些 source 的 attributes 读 DeviceType/Position。
- 结论：要让 Camera.app 看到内置后置相机，可改的层面在 cameracaptured 的 source attributes（source 创建时或 `captureSourceServer_createSerializedSource` 序列化时把 DeviceType=2、Position=1）；尚未实现 hook，下一步先在 cameracaptured 里定位 source attributes 字典的创建点（CMIOExtension 设备转 source 的路径）。

## 15. 2026-12-19 00:05 CST — p0-dj 候选（未上机）：source-info 伪装内置后置广角

**改动（唯一）**：`package/MarbleCamera/MarbleCameraProvider.m` sha256 `3f7b42ef3fe5b72647dc9e639d0c088a6f5f85fa0d5f51a66709702ddde26f3c`，新增 `mbc_source_info_install()`（`mbc_plugin_load` 里紧跟 `mbc_probe_background_install()` 调用）：
- swizzle `FigCaptureSourceBackings` 的 `-addSourceInfoDictionaries:` / `-removeSourceInfoDictionaries:` / `-updateSourceInfoDictionariesWithEntriesByDeviceIDs:` / `-initWithSourceInfoDictionaries:commonSettings:hevcSettings:h264Settings:` / `-sourceInfoDictionaries`；
- 对传入/取出的 source info 树（NSArray/NSDictionary 递归）中 `DeviceType` 为 NSNumber 15（External）的字典，复制成可变字典并改 `DeviceType=2`（BuiltInWideAngleCamera）、`Position=1`（Back），其余字段不动；首次生效打 kernel 日志 `source-info fake built-in back (DeviceType 15->2, Position->1)`，安装打 `source-info hook installed`。
- 依据：§14.1/§14.2（AVCaptureFigVideoDevice.deviceType/position 读 source 属性 DeviceType/Position；cameracaptured 的 `FigCaptureSourceBackings` 维护 `sourceInfoDictionaries`，客户端源重建走它）。
- 预期效果：Camera.app 的 `defaultDeviceWithDeviceType:BuiltInWideAngleCamera position:1` 能拿到测试图设备；风险：CMCapture/AVFoundation 可能按内置相机走更多属性/管线假设，可能出现新 assert，需真机验证。

**构建**
- `python3 scripts/build_marble_camera.py --output $NM/camera-p0dj --probe-base-cache $NM/bluetooth-p0cb/xpc/launchd.plist` → `$NM/camera-p0dj`；report.json cdhashes `b75fa0b57c5f200e712bb6ee162b477397cfab53`(plugin) / `f9aff3d9…`(probe) / `bc366f2c…`(launchd cache)；plugin sha256 `49da011037ba9eee30d5d76c11fa9af46246a0565dfcc111e47c9ae26ba5cefe`。
- pack 命令同 §6，替换 `--assets $NM/p0-dj/persistent/assets --camera-runtime $NM/camera-p0dj`，`--firmware-binaries` 用 `$NM/p0-dc-uefi/Build/MarbleBoot/RELEASE_CLANGPDB/AARCH64`（注意：不是 fastboot 二进制；之前 §? 写的 FB 变量有误）。
- 打包后写回 RTC 24B `[1024:1048]=4d42525443414c31c76e0f66000000003891f099ffffffff` 并重算 `root_manifest[4064:]=sha256(header[:4064])`；按 install_ios18_ufs.py boot 逻辑重建 sparse。

**p0-dj 产物 SHA-256**（`$NM/p0-dj/persistent/assets/`）
- kernel.macho `1752b92ee221fc6b09acbfae02b467371e6c2dbcb4ed0cc971c8eb6feb52fe2f`（与 p0-di 同）
- KernelSeed.bin `cf72357a42d0d5209c5306e63a852ef75bb9fcb86f62b024a849bdd0d3a15612`
- root_manifest.bin `cb3fb93fab2e04e9f4853fd11d04ba0be7fba5dcb31bc14ddcdf7dab984da6bf`
- kernel-update.sparse `5faba67a7d44375544b77e61790f03b4e92c72a003d6a6275f3376919af0dd0a`（73,261,120 B）
- volume.img `285b1ca9779246377b63502d18ffeade449c4426b272b45c0af2470c7367779c`（p0-di 为 4e3e12cb…）
- merged.gpuaddon `ab79652061ef3cbdd495f35268d7c321875cbcfe50b425307deef14c30d6cc2f`
- marble_persistent_boot.img `787f2f4caf6a83bce3309c0ecb2cd5b75750d12c2aecacfc71914f40faa8f67a`
- 待刷（设备现跑 p0-di，需要 fastboot）：`fastboot -s b8b252c5 flash unixnu <sparse>` → `flash boot_b <img>` → `--set-active=b` → `fastboot boot <img>`。

## 16. 2026-12-19 00:05 CST — p0-dj 真机验证（部分通过）：source-info 伪装生效；Camera.app 认到设备并加入会话；卡点转到 CameraUI 快门渲染的 Metal 库加载

### 16.1 刷写与启动

- 设备在 fastboot（`b8b252c5`，slot b）。`fastboot flash unixnu p0-dj/.../kernel-update.sparse`（OKAY 1.69 s）→ `flash boot_b marble_persistent_boot.img`（OKAY 1.97 s）→ `--set-active=b` → `fastboot boot marble_persistent_boot.img`（OKAY 1.68 s，host 23:53:25）。
- host 23:54:16（约 40 s 后）Apple USB 枚举：usbmux `00008020-9C4E7B1A2D3F5E61`，`iPhone16,2`，18.7.11 22H384。设备时钟：boot ~07:53:5x。
- 日志：`/tmp/p0dj.logarchive` → `/tmp/p0dj_show.txt`（20,928,302 行，设备时钟截到 07:54:24）；`/tmp/p0dj2.logarchive` → `/tmp/p0dj2_show.txt`（21,094,512 行，到 07:59:xx）。crash：`/tmp/Camera-2026-12-18-075810.ips/Camera-2026-12-18-075810.ips`（另有 `Camera-2026-12-18-080122.ips`）。

### 16.2 本 boot 关键证据（设备时钟）

- 07:53:52.525–529 cameracaptured `(H6ISP.mediacapture)`：`MarbleCamera: plug-in loaded, vendor 0, marker 1` / `probe layout-state hook installed` / **`source-info hook installed`**；07:53:52.587 kernel `[cam] ios: provider start rc=0`。
- 07:54:42.110 kernel `[cam] ios: source-info fake built-in back (DeviceType 15->2, Position->1)`（cameracaptured 同名 os_log）——`FigCaptureSourceBackings` swizzle 命中并把 External source info 改写成 DeviceType=2/Position=1。
- 07:54:42.188 起多次 `AVCaptureFigVideoDevice _defaultDeviceWithDeviceType:...`（Camera[311] 于 07:54:42 已启动）。
- 07:58:03 host `developer dvt launch com.apple.camera` → pid 384；07:58:06.596–597 Camera `AVCaptureSession _buildAndRunGraph: New fcs config(1)` → cameracaptured `captureSession_SetConfiguration ... ID 1`（`Notifications disabled, dropping ConfigurationDidBecomeLive`，prewarmed session）。
- 07:58:06.626 Camera `Failed to get device ... BuiltInTripleCamera ... position:1` → `Failed to find device BackTriple for mode Photo. Falling back to BackWide`（**BackWide 成功**，本次不再有 `Failed to find device BackWide`）。
- 07:58:06.647 `-[AVCaptureSession addInput:] <AVCaptureDeviceInput: 0x10e287f80 [Marble Camera Test Pattern]>`；随后 `setSessionPreset:AVCaptureSessionPresetPhoto`、`addOutput AVCapturePhotoOutput(0x10e354e20) / AVCaptureVideoThumbnailOutput(0x10e355a80) / AVCaptureMetadataOutput(0x10e355ac0)`、`AVCapturePhotoOutput setLivePhotoCaptureSuspended: 0`、`AVCaptureFigVideoDevice _setActiveVideoMin/MaxFrameDurationInternal: 1/30`。
- 07:58:06.672 `Camera[384:15d7] [org.unixnu.nativemetal:driver] nmv2-err #0: driver error -5: MTLBinaryArchive is unsupported`；`[com.apple.camera:Camera] Couldn't load pre-compiled metal library file: ShutterLiquid.metallib`。
- 07:58:06.682 `*** Terminating app due to uncaught exception 'NSInvalidArgumentException' ... -[__NSPlaceholderArray initWithObjects:count:]: attempt to insert nil object from objects[0]`；`MarbleUI: Camera[384] exit namespace=2 code=6 pc=1ecec01dc`。
- 崩溃栈（thread 0 main）：`__NSPlaceholderArray initWithObjects:count:` ← `+[NSArray arrayWithObjects:count:]` ← `CameraUI 0x1dfa38 -[CAMLiquidShutterRenderer initWithDevice:commandQueue:pixelFormat:]` ← `0x1d6c18 -[CAMDynamicShutterControl initWithMetalDevice:commandQueue:layoutStyle:]` ← `0x1d6a24 -[CAMDynamicShutterControl initWithMetalDevice:commandQueue:]` ← `0x57bb8 -[CAMFullscreenViewfinder initWithMetalContext:useCreativeCameraControls:]` ← `0xc110 -[CAMViewfinderViewController loadView]` ← `CAMApplicationDelegate application:didFinishLaunchingWithOptions:`。
- 结论：相机设备/source 伪装这条线已打通到“Camera.app 建会话、加输入输出”；当前 Crash 是 CameraUI 的 LiquidShutter 渲染器在 Metal 侧拿 nil（预编译 metallib `ShutterLiquid.metallib` 加载失败，`MTLBinaryArchive is unsupported` / driver -5），与相机设备无关。

### 16.3 已核对资料（供后续继续）

- 22H384 `CMCapture`（`/Volumes/Untitled/marble/FOX/cache/dsc22H384/System/Library/PrivateFrameworks/CMCapture.framework/CMCapture`，__TEXT vmaddr 0x1a6bcb000）：
  - `[-BWFigCaptureDeviceVendor _updateCMIOExtensionDevices]` 0x1a6d6860c；`CMIOExtensionFigCaptureDeviceCreateInternal` 0x1a6e2dae4；`cmioefcd_cmioExtensionPropertyForDevicePropertyKey` 0x1a6e2ed20；`cmioefcd_devicePropertyKeyForCMIOExtensionProperty` block 0x1a6e2f72c。
  - `FigCaptureSourceBackings` 方法：`-sourceInfoDictionaries` 0x1a6c61810、`-addSourceInfoDictionaries:` 0x1a6d65e28、`-removeSourceInfoDictionaries:` 0x1a6e18250、`-updateSourceInfoDictionariesWithEntriesByDeviceIDs:` 0x1a6fd7aa8、`initWithSourceInfoDictionaries:commonSettings:hevcSettings:h264Settings:` 0x1a6d65d74。
  - `captureSourceServer_createSerializedSource` 0x1a6bd3f3c（读 `kFigCaptureSourceAttributeKey_DeviceType` 槽 0x1e7b4e3e0 → int；`(type-15)<2` external 标志 @0x1a6bd4094）；调用者 `captureSourceServer_handleCopySourcesMessage` 0x1a6c38568 / `handleCopyProxySourceMessage` 0x1a6f03800；`FigVideoCaptureSourceCreateWithSourceInfo` 0x1a6bfbe04 唯一调用者 `FigCaptureSourceCopySourcesForClientAuditToken` 0x1a6c5fb7c。
  - 属性键：`_kFigCaptureSourceAttributeKey_Position` 槽 0x1e7b4e3d8、`_DeviceType` 0x1e7b4e3e0、`_SourceType` 0x1e7b4e3e8；`_kFigCaptureSourceProperty_Formats` 0x1e7b4e8e8。
  - 22H384 `AVFCapture`（`/Volumes/.../dsc22H384/System/Library/PrivateFrameworks/AVFCapture.framework/AVFCapture`）：`-[AVCaptureFigVideoDevice deviceType]` 0x1a272bd24（跳表 2..20 → AVCaptureDeviceType：2/11 BuiltInWideAngle、7 UltraWide、8 DualWide、9 Triple、10 ToF、13 LiDAR、14 DeskView、15 External、16 Continuity、17/18 WideAngleMetadata、19 UltraWideMetadata、20 InfraredMetadata）；`-[AVCaptureFigVideoDevice position]` 0x1a2738618；`figCaptureSourcePosition` 0x1a274d7e0（读 Position 属性）。
  - `CoreMediaIO`（dsc22H384）可用 CMIOExtension 设备属性：Model/Manufacturer/TransportType/Hidden/ReadyToUnhide/RapportDeviceUniqueID/SpecialDeviceType 等；CMCapture 侧只见 `CMIOExtensionPropertyDeviceHidden` / `DeviceReadyToUnhide` / `RapportDeviceUniqueID` 字符串。
- 其他仓库对照（前面轮次）：`UniXNU-sheng-ref` 的 `QcomGlink.c/QcomQrtr.c/ShengQrtr.c/AdspFirmware.c/AdspProbe.cpp` 与 `package/MarbleQrtr.c/MarbleAdsp*` 同源（含 `msm/adsp/sensor_pd`(74) locator）；`sheng-ref / nuwa / whyred / sm7475-common` 均无 FastRPC listener、相机硬件或传感器实现。
- 前序文档：本文件 §14.1/§14.2（枚举、序列化路径）、§15（p0-dj 改动与构建）；`docs/verification-index.md` 2026-12-19 00:05 节。

### 16.4 当前卡点（按优先级）

1. **CameraUI LiquidShutter Metal 崩溃**：`CAMLiquidShutterRenderer initWithDevice:commandQueue:pixelFormat:` 里 `[NSArray arrayWithObjects:count:]` 收到 nil 对象；前置日志 `nmv2-err #0: driver error -5: MTLBinaryArchive is unsupported`、`Couldn't load pre-compiled metal library file: ShutterLiquid.metallib`。需查 native-metal（Mesa/Adreno v115）对 `-[MTLDevice newLibraryWithURL:]` / `newDefaultLibraryWithBundle:` / `MTLBinaryArchive` 的支持：是返回 nil 还是拿不到函数；以及 CameraUI 引用的 ShutterLiquid.metallib 在设备 rootfs 是否存在/可否加载（可对照 p0-di 之前 `pipeline library -5`、`prepare_submit_ibs rc=-2` 的已有问题一并处理）。
2. **相机 pipeline 本体其他遗留日志**（p0-di/p0-dh 已有）：`MultipleOutputSupportEnable -12787`、`VideoOutputHandlers -12780`、`MemoryPoolID -12787`、`sensorIDDictionary != NULL`、`portType && sensorIDString`；p0-dj 上 Camera.app 建会话后未走到 StartRunning 就崩，需 Metal 修好后复测 `captureSession_StartRunning` / `bwGraph`。
3. 内部传感器（APPS 侧 FastRPC listener / sensorspd）、真实相机硬件（OV64B40/S5K3P9SP04/IMX355/GC02M1 + CCI/CSIPHY/CSID/IFE）、基带、发热/卡顿/显示遗留（`MTLBinaryArchive unsupported` 与 1 同源）均未动。

   - 补充定位（同轮静态核对）：`nmv2-err`/`MTLBinaryArchive is unsupported` 来自 `NativeAdrenoMetal.bundle`（`native-metal/userspace/NativeAdrenoMetal.map` rev `ecf9eff2-dirty 4462109-dirty`）：`-[NMV2BinaryArchive addComputePipelineFunctionsWithDescriptor:error:]` / `addRenderPipelineFunctionsWithDescriptor:` / `addFunctionWithDescriptor:library:error:` / `serializeToURL:error:` 都是 0x48 字节桩，返回错误串 `MTLBinaryArchive is unsupported`；`-[NMV2DeviceMethods newBinaryArchiveWithDescriptor:error:]` 0x0017E8AC 同类占位。dsc22H384 里未见 `ShutterLiquid.metallib` 独立文件（应在 CameraUI 的 metallib 资源/ bundle 里）。下一步先反汇编 CameraUI `CAMLiquidShutterRenderer` 0x1dfa38 附近，确认是调 `newLibraryWithURL:` 还是 `newBinaryArchiveWithDescriptor:` / `newDefaultLibraryWithBundle:`，判断 nil 是库没找到还是 BinaryArchive 桩导致。

### 16.5 p0-dj 产物 SHA-256（已刷）

同 §15：sparse `5faba67a…`、boot img `787f2f4c…`、volume.img `285b1ca9…`、plugin cdhash `b75fa0b5…`、source `3f7b42ef…`。

### 16.6 复测命令

```bash
PB=/Volumes/Untitled/marble/FOX/tools/marble-build/venv/bin/pymobiledevice3
$PB --no-color developer dvt launch com.apple.camera
$PB --no-color crash ls | grep -i camera
$PB --no-color crash pull Camera-<time>.ips   # 产出同名目录
# 日志 grep 关键点：source-info fake / addInput / ShutterLiquid / MTLBinaryArchive / CAMLiquidShutterRenderer
```
