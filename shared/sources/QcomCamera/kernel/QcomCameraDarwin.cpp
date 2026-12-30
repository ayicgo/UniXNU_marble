/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * QcomCameraDarwin.cpp - XNU/IOKit kernel bridge for SM8550 dual cameras (sheng).
 *
 * Uses:
 *   - IODeviceMemory for CAMSS/CAMCC/GCC/TLMM/APPS_RSC/APPS_SMMU/CMD_DB MMIO mappings.
 *   - IOBufferMemoryDescriptor with 16K-page-compatible 40-bit-safe (<=1 TiB, 256B-aligned)
 *     shared ping-pong DMA buffers (~11.2 MiB x 2).
 *   - AppsSmmuLock weak hooks to serialize APPS SMMU stream programming across drivers.
 *   - armcpu_spi_attach weak hook for CSID_LITE0 (SPI 605, Rear S5KJN1) and
 *     CSID_LITE1 (SPI 376, Front OV32D40) hardware interrupts.
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLocks.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <kern/clock.h>
#include <sys/errno.h>
#include <string.h>

#include "QcomCameraDarwin.h"
#include "QcomCamCci.h"
#include "QcomCamCsid.h"
#include "MarbleAppsSmmu.h"
#include "QcomIrisMmu.h"

extern "C" {
bool sm8550_apps_smmu_lock(void) __attribute__((weak_import));
void sm8550_apps_smmu_unlock(void) __attribute__((weak_import));
int  armcpu_spi_attach(uint32_t spi, bool level, void (*handler)(void *), void *ctx,
                       uint32_t *out_intid, uint64_t *out_flags) __attribute__((weak_import));
volatile int32_t native_camera_stats[16];
}

