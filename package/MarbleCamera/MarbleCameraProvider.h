/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Copyright (c) 2026, UniXNU contributors. All rights reserved. */
/* ios/MarbleCameraProvider.m 和它的主机测试共用的名字。README.md 的“阶段 1a”写了来龙去脉和反汇编地址。 */
#ifndef MARBLE_CAMERA_PROVIDER_H
#define MARBLE_CAMERA_PROVIDER_H
#include <stdint.h>

#define MBC_PROCESS       "cameracaptured"
/* 启用标记：种子里 ngpu/mediacapture 下的一个空文件，叠加层把它和插件一起显示在这里（scripts/add-dby-camera-data.py --test-pattern）。
 * 用标记文件不用启动参数：命令行只剩 22 字节，而这个开关只有带这个插件的种子才有意义。 */
#define MBC_MARKER        "/System/Library/MediaCapture/MarbleCameraTestPattern"
#define MBC_BUNDLE        "org.unixnu.marble.camera"
#define MBC_DEVICE_ID     "8F1E7E7C-6A0B-4C43-9B7E-50A6A1C0CA01"
#define MBC_STREAM_ID     "8F1E7E7C-6A0B-4C43-9B7E-50A6A1C0CA02"
#define MBC_LOG_SERVICE   "MarbleCameraLog"    /* 内核的日志服务（MarbleCameraIos.cpp），没有时什么也不发 */
#define MBC_LOG_SELECTOR  0u                   /* 结构输入：一行文本，含结尾 0 */
enum {MbcLogMax = 96, MbcFrameRate = 30, MbcModes = 2, MbcFrameLogEvery = 900};
/* 流的 FourCC：420f。CMIOExtensionFigCaptureStreamCreate 只原样保留 420f、420v、BGRA，别的会被改写成 420v。 */
#define MBC_PIXEL_FORMAT  0x34323066u

/* mbc_vendor_install 的返回值。 */
enum {MbcVendorInstalled = 0, MbcVendorNoClass = -1, MbcVendorNoMethod = -2, MbcVendorNoIvar = -3};
/* mbc_provider_start 的返回值。 */
enum {MbcStartOk = 0, MbcStartNoClass = -1, MbcStartNoSelector = -2, MbcStartNoIvar = -3, MbcStartNoKey = -4, MbcStartMode = -5,
      MbcStartProvider = -6, MbcStartListener = -7, MbcStartAgain = -8};

/* 让 BWFigCaptureDeviceVendor 在没有默认设备时也能建起来（MarbleCameraProvider.m 开头的说明）。0 或负数，负数时什么都没替换。 */
int mbc_vendor_install(void);
/* 建提供者、设备、流和匿名监听，把会话提供者挂进 CMIOExtensionDiscoverySession。不能在构造函数里调用。 */
int mbc_provider_start(void);
/* 标记文件在不在。 */
int mbc_marker_present(void);
/* 一行日志到内核，内核写成 "[cam] ios: ..." 的 U 行。 */
void mbc_kernel_line(const char *line);

/* 取证计数：[0] 客户连接 [1] 客户断开 [2] 流启动 [3] 流停止 [4] 发出的帧 [5] 丢掉的帧 [6] 最后一个错误 [7] 当前格式 */
extern volatile int32_t mbc_status[8];
#endif
