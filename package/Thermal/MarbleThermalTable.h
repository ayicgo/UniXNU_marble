/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The SM7475 (marble) temperature sensors as data for a host test (tests/thermal_host.c). The register arithmetic is the tsens-v2
 * layout that sheng's ThermalProbe.h documents, which marble's device tree also uses: each controller has a TM block (sensor status at
 * 0xa0 + 4 * n: temperature in bits 11:0 in tenths of a degree, valid bit 21, threshold bits 16 to 20) and an SROT block (version at 0x0,
 * control word at 0x4 with bit 0 the enable and bits 18:3 one enable per sensor).
 *
 * Only the addresses and the grouping are marble's. marble_live.dts gives two controllers, "qcom,tsens-v2":
 *   tsens0 @ 0xc263000 (TM, 0x1ff) and SROT @ 0xc222000 (0x1ff), phandle 0x5d, uplow irq 0x1fa, critical 0x1fc
 *   tsens1 @ 0xc265000 (TM, 0x1ff) and SROT @ 0xc223000 (0x1ff), phandle 0x6b, uplow irq 0x1fb, critical 0x1fd
 * The thermal zones name the sensors through "thermal-sensors = <phandle id>". The table below is those names, one per sensor.
 * sheng's table (SM8550, three controllers at 0x0c27x000) must not be used here. */
#ifndef MARBLE_THERMAL_TABLE_H
#define MARBLE_THERMAL_TABLE_H
#include <stdint.h>

enum {
    MARBLE_THERMAL_CONTROLLERS = 2, MARBLE_THERMAL_SENSORS = 16,
    MARBLE_THERMAL_TM_STATUS = 0xa0,
    MARBLE_THERMAL_STATUS_TEMP_MASK = 0xfff, MARBLE_THERMAL_STATUS_VALID = 1u << 21,
    MARBLE_THERMAL_STATUS_FLAGS_SHIFT = 16, MARBLE_THERMAL_STATUS_FLAGS_MASK = 0x1f,
    MARBLE_THERMAL_SROT_VERSION = 0x0, MARBLE_THERMAL_SROT_CTRL = 0x4,
    MARBLE_THERMAL_CTRL_ENABLE = 1u << 0, MARBLE_THERMAL_CTRL_SENSOR_SHIFT = 3,
    MARBLE_THERMAL_WINDOW = 0x200,          /* DT reg size 0x1ff, rounded up to a register window */
    MARBLE_THERMAL_READ_TRIES = 3,
    MARBLE_THERMAL_NONE = INT32_MIN
};

/* TM and SROT bases of the two controllers, from the "reg" pairs of tsens0 and tsens1. */
static const uint64_t marble_thermal_tm_base[MARBLE_THERMAL_CONTROLLERS] = {0xc263000, 0xc265000};
static const uint64_t marble_thermal_srot_base[MARBLE_THERMAL_CONTROLLERS] = {0xc222000, 0xc223000};

/* Groups reported as one row each: the CPU clusters, the GPU, the memory and modem sides, and everything else.
 * The CPU cluster split follows the marble device tree: cpu-0-* hangs off tsens1, cpu-1-* off tsens0. */
enum {
    MARBLE_GROUP_CPU0, MARBLE_GROUP_CPU1, MARBLE_GROUP_CPU_LOW, MARBLE_GROUP_GPU, MARBLE_GROUP_MODEM, MARBLE_GROUP_MEM,
    MARBLE_GROUP_OTHER, MARBLE_GROUP_UNNAMED, MARBLE_GROUPS
};
static const char *const marble_thermal_group_name[MARBLE_GROUPS] =
    {"cpu0-3", "cpu-1", "cpuss", "gpu", "modem", "mem", "other", "unnamed"};

/* The thermal-zone name of each sensor, [controller][sensor], as marble_live.dts gives them. "" marks a sensor with no zone. */
static const char *const marble_thermal_zone[MARBLE_THERMAL_CONTROLLERS][MARBLE_THERMAL_SENSORS] = {
    /* tsens0 (0x5d): aoss-0, cpuss-0..3, cpu-1-0..8, gpuss-0..1 */
    {"aoss-0", "cpuss-0", "cpuss-1", "cpuss-2", "cpuss-3",
     "cpu-1-0", "cpu-1-1", "cpu-1-2", "cpu-1-3", "cpu-1-4", "cpu-1-5", "cpu-1-6", "cpu-1-7", "cpu-1-8",
     "gpuss-0", "gpuss-1"},
    /* tsens1 (0x6b): aoss-1, cpu-0-0..3, nspss-0..2, video, ddr, mdmss-0..3, camera-0..1 */
    {"aoss-1", "cpu-0-0", "cpu-0-1", "cpu-0-2", "cpu-0-3",
     "nspss-0", "nspss-1", "nspss-2", "video", "ddr", "mdmss-0", "mdmss-1", "mdmss-2", "mdmss-3",
     "camera-0", "camera-1"},
};