namespace {

#ifdef QCOM_CAM_SOC_SM7475
constexpr size_t   kSharedDmaBytes =
    ((S5KJN1_RAW_BYTES > S5K3P9_RAW_BYTES ? S5KJN1_RAW_BYTES : S5K3P9_RAW_BYTES) + 16383u) & ~16383u;
#else
constexpr size_t   kSharedDmaBytes = (S5KJN1_RAW_BYTES + 16383u) & ~16383u; /* 16 KiB aligned */
#endif
/* Titan 680 VFE_LITE image_addr is a 32-bit (>>8) register with no addr_cfg
 * high-byte companion on lite68x; test what low physical address iOS returns. */
constexpr uint64_t kDmaMask32      = 0x000000FFFFFFFF00ull; /* 40-bit probe mask, 256 B aligned */
/* Marble RSC TCS ownership: TCS0 = WiFi (boot-time) / touch, TCS1 = ADSP,
 * TCS2 = Modem/Video/USB.  Camera runs after WiFi/touch power votes complete,
 * so TCS0 avoids racing MarbleModem and MarbleVideo on TCS2. */
constexpr uint32_t kDefaultTcsIdx  = 0u;

struct MmioRegion {
    IOMemoryMap *map = nullptr;
    uintptr_t    va  = 0;
    size_t       sz  = 0;
};

struct DmaBuf {
    IOBufferMemoryDescriptor *desc  = nullptr;
    IOMemoryMap              *map   = nullptr;
    uint8_t                  *va    = nullptr;
    uint64_t                  pa    = 0;
    size_t                    bytes = 0;
};

struct CamTablePages {
    struct Page { uint64_t physical; volatile uint64_t *mapping; IOBufferMemoryDescriptor *memory; };
    Page *pages = nullptr;
    size_t count = 0, capacity = 0;
    uint64_t limit = 0;
    ArmSmmu4KTablePages provider = {};
    size_t lowerBound(uint64_t physical) const;
    static int allocate(void *cookie, uint64_t *physical, volatile uint64_t **mapping);
    static volatile uint64_t *find(void *cookie, uint64_t physical);
    static int overlaps(void *cookie, uint64_t physical, uint64_t bytes);
};

struct CameraBridge {
    IOLock          *lock = nullptr;
    MmioRegion       reg[QCOM_CAM_REG_COUNT]{};
    MmioRegion       cmdDb{};
    DmaBuf           sharedDma[2]{};
    QcomCamPipeline  pipe{};
    uint32_t         irqIntid[QCOM_CAM_ACTIVE_STREAMS]{};
    bool             irqAttached[QCOM_CAM_ACTIVE_STREAMS]{};
    bool             initialized = false;
    bool             mapped = false;
    bool             suppliesVoted = false;
    struct marble_apps_smmu_domain smmuDomain{};
    struct qcom_iris_mmu smmuMmu{};
    CamTablePages    smmuTables{};
    uint32_t         smmuIova[2]{};
    bool             smmuMapped[2]{};
    bool             smmuReady = false;
    bool             smmuPrepared = false;
    volatile uint32_t frameSeq[QCOM_CAM_ACTIVE_STREAMS]{};
};

CameraBridge gCam;

#if defined(__aarch64__) && !defined(QCOM_CAM_HOST_STUB)
inline size_t dcacheLineSize()
{
    uint64_t ctr = 0u;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const size_t line = 4u << ((ctr >> 16) & 15u);
    return line ? line : 64u;
}
#endif

inline void dcacheCleanInv(const void *addr, size_t len)
{
    if (!addr || len == 0u) return;
#if defined(__aarch64__) && !defined(QCOM_CAM_HOST_STUB)
    const size_t line = dcacheLineSize();
    uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~(line - 1u);
    const uintptr_t end = reinterpret_cast<uintptr_t>(addr) + len;
    for (; p < end; p += line) {
        __asm__ volatile("dc civac, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)addr;
    (void)len;
#endif
}

inline void dcacheInval(const void *addr, size_t len)
{
    if (!addr || len == 0u) return;
#if defined(__aarch64__) && !defined(QCOM_CAM_HOST_STUB)
    const size_t line = dcacheLineSize();
    uintptr_t p = reinterpret_cast<uintptr_t>(addr) & ~(line - 1u);
    const uintptr_t end = reinterpret_cast<uintptr_t>(addr) + len;
    for (; p < end; p += line) {
        __asm__ volatile("dc ivac, %0" :: "r"(p) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
#else
    (void)addr;
    (void)len;
#endif
}

size_t CamTablePages::lowerBound(uint64_t physical) const
{
    size_t low = 0, high = count;
    while (low < high) {
        const size_t mid = low + (high - low) / 2;
        if (pages[mid].physical < physical) low = mid + 1; else high = mid;
    }
    return low;
}

int CamTablePages::allocate(void *cookie, uint64_t *physical, volatile uint64_t **mapping)
{
    auto *self = static_cast<CamTablePages *>(cookie);
    if (self->count == self->capacity) {
        const size_t size = self->capacity ? self->capacity * 2 : 64;
        Page *made = IONewData(Page, size);
        if (!made) return 1;
        if (self->count) memcpy(made, self->pages, sizeof(Page) * self->count);
        if (self->pages) IODeleteData(self->pages, Page, self->capacity);
        self->pages = made; self->capacity = size;
    }
    IOBufferMemoryDescriptor *page = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,
        (IOOptionBits)kIODirectionInOut | (IOOptionBits)kIOMemoryPhysicallyContiguous,
        4096, (self->limit - 1) & ~UINT64_C(4095));
    if (!page) return 1;
    if (page->prepare() != kIOReturnSuccess) { page->release(); return 1; }
    IOByteCount length = 0;
    const addr64_t at = page->getPhysicalSegment(0, &length, kIOMemoryMapperNone);
    void *virt = page->getBytesNoCopy();
    if (!at || (at & 4095) || at >= self->limit || length < 4096 || !virt) {
        page->complete(); page->release(); return 1;
    }
    memset(virt, 0, 4096);
    dcacheCleanInv(virt, 4096);
    const size_t i = self->lowerBound(at);
    memmove(self->pages + i + 1, self->pages + i, sizeof(Page) * (self->count - i));
    self->pages[i] = {at, static_cast<volatile uint64_t *>(virt), page};
    ++self->count;
    *physical = at; *mapping = static_cast<volatile uint64_t *>(virt);
    return 0;
}

volatile uint64_t *CamTablePages::find(void *cookie, uint64_t physical)
{
    auto *self = static_cast<CamTablePages *>(cookie);
    const size_t i = self->lowerBound(physical);
    return i < self->count && self->pages[i].physical == physical ? self->pages[i].mapping : nullptr;
}

int CamTablePages::overlaps(void *cookie, uint64_t physical, uint64_t bytes)
{
    auto *self = static_cast<CamTablePages *>(cookie);
    if (!bytes || !self->count) return 0;
    const size_t i = self->lowerBound(physical > 4095 ? physical - 4095 : 0);
    return i < self->count && self->pages[i].physical < physical + bytes;
}

int publishCamTablePage(void *, volatile uint64_t *page, size_t bytes)
{
    dcacheCleanInv(reinterpret_cast<const void *>(reinterpret_cast<uintptr_t>(page)), bytes);
    return 0;
}

void *camHostAllocate(void *, size_t bytes) { return IOMallocData(bytes); }
void camHostRelease(void *, void *memory, size_t bytes) { IOFreeData(memory, bytes); }

uint32_t appsSmmuRead(void *, uint32_t offset)
{
    MmioRegion &r = gCam.reg[QCOM_CAM_REG_APPS_SMMU];
    if (!r.va || offset + 4u > r.sz) return 0u;
    __asm__ volatile("dsb sy" ::: "memory");
    return *reinterpret_cast<volatile uint32_t *>(r.va + offset);
}

void appsSmmuWrite(void *, uint32_t offset, uint32_t value)
{
    MmioRegion &r = gCam.reg[QCOM_CAM_REG_APPS_SMMU];
    if (!r.va || offset + 4u > r.sz) return;
    *reinterpret_cast<volatile uint32_t *>(r.va + offset) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}

int appsSmmuKitRead32(void *, size_t at, uint32_t *value)
{
    MmioRegion &r = gCam.reg[QCOM_CAM_REG_APPS_SMMU];
    if (!value || at + 4u > r.sz) return 1;
    *value = appsSmmuRead(nullptr, static_cast<uint32_t>(at));
    return 0;
}

int appsSmmuKitRead64(void *, size_t at, uint64_t *value)
{
    MmioRegion &r = gCam.reg[QCOM_CAM_REG_APPS_SMMU];
    if (!value || at + 8u > r.sz || (at & 7u)) return 1;
    *value = *reinterpret_cast<volatile uint64_t *>(r.va + at);
    return 0;
}

int appsSmmuKitWrite32(void *, size_t at, uint32_t value)
{
    MmioRegion &r = gCam.reg[QCOM_CAM_REG_APPS_SMMU];
    if (at + 4u > r.sz) return 1;
    appsSmmuWrite(nullptr, static_cast<uint32_t>(at), value);
    return 0;
}

int appsSmmuKitWrite64(void *, size_t at, uint64_t value)
{
    MmioRegion &r = gCam.reg[QCOM_CAM_REG_APPS_SMMU];
    if (at + 8u > r.sz || (at & 7u)) return 1;
    *reinterpret_cast<volatile uint64_t *>(r.va + at) = value;
    __asm__ volatile("dsb sy" ::: "memory");
    return 0;
}

int appsSmmuKitBarrier(void *) { __asm__ volatile("dsb sy" ::: "memory"); return 0; }

void freeCamTablePages()
{
    for (size_t i = 0; i < gCam.smmuTables.count; ++i) {
        CamTablePages::Page &p = gCam.smmuTables.pages[i];
        if (p.memory) { p.memory->complete(); p.memory->release(); }
    }
    if (gCam.smmuTables.pages) {
        IODeleteData(gCam.smmuTables.pages, CamTablePages::Page, gCam.smmuTables.capacity);
    }
    gCam.smmuTables = CamTablePages{};
}

int ensureCameraSmmu()
{
    if (gCam.smmuReady) return 0;
    MmioRegion &r = gCam.reg[QCOM_CAM_REG_APPS_SMMU];
    if (!r.va) { IOLog("MarbleCamera: smmu region not mapped\n"); return -1; }
    if (&sm8550_apps_smmu_lock && !sm8550_apps_smmu_lock()) {
        IOLog("MarbleCamera: smmu lock busy\n");
        return -2;
    }
    const struct marble_apps_smmu_io io = {nullptr, appsSmmuRead, appsSmmuWrite};
    /* marble_live.dts msm_cam_smmu_ife: IFE/IFE-lite stream IDs share the
     * wildcard SID 0x800 / mask 0x460 (covers 0x800..0xc60). */
    static const uint16_t kCamSid = 0x800;
    static const uint16_t kCamSidMask = 0x460;
    int rc = marble_apps_smmu_pick(&io, &kCamSid, &kCamSidMask, 1, &gCam.smmuDomain);
    if (rc) {
        IOLog("MarbleCamera: smmu pick rc=%d id0=0x%x id1=0x%x id2=0x%x scr0=0x%x\n",
              rc, gCam.smmuDomain.id0, gCam.smmuDomain.id1, gCam.smmuDomain.id2,
              appsSmmuRead(nullptr, 0));
        if (&sm8550_apps_smmu_unlock) sm8550_apps_smmu_unlock();
        return rc;
    }
    static const uint8_t oas[6] = {32, 36, 40, 42, 44, 48};
    const unsigned code = (gCam.smmuDomain.id2 >> 4) & 15u;
    const unsigned output = code < 6 ? oas[code] : 0u;
    if (!output) {
        IOLog("MarbleCamera: smmu bad OAS id2=0x%x\n", gCam.smmuDomain.id2);
        if (&sm8550_apps_smmu_unlock) sm8550_apps_smmu_unlock();
        return -ENOTSUP;
    }
    gCam.smmuTables.limit = UINT64_C(1) << output;
    gCam.smmuTables.provider = {&gCam.smmuTables, CamTablePages::allocate, CamTablePages::find, CamTablePages::overlaps};
    const struct qcom_iris_mmu_memory memory = {nullptr, camHostAllocate, camHostRelease};
    const ArmSmmu4KLiveVisibility visibility = {nullptr, publishCamTablePage};
    rc = qcom_iris_mmu_prepare(&gCam.smmuMmu, &memory, &gCam.smmuTables.provider, &visibility, output);
    if (!rc) {
        gCam.smmuPrepared = true;
        const ArmSmmu4KIo kit = {nullptr, (size_t)MARBLE_APPS_SMMU_SIZE, appsSmmuKitRead32, appsSmmuKitRead64,
                                 appsSmmuKitWrite32, appsSmmuKitWrite64, appsSmmuKitBarrier};
        rc = qcom_iris_mmu_program(&gCam.smmuMmu, &kit, gCam.smmuDomain.bank, gCam.smmuDomain.asid, 1000u);
    }
    if (!rc) rc = marble_apps_smmu_route(&io, &gCam.smmuDomain);
    if (&sm8550_apps_smmu_unlock) sm8550_apps_smmu_unlock();
    if (rc) {
        IOLog("MarbleCamera: smmu setup rc=%d bank=%u asid=%u oas=%u last=0x%x pages=%zu\n",
              rc, gCam.smmuDomain.bank, gCam.smmuDomain.asid, output,
              static_cast<unsigned>(gCam.smmuMmu.last_status), gCam.smmuTables.count);
        return rc;
    }
    gCam.smmuReady = true;
    gCam.pipe.smmu_cb = gCam.smmuDomain.bank;
    IOLog("MarbleCamera: smmu ready bank=%u asid=%u oas=%u iova_base=0x%x pages=%zu\n",
          gCam.smmuDomain.bank, gCam.smmuDomain.asid, output,
          QCOM_IRIS_IOVA_BASE, gCam.smmuTables.count);
    return 0;
}

int mapCameraDma(unsigned i)
{
    if (i >= 2u) return -EINVAL;
    if (gCam.smmuMapped[i]) return 0;
    const int erc = ensureCameraSmmu();
    if (erc) return erc;
    const struct qcom_iris_segment seg = {gCam.sharedDma[i].pa, kSharedDmaBytes};
    uint32_t iova = 0;
    const int rc = qcom_iris_mmu_map(&gCam.smmuMmu, &seg, 1, 4096u, &iova);
    if (rc) {
        IOLog("MarbleCamera: smmu map[%u] rc=%d pa=0x%llx last=0x%x\n",
              i, rc, (unsigned long long)seg.physical, static_cast<unsigned>(gCam.smmuMmu.last_status));
        return rc;
    }
    gCam.smmuIova[i] = iova;
    gCam.smmuMapped[i] = true;
    IOLog("MarbleCamera: smmu map[%u] pa=0x%llx -> iova=0x%x bytes=%zu\n",
          i, (unsigned long long)seg.physical, iova, kSharedDmaBytes);
    return 0;
}

void teardownCameraSmmu()
{
    if (!gCam.smmuReady && !gCam.smmuPrepared) return;
    if (&sm8550_apps_smmu_lock && !sm8550_apps_smmu_lock()) return;
    const struct marble_apps_smmu_io io = {nullptr, appsSmmuRead, appsSmmuWrite};
    for (unsigned i = 0; i < 2u; ++i) {
        if (gCam.smmuMapped[i] && gCam.smmuMmu.programmed && !gCam.smmuMmu.poisoned) {
            (void)qcom_iris_mmu_unmap(&gCam.smmuMmu, gCam.smmuIova[i], kSharedDmaBytes);
        }
        gCam.smmuMapped[i] = false;
        gCam.smmuIova[i] = 0u;
    }
    if (gCam.smmuDomain.routed) marble_apps_smmu_unroute(&io, &gCam.smmuDomain);
    if (gCam.smmuMmu.programmed) (void)qcom_iris_mmu_disable(&gCam.smmuMmu);
    if (&sm8550_apps_smmu_unlock) sm8550_apps_smmu_unlock();
    qcom_iris_mmu_free(&gCam.smmuMmu);
    freeCamTablePages();
    memset(&gCam.smmuMmu, 0, sizeof(gCam.smmuMmu));
    memset(&gCam.smmuDomain, 0, sizeof(gCam.smmuDomain));
    gCam.smmuReady = false;
    gCam.smmuPrepared = false;
}

inline size_t frameInvalBytes(const QcomCamStreamState &s)
{
    const QcomCamSensorDesc *d = qcom_cam_sensor_desc(s.sensor_id);
    if (d && d->raw_bytes > 0u && d->raw_bytes < s.dma_bytes) {
        return d->raw_bytes;
    }
    return s.dma_bytes;
}

uint32_t mmioRd32(void *ctx, uint32_t region, uint32_t off)
{
    auto *b = static_cast<CameraBridge *>(ctx);
    if (!b || region >= QCOM_CAM_REG_COUNT || !b->reg[region].va) return 0u;
    if (off + 4u > b->reg[region].sz) return 0u;
#if defined(__aarch64__) && !defined(QCOM_CAM_HOST_STUB)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
    const uint32_t v = *reinterpret_cast<volatile uint32_t *>(b->reg[region].va + off);
#if defined(__aarch64__) && !defined(QCOM_CAM_HOST_STUB)
    __asm__ volatile("dsb ld" ::: "memory");
#endif
    return v;
}

void mmioWr32(void *ctx, uint32_t region, uint32_t off, uint32_t val)
{
    auto *b = static_cast<CameraBridge *>(ctx);
    if (!b || region >= QCOM_CAM_REG_COUNT || !b->reg[region].va) return;
    if (off + 4u > b->reg[region].sz) return;
#if defined(__aarch64__) && !defined(QCOM_CAM_HOST_STUB)
    __asm__ volatile("dsb st" ::: "memory");
#endif
    *reinterpret_cast<volatile uint32_t *>(b->reg[region].va + off) = val;
#if defined(__aarch64__) && !defined(QCOM_CAM_HOST_STUB)
    __asm__ volatile("dsb sy" ::: "memory");
#endif
}

void opsUdelay(void *, uint32_t us) { IODelay(us); }
void opsMsleep(void *, uint32_t ms) { IOSleep(ms); }

int opsSmmuLock(void *)
{
    if (&sm8550_apps_smmu_lock && &sm8550_apps_smmu_unlock) {
        return sm8550_apps_smmu_lock() ? 1 : 0;
    }
    return 1;
}

void opsSmmuUnlock(void *)
{
    if (&sm8550_apps_smmu_unlock) sm8550_apps_smmu_unlock();
}

bool mapRegion(MmioRegion &r, uint64_t pa, size_t sz)
{
    IODeviceMemory *mem = IODeviceMemory::withRange(pa, sz);
    if (!mem) return false;
    const IOOptionBits opts = static_cast<IOOptionBits>(kIOMapAnywhere) |
                              static_cast<IOOptionBits>(kIOMapInhibitCache);
    r.map = mem->map(opts);
    mem->release();
    if (!r.map) return false;
    r.va = static_cast<uintptr_t>(r.map->getVirtualAddress());
    r.sz = sz;
    return r.va != 0u;
}

void unmapRegion(MmioRegion &r)
{
    if (r.map) {
        r.map->release();
        r.map = nullptr;
    }
    r.va = 0u;
    r.sz = 0u;
}

bool allocSharedDma(DmaBuf &d, size_t bytes)
{
    const IOOptionBits opts = static_cast<IOOptionBits>(kIODirectionInOut) |
                              static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous);
    d.desc = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, opts, bytes, kDmaMask32);
    if (!d.desc) return false;
    if (d.desc->prepare() != kIOReturnSuccess) {
        d.desc->release();
        d.desc = nullptr;
        return false;
    }
    IOByteCount segLen = 0u;
    const addr64_t pa = d.desc->getPhysicalSegment(0u, &segLen, static_cast<IOOptionBits>(kIOMemoryMapperNone));
    if (!pa || (pa & 0xFFull) != 0ull || segLen < bytes || pa + bytes > 0x10000000000ULL) {
        d.desc->complete();
        d.desc->release();
        d.desc = nullptr;
        return false;
    }
    const IOOptionBits mopts = static_cast<IOOptionBits>(kIOMapAnywhere);
    d.map = d.desc->createMappingInTask(kernel_task, 0u, mopts);
    if (!d.map) {
        d.desc->complete();
        d.desc->release();
        d.desc = nullptr;
        return false;
    }
    d.va = reinterpret_cast<uint8_t *>(d.map->getVirtualAddress());
    d.pa = static_cast<uint64_t>(pa);
    d.bytes = bytes;
    if (!d.va) {
        d.map->release();
        d.map = nullptr;
        d.desc->complete();
        d.desc->release();
        d.desc = nullptr;
        d.pa = 0ull;
        d.bytes = 0u;
        return false;
    }
    memset(d.va, 0, bytes);
    dcacheCleanInv(d.va, bytes);
    return true;
}

void freeSharedDma(DmaBuf &d)
{
    if (d.map) {
        d.map->release();
        d.map = nullptr;
    }
    if (d.desc) {
        d.desc->complete();
        d.desc->release();
        d.desc = nullptr;
    }
    d.va = nullptr;
    d.pa = 0ull;
    d.bytes = 0u;
}

void syncStats()
{
    native_camera_stats[1]  = static_cast<int32_t>(gCam.pipe.bringup.rpmh_mask);
    native_camera_stats[2]  = static_cast<int32_t>(gCam.pipe.streams[0].probed);
    native_camera_stats[3]  = static_cast<int32_t>(gCam.pipe.streams[0].chip_id);
    native_camera_stats[4]  = static_cast<int32_t>(gCam.pipe.streams[0].probe_err);
    native_camera_stats[5]  = static_cast<int32_t>(gCam.pipe.streams[1].probed);
    native_camera_stats[6]  = static_cast<int32_t>(gCam.pipe.streams[1].chip_id);
    native_camera_stats[7]  = static_cast<int32_t>(gCam.pipe.streams[1].probe_err);
#ifdef QCOM_CAM_SOC_SM7475
    native_camera_stats[8]  = static_cast<int32_t>(gCam.pipe.bringup.csiphy3_cbcr);
    native_camera_stats[9]  = static_cast<int32_t>((gCam.pipe.bringup.csid_cbcr & 0xFFFFU) | ((gCam.pipe.bringup.ife_lite_cbcr & 0xFFFFU) << 16));
#else
    native_camera_stats[8]  = static_cast<int32_t>(gCam.pipe.depth_probed);
    native_camera_stats[9]  = static_cast<int32_t>(gCam.pipe.depth_chip_id);
#endif
    native_camera_stats[10] = static_cast<int32_t>(gCam.pipe.streams[0].hw_frames);
    native_camera_stats[11] = static_cast<int32_t>(gCam.pipe.streams[1].hw_frames);
    /* [12]/[13] are owned by MarbleCamera.cpp PM8008 first_err/ok. */
    native_camera_stats[14] = static_cast<int32_t>(gCam.pipe.smmu_cb);
    native_camera_stats[15] = static_cast<int32_t>(gCam.pipe.cci0_ver);
}

void csidIrqDispatch(uint32_t idx)
{
    int frameReady = 0;
    if (qcom_cam_pipeline_isr(&gCam.pipe, idx, &frameReady) && frameReady) {
        __atomic_fetch_add(&gCam.frameSeq[idx], 1u, __ATOMIC_RELEASE);
        thread_wakeup(reinterpret_cast<event_t>(const_cast<uint32_t *>(&gCam.frameSeq[idx])));
    }
    syncStats();
}

void csidLite0Isr(void *) { csidIrqDispatch(0u); }
void csidLite1Isr(void *) { csidIrqDispatch(1u); }

bool mapAllHardware()
{
    struct RegEntry { uint32_t id; uint64_t pa; size_t sz; };
    static const RegEntry kRegs[] = {
        { QCOM_CAM_REG_APPS_RSC,     SM8550_CAM_PA_APPS_RSC,     SM8550_CAM_SZ_APPS_RSC },
        { QCOM_CAM_REG_GCC,          SM8550_CAM_PA_GCC,          SM8550_CAM_SZ_GCC },
        { QCOM_CAM_REG_TLMM,         SM8550_CAM_PA_TLMM,         SM8550_CAM_SZ_TLMM },
        { QCOM_CAM_REG_CAMCC,        SM8550_CAM_PA_CAMCC,        SM8550_CAM_SZ_CAMCC },
        { QCOM_CAM_REG_CCI0,         SM8550_CAM_PA_CCI0,         SM8550_CAM_SZ_CCI },
        { QCOM_CAM_REG_CCI1,         SM8550_CAM_PA_CCI1,         SM8550_CAM_SZ_CCI },
#ifdef QCOM_CAM_SOC_SM7475
        /* marble: CSIPHY2 is rear OV64B40; no CSIPHY4 / CSID_WRAPPER in DTS */
        { QCOM_CAM_REG_CSIPHY3,      SM8550_CAM_PA_CSIPHY3,      SM8550_CAM_SZ_CSIPHY },
        { QCOM_CAM_REG_CSIPHY2,      SM8550_CAM_PA_CSIPHY2,      SM8550_CAM_SZ_CSIPHY },
#else
        { QCOM_CAM_REG_CSIPHY3,      SM8550_CAM_PA_CSIPHY3,      SM8550_CAM_SZ_CSIPHY },
        { QCOM_CAM_REG_CSIPHY4,      SM8550_CAM_PA_CSIPHY4,      SM8550_CAM_SZ_CSIPHY },
#endif
        { QCOM_CAM_REG_CSID_LITE0,   SM8550_CAM_PA_CSID_LITE0,   SM8550_CAM_SZ_CSID_LITE },
        { QCOM_CAM_REG_CSID_LITE1,   SM8550_CAM_PA_CSID_LITE1,   SM8550_CAM_SZ_CSID_LITE },
        { QCOM_CAM_REG_VFE_LITE0,    SM8550_CAM_PA_VFE_LITE0,    SM8550_CAM_SZ_VFE_LITE },
        { QCOM_CAM_REG_VFE_LITE1,    SM8550_CAM_PA_VFE_LITE1,    SM8550_CAM_SZ_VFE_LITE },
        { QCOM_CAM_REG_APPS_SMMU,    SM8550_CAM_PA_APPS_SMMU,    SM8550_CAM_SZ_APPS_SMMU },
        { QCOM_CAM_REG_CSID_WRAPPER, SM8550_CAM_PA_CSID_WRAPPER, SM8550_CAM_SZ_CSID_WRAPPER },
    };
    for (const auto &e : kRegs) {
        if (!mapRegion(gCam.reg[e.id], e.pa, e.sz)) return false;
    }
    return mapRegion(gCam.cmdDb, SM8550_CAM_PA_CMD_DB, SM8550_CAM_SZ_CMD_DB);
}

void unmapAllHardware()
{
    for (uint32_t i = 0; i < QCOM_CAM_REG_COUNT; i++) unmapRegion(gCam.reg[i]);
    unmapRegion(gCam.cmdDb);
}

} // namespace

namespace {

uint8_t *copyCmdDb()
{
    uint8_t *dbCopy = static_cast<uint8_t *>(IOMallocData(SM8550_CAM_SZ_CMD_DB));
    if (!dbCopy) return nullptr;
    for (uint32_t off = 0u; off < SM8550_CAM_SZ_CMD_DB; off += 4u) {
        const uint32_t w = *reinterpret_cast<volatile uint32_t *>(gCam.cmdDb.va + off);
        memcpy(dbCopy + off, &w, 4u);
    }
    return dbCopy;
}

QcomCamOps makeOps()
{
    return QcomCamOps{
        &gCam,
        mmioRd32,
        mmioWr32,
        opsUdelay,
        opsMsleep,
        nullptr,
        nullptr,
        opsSmmuLock,
        opsSmmuUnlock,
    };
}

void cleanupHardware()
{
    unmapAllHardware();
    gCam.mapped = false;
    gCam.suppliesVoted = false;
    if (gCam.lock) {
        IOLockFree(gCam.lock);
        gCam.lock = nullptr;
    }
}

} // namespace

/* Vote camera RPMh rails and CX/MX before board code touches TLMM/PM8008 I2C. */
extern "C" int qcom_camera_prepare_supplies(void)
{
    if (gCam.initialized) return 0;
    if (!gCam.lock) {
        gCam.lock = IOLockAlloc();
        if (!gCam.lock) {
            native_camera_stats[0] = -1;
            return -1;
        }
    }
    if (!gCam.mapped) {
        if (!mapAllHardware()) {
            cleanupHardware();
            native_camera_stats[0] = -2;
            return -2;
        }
        gCam.mapped = true;
    }
    if (gCam.suppliesVoted) return 0;

    uint8_t *dbCopy = copyCmdDb();
    if (!dbCopy) {
        cleanupHardware();
        native_camera_stats[0] = -3;
        return -3;
    }
    const QcomCamOps ops = makeOps();
    qcom_cam_pipeline_init(&gCam.pipe, &ops);
    const int rc = qcom_cam_vote_rails(&ops, dbCopy, SM8550_CAM_SZ_CMD_DB, kDefaultTcsIdx,
                                       &gCam.pipe.bringup);
    IOFreeData(dbCopy, SM8550_CAM_SZ_CMD_DB);
    if (rc != 0) {
        cleanupHardware();
        native_camera_stats[0] = -10 + rc;
        return rc;
    }
    gCam.suppliesVoted = true;
    return 0;
}

extern "C" int qcom_camera_probe(void)
{
    if (gCam.initialized) return 0;
    const int prep_rc = qcom_camera_prepare_supplies();
    if (prep_rc != 0) return prep_rc;

    uint8_t *dbCopy = copyCmdDb();
    if (!dbCopy) {
        cleanupHardware();
        native_camera_stats[0] = -3;
        return -3;
    }

    const QcomCamOps ops = makeOps();
    qcom_cam_pipeline_init(&gCam.pipe, &ops);

    const int rc = qcom_cam_pipeline_bringup(&gCam.pipe, dbCopy, SM8550_CAM_SZ_CMD_DB, kDefaultTcsIdx);
    IOFreeData(dbCopy, SM8550_CAM_SZ_CMD_DB);
    if (rc != 0) {
        native_camera_stats[0] = -10 + rc;
        syncStats();
        cleanupHardware();
        return rc;
    }
    native_camera_stats[0] = 1;

    /* Pre-allocate shared 40-bit ping-pong DMA pool (immune to runtime fragmentation) */
    (void)allocSharedDma(gCam.sharedDma[0], kSharedDmaBytes);
    (void)allocSharedDma(gCam.sharedDma[1], kSharedDmaBytes);

    /* Attach hardware CSID_LITE interrupts (GIC INTID = SPI + 32, edge-rising per sm8550.dtsi). */
    if (&armcpu_spi_attach) {
        uint64_t flags = 0u;
        if (armcpu_spi_attach(32u + SM8550_CAM_SPI_CSID_LITE0, true, csidLite0Isr, nullptr,
                              &gCam.irqIntid[0], &flags) == 0) {
            gCam.irqAttached[0] = true;
        }
        if (armcpu_spi_attach(32u + SM8550_CAM_SPI_CSID_LITE1, true, csidLite1Isr, nullptr,
                              &gCam.irqIntid[1], &flags) == 0) {
            gCam.irqAttached[1] = true;
        }
    }

    /* Park both sensors safely in low-power reset with MCLK2/MCLK4 gated until streaming starts */
    qcom_cam_pipeline_idle(&gCam.pipe);
    gCam.initialized = true;
    native_camera_stats[0] = 2;
    syncStats();
    return 0;
}

extern "C" void qcom_camera_rear_scan(void)
{
    if (!gCam.initialized) return;
    qcom_cam_pipeline_wake(&gCam.pipe);
    {
        uint8_t f[2] = {0, 0};
        const uint32_t fe = qcom_cam_cci_read_reg(&gCam.pipe.ops, QCOM_CAM_REG_CCI0, 0u, 0x10u,
                                                  0x0000u, 2u, f, 2u);
        IOLog("MarbleCamera: scan m0 addr=0x10 e=%x id=%02x%02x\n", fe, f[0], f[1]);
    }
    static const uint8_t addrs[] = {0x10, 0x20, 0x3c, 0x6c};
    for (unsigned i = 0; i < sizeof(addrs) / sizeof(addrs[0]); ++i) {
        uint8_t b[4] = {0, 0, 0, 0};
        const uint32_t e2 = qcom_cam_cci_read_reg(&gCam.pipe.ops, QCOM_CAM_REG_CCI0, 1u, addrs[i],
                                                  0x0000u, 2u, b, 2u);
        uint8_t c[4] = {0, 0, 0, 0};
        const uint32_t e3 = qcom_cam_cci_read_reg(&gCam.pipe.ops, QCOM_CAM_REG_CCI0, 1u, addrs[i],
                                                  0x300Au, 2u, c, 2u);
        IOLog("MarbleCamera: scan m1 addr=0x%02x e0=%x id0=%02x%02x e1=%x id1=%02x%02x\n",
              addrs[i], e2, b[0], b[1], e3, c[0], c[1]);
    }
}

extern "C" void qcom_camera_shutdown(void)
{
    if (!gCam.initialized && !gCam.lock) return;
    if (gCam.lock) IOLockLock(gCam.lock);
    qcom_cam_pipeline_idle(&gCam.pipe);
    /* Quiesce VFE/CSID DMA before removing SMMU translations. */
    qcom_cam_pipeline_stop(&gCam.pipe, 0u);
    qcom_cam_pipeline_stop(&gCam.pipe, 1u);
    teardownCameraSmmu();
    freeSharedDma(gCam.sharedDma[0]);
    freeSharedDma(gCam.sharedDma[1]);
    unmapAllHardware();
    gCam.mapped = false;
    gCam.suppliesVoted = false;
    gCam.initialized = false;
    IOLock *lk = gCam.lock;
    gCam.lock = nullptr;
    if (lk) {
        IOLockUnlock(lk);
        IOLockFree(lk);
    }
    native_camera_stats[0] = 0;
}

extern "C" int qcom_camera_start(uint32_t idx)
{
    if (!gCam.initialized || idx >= QCOM_CAM_ACTIVE_STREAMS) return -1;
    IOLockLock(gCam.lock);
    if (!gCam.sharedDma[0].va || !gCam.sharedDma[1].va) {
        if (!allocSharedDma(gCam.sharedDma[0], kSharedDmaBytes) ||
            !allocSharedDma(gCam.sharedDma[1], kSharedDmaBytes)) {
            IOLog("MarbleCamera: shared DMA alloc failed bytes=%zu mask=0x%llx\n",
                  kSharedDmaBytes, (unsigned long long)kDmaMask32);
            IOLockUnlock(gCam.lock);
            return -2;
        }
    }
    IOLog("MarbleCamera: dma pa0=0x%llx pa1=0x%llx bytes=%zu\n",
          (unsigned long long)gCam.sharedDma[0].pa,
          (unsigned long long)gCam.sharedDma[1].pa, kSharedDmaBytes);
    const int m0 = mapCameraDma(0u);
    const int m1 = m0 ? m0 : mapCameraDma(1u);
    if (m0 || m1) {
        IOLog("MarbleCamera: smmu dma map failed m0=%d m1=%d\n", m0, m1);
        IOLockUnlock(gCam.lock);
        return -3;
    }
    const int arc = qcom_cam_pipeline_attach_dma(
        &gCam.pipe, idx,
        gCam.sharedDma[0].va, gCam.smmuIova[0],
        gCam.sharedDma[1].va, gCam.smmuIova[1],
        static_cast<uint32_t>(kSharedDmaBytes), 1);
    if (arc != 0) {
        IOLog("MarbleCamera: attach_dma rc=%d\n", arc);
        IOLockUnlock(gCam.lock);
        return arc;
    }
    memset(gCam.sharedDma[0].va, 0, kSharedDmaBytes);
    memset(gCam.sharedDma[1].va, 0, kSharedDmaBytes);
    dcacheCleanInv(gCam.sharedDma[0].va, kSharedDmaBytes);
    dcacheCleanInv(gCam.sharedDma[1].va, kSharedDmaBytes);
    __atomic_store_n(&gCam.frameSeq[idx], 0u, __ATOMIC_RELEASE);
    const int rc = qcom_cam_pipeline_start(&gCam.pipe, idx);
    const QcomCamStreamState &st = gCam.pipe.streams[idx];
    const QcomCamSensorDesc *sd = qcom_cam_sensor_desc(st.sensor_id);
    uint32_t top = 0, rx = 0, rd = 0, bd = 0;
    if (sd) {
        top = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, sd->csid_region, CSID780_TOP_IRQ_STATUS);
        rx  = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, sd->csid_region, CSID780_RX_IRQ_STATUS);
        rd  = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, sd->csid_region, CSID780_RDI_IRQ_STATUS(0U));
        bd  = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, sd->csid_region, CSID780_BUF_DONE_IRQ_STATUS);
    }
    uint32_t phy_rst = 0, phy_lane = 0, phy_cfg = 0, s0100 = 0xFFFF;
    if (sd) {
        phy_rst  = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, sd->csiphy_region, 0x1000U);
        phy_lane = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, sd->csiphy_region, 0x1014U);
        phy_cfg  = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, sd->csiphy_region, 0x1018U);
        uint8_t b = 0;
        if (qcom_cam_cci_read_reg(&gCam.pipe.ops, sd->cci_region, sd->cci_master, sd->i2c_addr7,
                                  0x0100U, 2U, &b, 1U) == 0U) s0100 = b;
    }
    IOLog("MarbleCamera: pipeline_start(%u) rc=%d smmu_cb=0x%x wr_ok=%u wr_err=0x%x csid_ver=0x%x rst=%d isr=%u top=%x rx=%x rdi=%x bd=%x phy_rst=%x lane=%x cfg=%x s0100=%x cbcr(csiphy2=%x csiphy3=%x csid=%x ife=%x) pll0=%x pll2=%x\n",
          idx, rc, gCam.pipe.smmu_cb, st.sensor_wr_ok, st.sensor_wr_err, st.csid_ver,
          (int)st.rst_done, st.isr_count, top, rx, rd, bd, phy_rst, phy_lane, phy_cfg, s0100,
          gCam.pipe.bringup.csiphy2_cbcr, gCam.pipe.bringup.csiphy3_cbcr,
          gCam.pipe.bringup.csid_cbcr, gCam.pipe.bringup.ife_lite_cbcr,
          gCam.pipe.bringup.pll0_mode, gCam.pipe.bringup.pll2_mode);
    if (sd && sd->id == QCOM_CAM_REAR_MAIN) {
        uint8_t r[14] = {0};
        static const uint16_t kRearRegs[14] = {0x0102U, 0x0103U, 0x0305U, 0x0316U,
            0x3808U, 0x3809U, 0x380AU, 0x380BU, 0x380CU, 0x380DU, 0x380EU, 0x380FU, 0x3820U, 0x3821U};
        for (unsigned i = 0; i < 14U; ++i) {
            (void)qcom_cam_cci_read_reg(&gCam.pipe.ops, sd->cci_region, sd->cci_master, sd->i2c_addr7,
                                        kRearRegs[i], 2U, &r[i], 1U);
        }
        const uint32_t m2c = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, QCOM_CAM_REG_CAMCC, CAMCC_MCLK2_CBCR);
        const uint32_t m2r = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, QCOM_CAM_REG_CAMCC, CAMCC_MCLK2_RCGR);
