# HANDOFF 2026-12-19 — 静态推进报告（传感器 / 温控 / 发热 / 显示 / 相机 / 官网对照）

> 本轮只做静态分析与静态修复，不做设备写入。设备状态：8 核官方 Apple USB 基线（`p0-dj`）已于 02:42 真机验证通过（usbmux 枚举 `iPhone16,2`，iOS 18.7.11）。debug USB（firmware 持有）暂停。
> 机读问题清单与逐条证据见 [CURRENT-ISSUES.md](CURRENT-ISSUES.md) 的 2026-12-19 各节。本文件是汇总与交接入口。

## 0. 结论一览

| 方向 | 状态 | 静态能完成的 | 阻塞（需要什么才能继续） |
| --- | --- | --- | --- |
| 温控 TSENS | 数据层完成 | 寄存器解码（复用 sheng 已测算术）、marble 区名映射（32 个引用）、trip 点、主机测试通过 | 内核端 probe（读寄存器、接 uplow/critical 中断）需真机验证寄存器读数 |
| 环境光 ALS | 未接通 | 确认消费端完整、断点在 `ambient_sensor` 硬编码 0 与生产端缺失 | SLPI 的 ALS 事件数据格式（float32/整数、单位）无协议依据；SUID 查询 `n=0` |
| 接近 proximity | 未接通 | 仅 survey 名，确认无消费与生产 | 同 ALS：数据格式无依据 |
| 运动 motion | 加速度计有路径，陀螺/磁力无 | 加速度计路径已审计；陀螺/磁力端口号需 SLPI 服务表 | 端口表无仓库依据，不能编造；SUID 返回问题 |
| 指纹 | 硬件描述完整，驱动无 | 更正：DTS 有 `fpc,fpc1020`/`goodix,fingerprint`/`xiaomi-fingerprint`，两颗共用 GPIO | 芯片身份需真机探测；成熟参考无 fpc/goodix 驱动 |
| 发热 | 根因结构已定位 | 无 binary archive 缓存（每次编译）；翻页 `IOSleep(1)` 轮询；无 governor | 需唤醒计数/功耗数据定量；governor 写回频率需真机 |
| 卡顿 | 机制已定位 | 锁内 flip 超时 1 s；无 pipeline 缓存 | 超时参数需耗时测量后再定 |
| 显示 | 生命周期风险已定位 | `failed` 仅 restore 可清除；超时不撤销 slot；刷新策略与官网一致（vsync=120） | 固件是否真会卡住需真机 |
| 相机快门 | metallib 修复静态完成 | thin Mach-O 加载修复（NativeMetal worktree 补丁）+ 回归测试 + 真实文件验证 | 设备上 CameraUI 是否使用该库并不再崩溃，需真机 |
| MTLBinaryArchive | 已纠正 | 反汇编确认 CameraUI 容忍 nil，不是崩溃原因 | 真实缓存实现（性能项）需真机，Contract 7 禁止伪造 |
| 官网对照 | 部分完成 | boot args 格式与长度（≤1000 字节，实测合规）；参数读取核对；display/power 章节对照 | 43 个板级参数未写入设备文档（需补）；1 个死参数 `sheng-fb-bgra` 待下次打包删除 |

## 1. 温控（TSENS）

- 参考：`downloads/UniXNU-sheng-ref`（SM8550）的 `ThermalProbe.h` 与 `tests/thermal_host.c`。上游 UniXNU 与其他机型仓库无 TSENS 驱动。
- 复用：tsens-v2 状态字解码（温度 bits 11:0、有效位 21、阈值 16–20）、SROT 控制字 enable、分组取最热、格式化。与 marble DT 的 `qcom,tsens-v2` 布局一致。
- 不复用：sheng 的 SM8550 地址。marble 为 TM `0xc263000`/`0xc265000`，SROT `0xc222000`/`0xc223000`。
- 产物：`package/Thermal/MarbleThermalTable.h`、`package/Thermal/tests/thermal_table_host.c`（`cc -Wall -Wextra -Werror` 通过）。
- trip：CPU 簇 passive 124000/124000/115000/110000 m°C，无轮询；`gpuss-0` 为唯一轮询区（10 ms）。**DTS 无 critical 类型 trip**，硬件关机点是 TSENS critical 中断（tsens0 `0x1fc`、tsens1 `0x1fd`）。前序误把 115000 当 critical，已删除。

## 2. 传感器（ALS / 接近 / 运动 / 指纹）

