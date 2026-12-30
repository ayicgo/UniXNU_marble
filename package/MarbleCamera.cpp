/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* SM7475 (marble) camera subsystem bring-up entry wired to QcomCameraDarwin + PM8008 I2C rails. */
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IODeviceMemory.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>

#include "GeniI2c.h"
#include "QcomCameraDarwin.h"
extern "C" int marble_apple_camera_publish(void);

namespace {
IOLock *gCamSmmuLock = nullptr;

constexpr uint64_t kGccBase       = 0x00100000ULL;
constexpr uint32_t kGccSize       = 0x00080000U;
constexpr uint32_t kGccQupv3Wrap0 = 0x62008U;
constexpr uint32_t kGccWrap0Se5Halt = 0x27610U;
constexpr uint64_t kQupSe5I2cBase = 0x00994000ULL;
constexpr uint32_t kQupSe5I2cSize = 0x00004000U;
constexpr uint64_t kTlmmBase      = 0x0F100000ULL;
constexpr uint32_t kTlmmSize      = 0x00300000U;
/* Diagnostic first_err codes for failures before a GENI transaction starts. */
constexpr uint32_t kErrI2cMap     = 0xEE000001U;
constexpr uint32_t kErrI2cPrepare = 0xEE000002U;
constexpr uint32_t kErrI2cStart   = 0xEE000003U;

struct Se5Ctx {
    volatile uint32_t *va;
};

uint32_t se5Read(void *ctx, uint32_t off) { return static_cast<Se5Ctx *>(ctx)->va[off >> 2]; }
void se5Write(void *ctx, uint32_t off, uint32_t val)
{
    static_cast<Se5Ctx *>(ctx)->va[off >> 2] = val;
    __asm__ volatile("dsb sy" ::: "memory");
}
void se5Delay(unsigned us) { IODelay(us); }

IOMemoryMap *mapMmio(uint64_t base, uint32_t size, volatile uint32_t **va)
{
    IODeviceMemory *memory = IODeviceMemory::withRange(base, size);
    if (!memory) return nullptr;
    IOMemoryMap *mapping = memory->map(kIOMapAnywhere | kIOMapInhibitCache);
    memory->release();
    if (!mapping) return nullptr;
    *va = reinterpret_cast<volatile uint32_t *>(mapping->getVirtualAddress());
    return mapping;
}

bool enableGccQupv3Se5(volatile uint32_t *gcc, uint32_t *gcc_value, uint32_t *halt_value)
{
    gcc[kGccQupv3Wrap0 / 4] |= (1u << 15) | (1u << 8) | (1u << 9) | (1u << 6) | (1u << 7);
    __asm__ volatile("dsb sy" ::: "memory");
    /* gcc-waipio.c: gcc_qupv3_wrap0_s5_clk is BRANCH_HALT_VOTED, halt_reg 0x27610 bit 31 clears once running. */
    for (unsigned i = 0; i < 100 && (gcc[kGccWrap0Se5Halt / 4] & 0x80000000u); ++i) IOSleep(1);
    *gcc_value = gcc[kGccQupv3Wrap0 / 4];
    *halt_value = gcc[kGccWrap0Se5Halt / 4];
    return true;
}

bool pm8008Wait(GeniI2c &bus, uint32_t *err_out)
{
    bool ok = true;
    for (unsigned phase = 0; phase < 3 && ok && geni_i2c_busy(&bus); ++phase) {
        for (unsigned tick = 0; tick < 2500 && geni_i2c_busy(&bus); ++tick) {
            int res = geni_i2c_poll(&bus);
            if (res == GeniFailed) { ok = false; break; }
            if (res == GeniDone) break;
            IODelay(10);
        }
        if (geni_i2c_busy(&bus) && geni_i2c_timeout(&bus) == GeniFailed) ok = false;
    }
    if (geni_i2c_busy(&bus) || bus.error) {
        if (err_out && !*err_out) *err_out = bus.error_status ? bus.error_status : 0xEE000001U;
        geni_i2c_recover(&bus, se5Delay);
        return false;
    }
    return ok;
}

bool pm8008Write(volatile uint32_t *se5, uint8_t slave, uint16_t reg,
                 const uint8_t *data, uint32_t count, uint32_t *err_out)
{
    if (!count || count > 6) return false;
    Se5Ctx ctx{se5};
    GeniIo io{se5Read, se5Write, &ctx};
    GeniI2c bus{};
    uint32_t cfg = 0;
    if (geni_i2c_prepare(&bus, &io, slave, &cfg) != 0) {
        if (err_out && !*err_out) *err_out = kErrI2cPrepare;
        return false;
    }
    geni_i2c_recover(&bus, se5Delay);
    uint8_t buf[8] = { uint8_t(reg >> 8), uint8_t(reg & 0xFF) };
    for (uint32_t i = 0; i < count; ++i) buf[2 + i] = data[i];
    if (geni_i2c_start_write_bytes(&bus, buf, count + 2) != 0) {
        if (err_out && !*err_out) *err_out = kErrI2cStart;
        return false;
    }
    return pm8008Wait(bus, err_out);
}

bool pm8008Read(volatile uint32_t *se5, uint8_t slave, uint16_t reg, uint8_t *value, uint32_t *err_out)
{
    Se5Ctx ctx{se5};
    GeniIo io{se5Read, se5Write, &ctx};
    GeniI2c bus{};
    uint32_t cfg = 0;
    if (geni_i2c_prepare(&bus, &io, slave, &cfg) != 0) {
        if (err_out && !*err_out) *err_out = kErrI2cPrepare;
        return false;
    }
    geni_i2c_recover(&bus, se5Delay);
    const uint8_t buf[2] = { uint8_t(reg >> 8), uint8_t(reg & 0xFF) };
    if (geni_i2c_start_read_bytes(&bus, buf, 2, 1) != 0) {
        if (err_out && !*err_out) *err_out = kErrI2cStart;
        return false;
    }
    if (!pm8008Wait(bus, err_out)) return false;
    *value = (uint8_t)bus.data;
    return true;
}

void enablePm8008Rails()
{
    uint32_t gcc_value = 0, halt_value = 0;
    uint32_t tlmm206 = 0, tlmm207 = 0;
    uint32_t g2c = 0, g2i = 0, g11c = 0, g11i = 0, g64c = 0, g64i = 0;

    /* Enable GCC QUPV3 Wrap0 SE5 clock vote (same as MarbleUsb.cpp programRepeater).
     * All MMIO must be uncached or the writes never reach the device and status is stale. */
    volatile uint32_t *gcc = nullptr;
    IOMemoryMap *gccMap = mapMmio(kGccBase, kGccSize, &gcc);
    if (gccMap) {
        enableGccQupv3Se5(gcc, &gcc_value, &halt_value);
        gccMap->release();
    }

    /* Enable PM8008j (GPIO 11) + fixed camera rails (CAMERA_W_DVDD GPIO2, CAMERA_W_AVDD GPIO64)
     * and mux qupv3_se5_i2c (GPIO206/207, function qup5, bias-pull-up) via TLMM. */
    volatile uint32_t *tlmm = nullptr;
    IOMemoryMap *tlmmMap = mapMmio(kTlmmBase, kTlmmSize, &tlmm);
    if (tlmmMap) {
        static const uint32_t kEnGpios[] = {2U, 11U, 64U};
        for (uint32_t gpio : kEnGpios) {
            uint32_t off = gpio * 0x1000U;
            tlmm[(off + 0x4U) >> 2] = 2U;   /* OUT=1 before enabling OE */
            tlmm[(off + 0x0U) >> 2] = (1U << 9); /* OE=1, func=0, pull=disable, 2mA */
        }
        static const uint32_t kSe5Pins[] = {206U, 207U};
        for (uint32_t gpio : kSe5Pins) {
            uint32_t off = gpio * 0x1000U;
            /* func=1 (qup5), pull-up=3, drive=2mA(0).  GPIO206/207 report
             * egpio_present (bit 11), so pinctrl-msm.c msm_pinmux_set_mux()
             * requires setting egpio_enable (bit 12); otherwise the pins stay
             * on the egpio/remote path and GENI sees clock line undriveable
             * (ARB_LOST, 0x40002009). */
            const uint32_t old = tlmm[(off + 0x0U) >> 2];
            uint32_t cfg = 3U | (1U << 2);
            if (old & (1U << 11)) cfg |= (1U << 12);
            tlmm[(off + 0x0U) >> 2] = cfg;
        }
        __asm__ volatile("dsb sy" ::: "memory");
        tlmm206 = tlmm[(206U * 0x1000U) >> 2];
        tlmm207 = tlmm[(207U * 0x1000U) >> 2];
        g2c = tlmm[(2U * 0x1000U) >> 2]; g2i = tlmm[(2U * 0x1000U + 4U) >> 2];
        g11c = tlmm[(11U * 0x1000U) >> 2]; g11i = tlmm[(11U * 0x1000U + 4U) >> 2];
        g64c = tlmm[(64U * 0x1000U) >> 2]; g64i = tlmm[(64U * 0x1000U + 4U) >> 2];
        IOSleep(5);
        tlmmMap->release();
    }

    /* Enable PM8008j@c chip-en and PM8008j@d LDO1..LDO7 on qupv3_se5_i2c.
     * marble DTS has no PM8008i consumers; PM8008j LDOs: L1 1.0V, L2 1.2V,
     * L3/L4/L6/L7 2.8V, L5 1.8V. 16-bit register address, 8-bit value, big-endian
     * address as regmap-i2c. Chip enable is MISC_CHIP_ENABLE_REG 0x0950 bit0
     * (qcom_pm8008-regulator.c), not the LDO enable pattern at 0x0946. */
    volatile uint32_t *se5 = nullptr;
    IOMemoryMap *i2cMap = mapMmio(kQupSe5I2cBase, kQupSe5I2cSize, &se5);
    if (!i2cMap) {
        native_camera_stats[12] = (int32_t)kErrI2cMap;
        native_camera_stats[13] = 0;
        IOLog("MarbleCamera: PM8008j rails enabled=0/7 err=0x%x chip=0 ready=0x0 gcc=0x%x halt=0x%x tlmm206=0x%x tlmm207=0x%x g2=%x:%x g11=%x:%x g64=%x:%x\n",
              kErrI2cMap, gcc_value, halt_value, tlmm206, tlmm207, g2c, g2i, g11c, g11i, g64c, g64i);
        return;
    }

    const uint32_t se5_rev = se5[GENI_FW_REVISION >> 2];
    const uint32_t se5_clk = se5[GENI_CLK_CFG >> 2];
    const uint32_t se5_scl = se5[GENI_SCL_COUNTERS >> 2];

    static const struct { uint16_t base; uint16_t mv; } kRails[] = {
        {0x4000, 1000}, {0x4100, 1200}, {0x4200, 2800},
        {0x4300, 2800}, {0x4400, 1800}, {0x4500, 2800}, {0x4600, 2800},
    };
    unsigned ok = 0;
    uint32_t first_err = 0;
    uint32_t ready_mask = 0;
    unsigned chip_enabled = 0;

    const uint8_t chip_enable = 0x01;
    uint8_t chip_value = 0;
    if (pm8008Write(se5, 0x0C, 0x0950, &chip_enable, 1, &first_err) &&
        pm8008Read(se5, 0x0C, 0x0950, &chip_value, &first_err) &&
        (chip_value & 0x01)) {
        chip_enabled = 1;
    }
    IOSleep(2);

    for (unsigned i = 0; i < sizeof(kRails) / sizeof(kRails[0]); ++i) {
        const auto &r = kRails[i];
        const uint8_t vset[2] = { uint8_t(r.mv & 0xFF), uint8_t(r.mv >> 8) };
        const uint8_t enable = 0x80;
        if (!pm8008Write(se5, 0x0D, r.base + 0x40, vset, 2, &first_err) ||
            !pm8008Write(se5, 0x0D, r.base + 0x46, &enable, 1, &first_err)) {
            continue;
        }
        /* qcom_pm8008-regulator.c: poll LDO_STATUS1_REG(base+0x08) VREG_READY bit7. */
        bool ready = false;
        for (unsigned retry = 0; retry < 10 && !ready; ++retry) {
            uint8_t status = 0;
            if (!pm8008Read(se5, 0x0D, r.base + 0x08, &status, &first_err)) break;
            if (status & 0x80) ready = true;
            else IOSleep(2);
        }
        if (ready) {
            ready_mask |= (1U << i);
            ok++;
        }
    }
    IOSleep(10);
    native_camera_stats[12] = (int32_t)first_err;
    native_camera_stats[13] = (int32_t)ok;
    IOLog("MarbleCamera: PM8008j rails enabled=%u/7 err=0x%x chip=%u ready=0x%x gcc=0x%x halt=0x%x tlmm206=0x%x tlmm207=0x%x g2=%x:%x g11=%x:%x g64=%x:%x se5=%x/%x/%x\n",
          ok, first_err, chip_enabled, ready_mask, gcc_value, halt_value, tlmm206, tlmm207,
          g2c, g2i, g11c, g11i, g64c, g64i, se5_rev, se5_clk, se5_scl);
    i2cMap->release();
}

void cameraProbeThread(void *, wait_result_t)
{
    int prep_rc = qcom_camera_prepare_supplies();
    enablePm8008Rails();
    int rc = qcom_camera_probe();
    QcomCameraInfo info{};
    qcom_camera_get_info(&info);
    IOLog("MarbleCamera: probe prep=%d rc=%d powered=%u smmu_cb=%u cci0=0x%x cci_rst=%u rear=%u(0x%x,err=0x%x) front=%u(0x%x,err=0x%x) err=%d\n",
          prep_rc, rc, info.powered_up, info.smmu_cb, info.cci0_ver, info.cci0_rst_ok,
          info.rear_probed, info.rear_chip_id, info.rear_probe_err,
          info.front_probed, info.front_chip_id, info.front_probe_err,
          info.bringup_error);
    if (!info.rear_probed) qcom_camera_rear_scan();
    /* Front stream selftest stays off by default: starting the Titan 680
     * pipeline at boot can fault before the kernel has settled. Mature
     * projects start the sensor on stream open (MarbleVirtualUvc does that).
     * marble-camera-selftest=1 enables the boot-time check. */
    unsigned selftest = 1;
    PE_parse_boot_argn("marble-camera-selftest", &selftest, sizeof selftest);
    if (selftest && rc == 0) {
        static const uint32_t kIds[2] = { 0U, 1U };
        for (unsigned i = 0; i < 2U; ++i) {
            const uint32_t id = kIds[i];
            if ((id == 0U && !info.rear_probed) || (id == 1U && !info.front_probed)) continue;
            int s_rc = qcom_camera_start(id);
            IOSleep(400);
            QcomCameraInfo sinfo{};
            qcom_camera_get_info(&sinfo);
            const uint32_t sw = 640u, sh = 480u;
            uint8_t *tmp = static_cast<uint8_t *>(IOMallocData(static_cast<size_t>(sw) * sh * 3u / 2u));
            if (tmp) {
                memset(tmp, 0, static_cast<size_t>(sw) * sh * 3u / 2u);
                const int crc = qcom_camera_copy_nv12(id, tmp, sw, sh);
                uint64_t ysum = 0; uint32_t ynz = 0, ymin = 255u, ymax = 0u;
                for (uint32_t p = 0; p < sw * sh; ++p) {
                    const uint32_t y = tmp[p];
                    ysum += y; if (y) ++ynz;
                    if (y < ymin) ymin = y; if (y > ymax) ymax = y;
                }
                IOLog("MarbleCamera: selftest id=%u nv12 rc=%d ysum=%llu nonzero=%u ymin=%u ymax=%u b0=%u b1=%u b2=%u b3=%u\n",
                      id, crc, (unsigned long long)ysum, ynz, ymin, ymax,
                      tmp[0], tmp[1], tmp[2], tmp[3]);
                IOFreeData(tmp, static_cast<size_t>(sw) * sh * 3u / 2u);
            }
            qcom_camera_stop(id);
            qcom_camera_get_info(&sinfo);
            IOLog("MarbleCamera: stream%u selftest rc=%d smmu_cb=%u rear_frames=%u front_frames=%u rear_isr=%u front_isr=%u\n",
                  id, s_rc, sinfo.smmu_cb, sinfo.rear_frames, sinfo.front_frames,
                  sinfo.rear_isr_count, sinfo.front_isr_count);
        }
    }
    if (rc == 0 && (info.front_probed || info.rear_probed)) {
        const int pub = marble_apple_camera_publish();
        IOLog("MarbleCamera: AppleCamera publish rc=%d\n", pub);
    }
}
}  // namespace

extern "C" bool sm8550_apps_smmu_lock(void)
{
    if (!gCamSmmuLock) gCamSmmuLock = IOLockAlloc();
    if (!gCamSmmuLock) return false;
    IOLockLock(gCamSmmuLock);
    return true;
}

extern "C" void sm8550_apps_smmu_unlock(void)
{
    if (gCamSmmuLock) IOLockUnlock(gCamSmmuLock);
}

extern "C" void native_marble_camera_start(void)
{
    static bool started;
    if (started) return;
    started = true;
    unsigned enabled = 1;
    PE_parse_boot_argn("marble-camera", &enabled, sizeof enabled);
    if (!enabled) return;
    thread_t thread = nullptr;
    if (kernel_thread_start(cameraProbeThread, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}