#ifdef QCOM_CAM_SOC_SM7475
        const uint32_t m5c = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, QCOM_CAM_REG_CAMCC, CAMCC_MCLK5_CBCR);
        const uint32_t m5r = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, QCOM_CAM_REG_CAMCC, CAMCC_MCLK5_RCGR);
#else
        const uint32_t m5c = 0U;
        const uint32_t m5r = 0U;
#endif
        const uint32_t rxcfg = gCam.pipe.ops.rd32(gCam.pipe.ops.ctx, sd->csid_region, CSID780_RX_CFG0);
        IOLog("MarbleCamera: rear_regs 0102=%x 0103=%x 0305=%x 0316=%x 3808=%x%x 380a=%x%x 380c=%x%x 380e=%x%x 3820=%x 3821=%x mclk2(cbcr=%x rcgr=%x) mclk5(cbcr=%x rcgr=%x) csid_rx_cfg0=%x\n",
              r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13],
              m2c, m2r, m5c, m5r, rxcfg);
    }
    syncStats();
    IOLockUnlock(gCam.lock);
    return rc;
}

extern "C" void qcom_camera_stop(uint32_t idx)
{
    if (!gCam.initialized || idx >= QCOM_CAM_ACTIVE_STREAMS) return;
    IOLockLock(gCam.lock);
    qcom_cam_pipeline_stop(&gCam.pipe, idx);
    thread_wakeup(reinterpret_cast<event_t>(const_cast<uint32_t *>(&gCam.frameSeq[idx])));
    const QcomCamStreamState &s = gCam.pipe.streams[idx];
    IOLog("MarbleCamera: irq_diag%u top=%x rx=%x rdi=%x bd=%x isr=%u\n",
          idx, s.top_irq_or, s.rx_irq_or, s.rdi_irq_or, s.bd_irq_or, s.isr_count);
    syncStats();
    IOLockUnlock(gCam.lock);
}