- **ALS 断点**：`package/MarbleDisplay.cpp:341` 调用 `marble_display_feature_state(1,1,0,1,0,0)`，`ambient_sensor` 硬编码 0。这是诚实的保守值：改成 1 会在没有样本时谎报自动亮度可用。消费端（`MarbleDisplayFeatures.h`）完整，有测试 `check_marble_display_features.py` 通过。生产端缺失。
- **SLPI 现状**：`MarbleSlpi.cpp` 的 `onEvent` 只分发加速度计（`gAccel`，第 331 行）。ALS 与接近只在 survey 列表（`kSurvey`，第 267 行）中出现。
- **阻塞（关键）**：仓库与成熟参考中都没有 ALS/接近的 SSC 事件数据格式。不能凭记忆编码 lux 的 float32 解码。另有通用阻塞：8 类 SUID 查询 `n=0`，事件处理即使写好也不会触发。
- **陀螺/磁力**：端口号 `kPortAccel = 0x4002` 由 SLPI 服务表分配，仓库无表，不能编造。
- **指纹**：更正前序“DTS 无指纹”的错误。节点在 marble_live.dts 约 32152–32173 行：`fingerprint_fpc`（`fpc,fpc1020`，中断父 `0x3c`，GPIO 中断 `0x28`、复位 `0x29`）、`fingerprint_goodix`（`goodix,fingerprint`，同 GPIO）、`xiaomi-fingerprint`。两颗候选共用同一组 GPIO 且均 `status="ok"`，内核无法从 DT 判断哪颗，需真机探测芯片 ID。成熟参考（sheng、ios26-legacy、ck、nuwa、upstream）中无 fpc/goodix 驱动。

## 3. 发热

- 官网依据：`porting/power.md` 第 5 节（SM8550 governors）。CPU 按 16 ms 采样、域跟随最忙 CPU（余量 1.25、4 个安静窗口降档）；GPU 用 GMU XO busy 计数投票；fence 等待“睡到中断，上限 1 ms”。
- marble 现状（已核实）：
  - **无 CPU 频率读写路径**：整词搜索 `EPSS/cpufreq/LMH/OPP/LUT` 仅命中 `MarbleCpu.cpp:246` 的失败日志与一条注释。
  - **温控读数无消费者**：TSENS 数据层已完成，但没有 governor 使用它，因此不会改变任何频率。这是发热的核心缺口：有传感器读数，没有策略。
  - **GPU pipeline 无缓存**：`NMV2BinaryArchive`（上游 `NativeAdrenoMetalV2.mm:22443`）全为占位桩，`newRenderPipelineStateWithDescriptor:` 每次完整编译。
  - **翻页轮询**：`MarbleScanout.cpp:344–358` 的 `flip()` 用 `IOSleep(1)`，且邮箱结构（`MarbleScanoutWire.h`）无中断字段，官网“睡到中断”在当前固件协议下无可挂接源。
- 已排除：触摸（中断驱动，轮询仅在降级时，`MarbleTouch.cpp:406–431`）；显示扫描（`IOSleep` 位于有界等待中）。
- 未做（需真机）：governor 实现（读 TSENS → 选档 → 经 EPSS/RPMh 写回）、binary archive 真实缓存、翻页等待参数调整。

## 4. 卡顿与显示

- 官网对照：`porting/display.md` 要求检查 swap 完成与 IOSurface 生命周期，超时须有确定完成/错误路径。marble 主路径是固件保留邮箱（`MarbleScanout.cpp` 第 3 行），不是官网的 `NGPSwap/NGPComplete`（GOP 路径，`ios18/sources/GopFramebuffer`），两套协议不能混用。
- 已确认风险（`package/MarbleScanout.cpp`）：
  1. `flip()`（344–358）超时返回 `kIOReturnTimeout`，但不撤销已写入邮箱的 `slot`/`requested`；固件可能仍读该 slot。
  2. `native_gop_scanout_present()`（409–423）失败即置 `failed=true`，之后所有呈现返回 `kIOReturnNotReady`。
  3. `failed` 唯一清除路径为 `native_gop_scanout_restore()`（443–449），它本身也走同一超时。固件若持续不响应，无法自愈。
- 卡顿：`panelControl()`（378–394）在 `scanoutLock` 内调用 `flip()`，面板刷新切换最长 1 s，普通翻页也等同一把锁。
- 刷新策略：`displayRefreshHz` 先报 60、切换成功后发布 120，与官网 `vsync=120` 一致。

## 5. 相机快门

