/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef XIGUA_REAR_CAMERA_TRANSPORT_H
#define XIGUA_REAR_CAMERA_TRANSPORT_H

#include <stdint.h>

/* Matches CMCapture 24A446 Entry #0 ("AppleCamera" -> /System/Library/MediaCapture/ISP.mediacapture)
 * and cameracaptured's stock entitlement ("AppleCameraUserClient"). */
#define XIGUA_REAR_CAMERA_SERVICE "AppleCamera"

enum {
    XiguaCameraIdRear = 0,
    XiguaCameraIdFront = 1,
    XiguaCameraIdUltraWide = 2,
    XiguaCameraCount = 3,
};

enum {
    XiguaCameraTransportVersion = 2,
    XiguaCameraTransportTraceType = 3,
    XiguaCameraTransportSlots = 4,
    /* Rear Main (OmniVision OV64B40, marble mode5: 1920x1080 RAW10) */
    XiguaCameraTransportWidth = 1920,
    XiguaCameraTransportHeight = 1080,
    XiguaCameraTransportStride = 2400,
    XiguaCameraTransportFrameBytes = XiguaCameraTransportStride * XiguaCameraTransportHeight,
    /* Front (Samsung S5K3P9, Mode 1: 2304x1728 RAW10) */
    XiguaCameraFrontWidth = 2304,
    XiguaCameraFrontHeight = 1728,
    XiguaCameraFrontStride = 2880,
    XiguaCameraFrontFrameBytes = XiguaCameraFrontStride * XiguaCameraFrontHeight,
    /* Rear Ultra Wide (IMX355 not wired yet; kernel temporarily serves rear geometry) */
    XiguaCameraUltraWideWidth = 1920,
    XiguaCameraUltraWideHeight = 1080,
    XiguaCameraUltraWideStride = 2400,
    XiguaCameraUltraWideFrameBytes = XiguaCameraUltraWideStride * XiguaCameraUltraWideHeight,
    /* Page-aligned slot stride covering the largest frame (front). */
    XiguaCameraTransportSlotBytes = (XiguaCameraFrontFrameBytes + 16383u) & ~16383u,
    XiguaCameraTransportMappingBytes = XiguaCameraTransportSlots * XiguaCameraTransportSlotBytes,
    XiguaCameraTransportMemoryFrames = 0,
};

enum {
    XiguaCameraFlashOff = 0,
    XiguaCameraFlashTorch = 1,
    XiguaCameraFlashStrobe = 2,
};

/* Scalar methods with the counts in their namesake client dispatch. A
 * successful dequeue returns a read-only slot until release(slot, sequence). */
enum {
    XiguaCameraTransportInfo,       /* out: version, slots, max frame bytes */
    XiguaCameraTransportStart,      /* in: camera_id (0=rear, 1=front, 2=ultrawide) */
    XiguaCameraTransportStop,
    XiguaCameraTransportDequeue,    /* out: slot, sequence, host ticks */
    XiguaCameraTransportRelease,    /* in: slot, sequence */
    XiguaCameraTransportStatus,     /* out: running, native errno, dropped */
    XiguaCameraTransportTrace,      /* in: tag, value */
    XiguaCameraTransportSetAe,      /* in: exposure_lines, analog_gain_x256 */
    XiguaCameraTransportSetFocus,   /* in: lens_dac (0..1023 for JD5516W VCM) */
    XiguaCameraTransportSetFlash,   /* in: mode (0=off,1=torch,2=strobe), total_ma, duration_ms */
    XiguaCameraTransportReadFile,   /* in: path ptr/len, needle ptr/len, offset, length; out: value */
};

#endif