extern "C" void qcom_camera_idle(void)
{
    if (!gCam.initialized) return;
    IOLockLock(gCam.lock);
    qcom_cam_pipeline_idle(&gCam.pipe);
    syncStats();
    IOLockUnlock(gCam.lock);
}

extern "C" int qcom_camera_copy_nv12(uint32_t idx, uint8_t *nv12_dst, uint32_t dst_w, uint32_t dst_h)
{
    if (!gCam.initialized || idx >= QCOM_CAM_ACTIVE_STREAMS || !nv12_dst) return -1;
    IOLockLock(gCam.lock);
    const QcomCamStreamState &s = gCam.pipe.streams[idx];
    if (s.hw_frames == 0u || !s.dma_va[s.ready_buf & 1u]) {
        IOLockUnlock(gCam.lock);
        return -2;
    }
    dcacheInval(s.dma_va[s.ready_buf & 1u], frameInvalBytes(s));
    {
        const uint8_t *raw = s.dma_va[s.ready_buf & 1u];
        uint64_t rsum = 0; uint32_t rnz = 0, rmin = 255u, rmax = 0u;
        for (uint32_t i = 0; i < 65536u; ++i) {
            const uint32_t v = raw[i];
            rsum += v; if (v) ++rnz;
            if (v < rmin) rmin = v; if (v > rmax) rmax = v;
        }
        IOLog("MarbleCamera: raw sample sum=%llu nz=%u min=%u max=%u first=%02x %02x %02x %02x %02x %02x %02x %02x\n",
              (unsigned long long)rsum, rnz, rmin, rmax,
              raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7]);
    }
    const int rc = qcom_cam_pipeline_copy_nv12(&gCam.pipe, idx, nv12_dst, dst_w, dst_h);
    IOLockUnlock(gCam.lock);
    return rc;
}