- 根因（已修静态部分）：`ShutterLiquid.metallib` 为 thin Mach-O（`cffaedfe`），AIR 库 `MTLB` 在偏移 10640。`nm_v2_extract_air_mtlb_data` 只处理 FAT，thin 整体交给 `parse_mtlb`（要求 MTLB 在偏移 0），失败返回 nil。
- 修复：NativeMetal 干净 worktree（基于 `78bc9b7`）中，在 FAT 分支后扫描 `MTLB`（版本 1–4 / minor≤32 / OS major≥10 校验），取头部 `declared_size` 字节。补丁 `/tmp/nm-thin-macho-metallib.patch`（144 行，含新增测试）。
- 注意：NativeMetal 工作区有他人未提交改动（YCbCr 渲染目标 shadow，`rust/.../lib.rs`），修复未写入该脏工作区。
- 验证：`NativeAdrenoMetalV2.mm` iPhoneOS 27.3 SDK 语法检查 0 error（13 个既有 warning 不在修改范围）；`test_thin_macho_mtlb.cpp` 通过；变异测试两种错误实现均被拒绝；真实 `ShutterLiquid.metallib` 解析出 `ShutterLiquidVertex`（stage 0）与 `ShutterLiquidFragment`（stage 1）。
- 未证明：设备上 CameraUI 是否真正使用该库完成 `CAMLiquidShutterRenderer` 初始化。
- MTLBinaryArchive：反汇编 `00000001e5bc37ac`，`cbnz x22` 非零继续，nil 时仅记录日志并继续，不 abort。占位桩不是快门崩溃原因。

## 6. 官网对照（UniXNU docs）

- `xnu/boot-arguments.md`：参数格式 `[A-Za-z0-9_.-]+(=[A-Za-z0-9_.,-]+)?`，整行 ≤1000 字节。实测 `p0-dj` 967、`p0-cam-bt` 816、`p0-rf` 830，全部合规。`p0-dj` 余量仅 33 字节，再加参数会超限。
- 参数读取核对（全树搜索）：大部分参数有读取点。死参数 1 个：`sheng-fb-bgra`（XNU 与 marble 树均无读取点），可删，需随下次打包上机验证。
- 文档缺口：官网要求板级参数写入设备页面。marble 有 43 个参数不在官网表内，需补。
- `porting/display.md`、`porting/power.md` 已对照，结论见第 3、4 节。
- 未对照：`porting/gpu.md`、`porting/sm8550.md`、`porting/device-tree.md`、`porting/input.md` 等页面的系统性逐条核对，留待下一轮。

## 7. 本轮改动清单（设备仓 UniXNU-marble）

- 新增：`package/Thermal/MarbleThermalTable.h`、`package/Thermal/tests/thermal_table_host.c`、`docs/CURRENT-ISSUES.md`（已存在，本轮扩充）、`docs/HANDOFF-2026-12-19-static.md`（本文件）。
- 修改（前序会话）：`package/NativeResident.cpp`（`native_resident_usb_needs_poll` 改为 `!usbDoorbell`，回退 debug USB 回归）、`scripts/test_apple_usb_cable.py`（断言同步）、`package/MarbleRuntime18.cpp`、`scripts/build_ios18_arm64e.py`、`patches/xnu/series`、`docs/IOS18-PORT.md`、`docs/verification-index.md`。
- 新增（前序会话）：`package/MarbleShutdownTrace.cpp`、`patches/xnu-11417/shutdown-trace.patch`。
- 外部仓（NativeMetal）：补丁 `/tmp/nm-thin-macho-metallib.patch`，未直接提交。

## 8. 测试

- 宿主机通过：`test_root_usb_reboot.py`、`test_root_usb_watchdog.py`、`test_root_usb_reconnect.py`、`test_runtime_usb_takeover.py`、`test_runtime_usb_reconnect.py`、`test_apple_usb_cable.py`、`scripts/tests/check_marble_display_features.py`。
- 新增通过：`package/Thermal/tests/thermal_table_host.c`（`-Werror`）、NativeMetal `test_thin_macho_mtlb.cpp`。
- 编译检查：`NativeResident.cpp`（内核 DEVELOPMENT 记录 + `-I package -I package/MarblePkg/Include`）通过；`NativeAdrenoMetalV2.mm` 语法检查 0 error。

## 9. 下一步（需要真机）

1. 内核端 `ThermalProbe`：读 TSENS 寄存器、注册 uplow/critical 中断，验证寄存器读数。
2. SLPI：获取 ALS/接近/陀螺/磁力的事件数据格式与服务端口表（需协议来源），之后接通 `ambient_sensor`。
3. governor：读 TSENS → 选频率档 → 经 EPSS/RPMh 写回，需真机测量频率是否生效。
4. 显示：测量 `flip()` 与面板切换耗时，决定超时与锁粒度；验证超时后的恢复路径。
5. 相机：设备上验证 CameraUI 是否使用解析出的快门库完成初始化。
6. 关机：已有设备侧轨迹补丁（`shutdown-trace.patch`），需完成内核链接后真机读取 `ROOTLOG1`。
7. 打包时删除 `sheng-fb-bgra`，并把 43 个板级参数补入设备文档。
