// SPDX-License-Identifier: BSD-2-Clause-Patent
// Motion sensor service for the three HID devices NativeHomeInput.cpp publishes (accelerometer, gyro, device orientation).
// Boot argument marble-sensors:
//   1  gravity held in portrait (the HID path and CoreMotion/locationd are live, the values are synthetic)
//   2  gravity cycles portrait, landscape left, upside down, landscape right every 8 s
// A real SLPI/SSC feed replaces the synthetic source through marble_sensors_feed(); the first real sample stops the synthetic one.
#include <IOKit/IOLib.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>

extern "C" void native_motion_post(unsigned kind, uint64_t packed);
extern "C" {
volatile int32_t marble_sensors_stats[16];
}

namespace {
enum { kAccel = 0, kGyro = 1, kOrient = 2 };
enum { kStatMode, kStatSamples, kStatOrientation, kStatChanges, kStatReal, kStatX, kStatY, kStatZ };
int gOrientation = -1;
volatile bool gRealSamples;

uint16_t clamp16(int32_t value) {
    if (value > 32767) value = 32767;
    if (value < -32768) value = -32768;
    return uint16_t(int16_t(value));
}
void orient(int32_t x, int32_t y, int32_t z) {
    const int32_t ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, az = z < 0 ? -z : z;
    int next = -1;
    if (ax > 700 && ax > ay + 300 && ax > az + 300) next = x < 0 ? 3 : 4;
    else if (ay > 700 && ay > ax + 300 && ay > az + 300) next = y < 0 ? 1 : 2;
    else if (az > 700 && az > ax + 300 && az > ay + 300) next = z < 0 ? 5 : 6;
    if (next < 0 || next == gOrientation) return;
    gOrientation = next;
    marble_sensors_stats[kStatOrientation] = next;
    marble_sensors_stats[kStatChanges] = marble_sensors_stats[kStatChanges] + 1;
    native_motion_post(kOrient, 1ull << next);
}
void feed(int32_t xMilliG, int32_t yMilliG, int32_t zMilliG) {
    marble_sensors_stats[kStatSamples] = marble_sensors_stats[kStatSamples] + 1;
    marble_sensors_stats[kStatX] = xMilliG;
    marble_sensors_stats[kStatY] = yMilliG;
    marble_sensors_stats[kStatZ] = zMilliG;
    orient(xMilliG, yMilliG, zMilliG);
    const uint64_t packed = uint64_t(clamp16(xMilliG)) | uint64_t(clamp16(yMilliG)) << 16 | uint64_t(clamp16(zMilliG)) << 32;
    native_motion_post(kAccel, packed);
    native_motion_post(kGyro, 0);
}
void syntheticLoop(unsigned mode) {
    static const int32_t vectors[4][3] = {{0, -1000, 0}, {-1000, 0, 0}, {0, 1000, 0}, {1000, 0, 0}};
    for (uint64_t tick = 0;; ++tick) {
        if (gRealSamples) { IOSleep(1000); continue; }
        const unsigned which = mode == 2 ? unsigned((tick / 80) % 4) : 0;
        const int32_t jitter = int32_t(tick % 7) - 3;
        feed(vectors[which][0] + jitter, vectors[which][1] - jitter, vectors[which][2] + jitter);
        IOSleep(100);
    }
}
}  // namespace

extern "C" void marble_sensors_feed(int32_t xMilliG, int32_t yMilliG, int32_t zMilliG) {
    gRealSamples = true;
    marble_sensors_stats[kStatReal] = marble_sensors_stats[kStatReal] + 1;
    feed(xMilliG, yMilliG, zMilliG);
}

extern "C" void native_marble_sensors_start(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("marble-sensors", &mode, sizeof(mode)) || !mode) return;
    marble_sensors_stats[kStatMode] = int32_t(mode);
    thread_t thread = nullptr;
    if (kernel_thread_start([](void *argument, wait_result_t) {
            thread_set_thread_name(current_thread(), "marble-sensors");
            syntheticLoop(unsigned(uintptr_t(argument)));
        }, reinterpret_cast<void *>(uintptr_t(mode)), &thread) == KERN_SUCCESS)
        thread_deallocate(thread);
}