extern "C" int qcom_camera_copy_yuy2(uint32_t idx, uint8_t *yuy2_dst, uint32_t dst_w, uint32_t dst_h)
{
    if (!gCam.initialized || idx >= QCOM_CAM_ACTIVE_STREAMS || !yuy2_dst) return -1;
    IOLockLock(gCam.lock);
    const QcomCamStreamState &s = gCam.pipe.streams[idx];
    if (s.hw_frames == 0u || !s.dma_va[s.ready_buf & 1u]) {
        IOLockUnlock(gCam.lock);
        return -2;
    }
    dcacheInval(s.dma_va[s.ready_buf & 1u], frameInvalBytes(s));
    const int rc = qcom_cam_pipeline_copy_yuy2(&gCam.pipe, idx, yuy2_dst, dst_w, dst_h);
    IOLockUnlock(gCam.lock);
    return rc;
}

extern "C" int qcom_camera_grab_yuy2(uint32_t idx, uint8_t *yuy2_dst, uint32_t dst_w, uint32_t dst_h,
                                     uint32_t *last_seq, uint32_t timeout_ms)
{
    if (!gCam.initialized || idx >= QCOM_CAM_ACTIVE_STREAMS || !yuy2_dst) return -1;
    const uint32_t prev = last_seq ? *last_seq : 0u;
    uint32_t cur = __atomic_load_n(&gCam.frameSeq[idx], __ATOMIC_ACQUIRE);

    if (last_seq && cur == prev && timeout_ms > 0u) {
        event_t ev = reinterpret_cast<event_t>(const_cast<uint32_t *>(&gCam.frameSeq[idx]));
        (void)assert_wait_timeout(ev, THREAD_UNINT, timeout_ms, 1000000u);
        cur = __atomic_load_n(&gCam.frameSeq[idx], __ATOMIC_ACQUIRE);
        if (cur != prev) {
            (void)thread_wakeup_thread(ev, current_thread());
        }
        (void)thread_block(THREAD_CONTINUE_NULL);
        cur = __atomic_load_n(&gCam.frameSeq[idx], __ATOMIC_ACQUIRE);
    }

    const int rc = qcom_camera_copy_yuy2(idx, yuy2_dst, dst_w, dst_h);
    if (rc != 0) return rc;
    const bool fresh = (cur != prev);
    if (last_seq) *last_seq = cur;
    return fresh ? 1 : 0;
}