/* Trip points from marble_live.dts (millidegrees). The CPU cluster zones (cpu-0-*, cpu-1-*, cpuss-*, aoss-*) carry passive trips at
 * 124000, 124000, 115000 and 110000 with no polling delay, so they run from the TSENS uplow interrupt. gpuss-0 is the one zone with
 * polling-delay-passive 10 ms. The DTS has no trip of type "critical" at all (only "passive" and "active"); the hardware shutdown
 * point is the TSENS critical interrupt (interrupt-names "critical", INTID 0x1fc on tsens0 and 0x1fd on tsens1), not a thermal zone
 * temperature. A table value for it would be invented, so none is written here. */
enum {
    MARBLE_THERMAL_CPU_PASSIVE_MC = 124000, MARBLE_THERMAL_CPU_PASSIVE_LOW_MC = 110000,
    MARBLE_THERMAL_GPU_POLL_MS = 10
};

/* Group of a named zone. Unnamed or "aoss" sensors are reported as OTHER. */
static inline unsigned marble_thermal_group(const char *zone)
{
    if (!zone || !zone[0]) return MARBLE_GROUP_UNNAMED;
    if (!__builtin_strncmp(zone, "cpu-0-", 6)) return MARBLE_GROUP_CPU0;
    if (!__builtin_strncmp(zone, "cpu-1-", 6)) return MARBLE_GROUP_CPU1;
    if (!__builtin_strncmp(zone, "cpuss-", 6)) return MARBLE_GROUP_CPU_LOW;
    if (!__builtin_strncmp(zone, "gpuss-", 6)) return MARBLE_GROUP_GPU;
    if (!__builtin_strncmp(zone, "mdmss-", 6) || !__builtin_strncmp(zone, "nspss-", 6)) return MARBLE_GROUP_MODEM;
    if (!__builtin_strncmp(zone, "ddr", 3) || !__builtin_strncmp(zone, "video", 5)) return MARBLE_GROUP_MEM;
    return MARBLE_GROUP_OTHER;
}
/* Pure status-word and group arithmetic, the tsens-v2 decode shared with sheng (ThermalProbe.h). */
/* Pure status-word arithmetic: the tsens-v2 decode shared with sheng (ThermalProbe.h). */
/* Millidegrees Celsius of a status word's temperature field. */
static inline int32_t marble_thermal_status_mc(uint32_t status)
{
    const uint32_t field = status & MARBLE_THERMAL_STATUS_TEMP_MASK;
    const int32_t tenths = (field & 0x800) ? (int32_t)field - 0x1000 : (int32_t)field;
    return tenths * 100;
}

/* One sensor from up to three reads of its status word, in the order read: the first valid one, otherwise the value two consecutive
 * reads agree on (the later of the two), otherwise none. Returns 1 with *mc set, 0 for none. */
static inline int marble_thermal_pick(const uint32_t *status, unsigned reads, int32_t *mc)
{
    for (unsigned i = 0; i < reads; ++i)
        if (status[i] & MARBLE_THERMAL_STATUS_VALID) {*mc = marble_thermal_status_mc(status[i]); return 1;}
    for (unsigned i = 1; i < reads; ++i)
        if ((status[i] & MARBLE_THERMAL_STATUS_TEMP_MASK) == (status[i - 1] & MARBLE_THERMAL_STATUS_TEMP_MASK)) {*mc = marble_thermal_status_mc(status[i]); return 1;}
    return 0;
}

/* Whether a controller's control word enables a sensor. */
static inline int marble_thermal_sensor_enabled(uint32_t ctrl, unsigned sensor)
{
    return (ctrl & MARBLE_THERMAL_CTRL_ENABLE) && ((ctrl >> (MARBLE_THERMAL_CTRL_SENSOR_SHIFT + sensor)) & 1u);
}

#endif