extern "C" int qcom_camera_copy_raw(uint32_t idx, uint8_t *raw_dst, size_t dst_bytes,
                                    uint32_t *last_seq, uint32_t timeout_ms)
{
    if (!gCam.initialized || idx >= QCOM_CAM_ACTIVE_STREAMS || !raw_dst) return -1;
    const uint32_t prev = last_seq ? *last_seq : 0u;
    uint32_t cur = __atomic_load_n(&gCam.frameSeq[idx], __ATOMIC_ACQUIRE);
    if (last_seq && cur == prev && timeout_ms > 0u) {
        event_t ev = reinterpret_cast<event_t>(const_cast<uint32_t *>(&gCam.frameSeq[idx]));
        (void)assert_wait_timeout(ev, THREAD_UNINT, timeout_ms, 1000000u);
        cur = __atomic_load_n(&gCam.frameSeq[idx], __ATOMIC_ACQUIRE);
        if (cur != prev) {
            (void)thread_wakeup_thread(ev, current_thread());
        }
        (void)thread_block(THREAD_CONTINUE_NULL);
        cur = __atomic_load_n(&gCam.frameSeq[idx], __ATOMIC_ACQUIRE);
    }
    IOLockLock(gCam.lock);
    const QcomCamStreamState &s = gCam.pipe.streams[idx];
    const QcomCamSensorDesc *d = qcom_cam_sensor_desc(s.sensor_id);
    const uint8_t *src = s.dma_va[s.ready_buf & 1u];
    if (!d || s.hw_frames == 0u || !src || dst_bytes < d->raw_bytes) {
        IOLockUnlock(gCam.lock);
        return -2;
    }
    dcacheInval(src, frameInvalBytes(s));
    memcpy(raw_dst, src, d->raw_bytes);
    IOLockUnlock(gCam.lock);
    if (last_seq) *last_seq = cur;
    return cur != prev ? 1 : 0;
}

extern "C" int qcom_camera_set_exposure(uint32_t idx, uint32_t lines)
{
    if (!gCam.initialized || idx >= QCOM_CAM_ACTIVE_STREAMS) return -1;
    IOLockLock(gCam.lock);
    const uint32_t err = qcom_cam_sensor_set_exposure(&gCam.pipe.ops, gCam.pipe.streams[idx].sensor_id, lines);
    IOLockUnlock(gCam.lock);
    return err == 0u ? 0 : -2;
}

extern "C" int qcom_camera_set_gain(uint32_t idx, uint16_t gain_reg)
{
    if (!gCam.initialized || idx >= QCOM_CAM_ACTIVE_STREAMS) return -1;
    IOLockLock(gCam.lock);
    const uint32_t err = qcom_cam_sensor_set_gain(&gCam.pipe.ops, gCam.pipe.streams[idx].sensor_id, gain_reg);
    IOLockUnlock(gCam.lock);
    return err == 0u ? 0 : -2;
}

extern "C" void qcom_camera_get_info(QcomCameraInfo *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->powered_up      = gCam.pipe.powered_up;
    out->sensors_awake   = gCam.pipe.sensors_awake;
    out->smmu_cb         = gCam.pipe.smmu_cb;
    out->cci0_ver        = gCam.pipe.cci0_ver;
    out->cci1_ver        = gCam.pipe.cci1_ver;
    out->rear_probed     = gCam.pipe.streams[0].probed;
    out->rear_chip_id    = gCam.pipe.streams[0].chip_id;
    out->rear_probe_err  = gCam.pipe.streams[0].probe_err;
    out->front_probed    = gCam.pipe.streams[1].probed;
    out->front_chip_id   = gCam.pipe.streams[1].chip_id;
    out->front_probe_err = gCam.pipe.streams[1].probe_err;
    out->depth_probed    = gCam.pipe.depth_probed;
    out->depth_chip_id   = gCam.pipe.depth_chip_id;
    out->rear_frames     = gCam.pipe.streams[0].hw_frames;
    out->front_frames    = gCam.pipe.streams[1].hw_frames;
    out->rear_isr_count  = gCam.pipe.streams[0].isr_count;
    out->front_isr_count = gCam.pipe.streams[1].isr_count;
    out->rear_streaming  = static_cast<uint32_t>(gCam.pipe.streams[0].streaming);
    out->front_streaming = static_cast<uint32_t>(gCam.pipe.streams[1].streaming);
    out->bringup_error   = gCam.pipe.bringup.error;
    out->cci0_rst_ok     = gCam.pipe.cci0_rst_ok;
}
