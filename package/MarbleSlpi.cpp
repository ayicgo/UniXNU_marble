// SPDX-License-Identifier: BSD-2-Clause-Patent
// Sensor hub: boots the SLPI (SSC) and runs the sensor client. Boot argument marble-slpi=<level>:
//   1 survey only (reads), 2 boot the SLPI and GLINK, 3 + QRTR (HELLO, servers), 4 + the SSC client (accelerometer stream)
// The SM8550/SM7475 values come from firmware/marble_live.dts (slpi_pas@2400000, qcom,smp2p-dsps, mpss/dsps IPCC client 4); the firmware is
// slpi2.mbn (slpi2.mdt + .bNN assembled by tools/assemble_qcom_mdt_mbn.py) staged under the Data addon prefix firmware/slpi/.
// The structure follows UniXNU-gts7xlwifi package/T970Sensors.cpp (SM8250), rewritten for this board's SMEM/IPCC/GLINK layer.
//
// Expected blocker, as on gts7xlwifi: the SSC drivers run in the "sensorspd" user PD, which Android starts with sscrpcd over FastRPC and which
// reads its registry from APPS files. Without it the sensor service may never appear; level 3 records which QRTR services do, and level 4
// lists which SUIDs the hub offers.
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/thread.h>
#include <sys/errno.h>
#include <sys/vnode.h>
#include <sys/uio.h>
#include <sys/fcntl.h>
#include <pexpert/pexpert.h>
extern "C" {
#include "QcomGlink.h"
#include "QcomMdt.h"
#include "QcomScm.h"
#include "QcomSmem.h"
#include "QcomSmp2p.h"
#include "MarbleSsc.h"
extern volatile int marble_addon_install_result;
int marble_adsp_qmp_send(const char *text);
int marble_adsp_rail_vote(int on);
void marble_sensors_feed(int32_t xMilliG, int32_t yMilliG, int32_t zMilliG);
// [0] stage (negative: failed step), [1] last error, [2] doorbells, [3] slave-kernel bits (-1 no item), [4] survey items, [5] load_state result,
// [6] firmware KiB, [7] ms to ready, [8] GLINK in, [9] GLINK out, [10] router up | version<<14 | broken<<15, [11] unknown opens,
// [12] QRTR packets, [13] remote node | servers<<16, [14] sensor service node<<16|port, [15] last SSC response
volatile int32_t marble_slpi[16];
extern volatile int32_t native_adsp_stats[16];
volatile int32_t marble_slpi_servers[8];
// [0] QMI responses, [1] report indications, [2] events, [3] last event msg id, [4] SUID events, [5] last SSC result, [6] other QMI, [7] lookups sent
volatile int32_t marble_slpi_ssc[8];
char marble_slpi_text[200];
// accelerometer samples: [0] count, [1..3] mg, [4..6] raw mm/s^2, [7] status
volatile int32_t marble_slpi_accel[8];
}
extern "C" void marble_ipcc_forward(uint32_t);

namespace {
enum Stage {
    StMapped = 1, StSurveyed = 2, StFirmware = 3, StSmp2p = 4, StDoorbells = 5, StLoadState = 6, StRails = 7, StLoaded = 8,
    StStarted = 9, StReady = 10, StGlink = 11, StChannel = 12, StRouter = 13, StService = 14, StSuid = 15, StStream = 16,
};
constexpr uint64_t kSmem = 0x80900000, kSmemSize = 0x200000, kMutex = 0x1f40000 + 3 * 0x1000, kIpcc = 0xed18000;
constexpr uint64_t kSlpiBase = 0x88000000, kSlpiSize = 0x1900000;
constexpr uint32_t kPasSlpi = 12, kRemotePid = 3, kItemIn = 481, kItemOut = 430, kItemCrash = 424;
constexpr uint32_t kItemGlinkDesc = 478, kItemGlinkTx = 479, kItemGlinkRx = 480, kGlinkFifo = 0x4000;
constexpr uint32_t kClientSlpi = 4;
constexpr uint32_t kFatal = 1u << 0, kReady = 1u << 1, kHandover = 1u << 2;
constexpr uint32_t kEvSmp2p = 1, kEvGlink = 2;
constexpr uint32_t kPortSuid = 0x4001, kPortAccel = 0x4002;
constexpr uint32_t kIntentSize = 0x4400, kIntentCount = 6, kTxSlots = 16, kTxBytes = 1280;
#define MARBLE_SLPI_FIRMWARE "/private/var/ngpu/firmware/slpi/slpi2.mbn"

struct Window {IOMemoryMap *map; volatile uint8_t *va;};
bool mapWindow(Window &w, uint64_t base, uint64_t size, IOOptionBits cache = kIOMapInhibitCache) {
    IODeviceMemory *memory = IODeviceMemory::withRange(base, size);
    w.map = memory ? memory->map(kIOMapAnywhere | cache) : nullptr;
    if (memory) memory->release();
    w.va = w.map ? reinterpret_cast<volatile uint8_t *>(w.map->getVirtualAddress()) : nullptr;
    return w.va != nullptr;
}
void unmap(Window &w) {if (w.map) w.map->release(); w = {};}
uint32_t rd(const Window &w, uint64_t at) {return *reinterpret_cast<volatile uint32_t *>(w.va + at);}
void wr(const Window &w, uint64_t at, uint32_t value) {*reinterpret_cast<volatile uint32_t *>(w.va + at) = value; __asm__ volatile("dsb sy" ::: "memory");}
void fail(int step, int error) {IOLog("MarbleSLPI fail stage=%d error=%d\n", step, error); marble_slpi[1] = error; marble_slpi[0] = -step;}
void stage(int value) {if (marble_slpi[0] >= 0 && value > marble_slpi[0]) {marble_slpi[0] = value; IOLog("MarbleSLPI stage=%d\n", value);}}
void note(const char *prefix, const char *text) {snprintf(marble_slpi_text, sizeof marble_slpi_text, "%s%s", prefix, text);}

Window gSmemW, gMutex, gIpcc;
QcomSmem gSmem;
QcomSmemPartition gPart;
QcomSmp2p gP2p;
QcomGlink gGlink;
bool gGlinkStarted;
volatile uint32_t gPending;
unsigned gLevel;
uint32_t gSlave;
bool gHandedOver;

void wake(uint32_t bits) {
    __atomic_fetch_or(&gPending, bits, __ATOMIC_RELEASE);
    thread_wakeup((event_t)&gPending);
}
uint32_t eventFor(uint32_t id) {
    if (id == qcom_ipcc_id(kClientSlpi, QCOM_IPCC_SIGNAL_SMP2P)) return kEvSmp2p;
    if (id == qcom_ipcc_id(kClientSlpi, QCOM_IPCC_SIGNAL_GLINK_QMP)) return kEvGlink;
    return 0;
}
uint32_t waitEvents(uint32_t ms) {
    uint32_t bits = __atomic_exchange_n(&gPending, 0, __ATOMIC_ACQ_REL);
    if (bits) return bits;
    assert_wait_timeout((event_t)&gPending, THREAD_UNINT, ms, kMillisecondScale);
    bits = __atomic_exchange_n(&gPending, 0, __ATOMIC_ACQ_REL);
    if (bits) {clear_wait(current_thread(), THREAD_AWAKENED); return bits;}
    thread_block(THREAD_CONTINUE_NULL);
    return __atomic_exchange_n(&gPending, 0, __ATOMIC_ACQ_REL);
}
void ring(uint32_t client, uint32_t signal) {wr(gIpcc, QCOM_IPCC_SEND, qcom_ipcc_id(client, signal));}
void kickGlink(void *) {ring(kClientSlpi, QCOM_IPCC_SIGNAL_GLINK_QMP);}
void kickSmp2p() {ring(kClientSlpi, QCOM_IPCC_SIGNAL_SMP2P);}

bool lockSmem() {
    for (unsigned i = 0; i < 1000; ++i) {
        wr(gMutex, 0, 1);
        if (rd(gMutex, 0) == 1) return true;
        IODelay(10);
    }
    return false;
}
void unlockSmem() {wr(gMutex, 0, 0);}
int allocItem(uint16_t item, uint32_t size) {
    if (!lockSmem()) return -16;
    const int rc = qcom_smem_alloc(&gSmem, &gPart, item, size);
    unlockSmem();
    return rc == QcomSmemExists ? 0 : rc;
}
volatile uint8_t *item(uint16_t id, uint32_t *size) {
    uint32_t at = 0, bytes = 0;
    if (qcom_smem_find(&gSmem, &gPart, id, &at, &bytes)) return nullptr;
    if (size) *size = bytes;
    return gSmemW.va + at;
}
void readCrashReason() {
    QcomSmemPartition global;
    uint32_t at = 0, size = 0;
    if (qcom_smem_partition(&gSmem, QCOM_SMEM_HOST_GLOBAL, QCOM_SMEM_HOST_GLOBAL, &global) ||
        qcom_smem_find(&gSmem, &global, kItemCrash, &at, &size) || !size) return;
    char text[80];
    size_t n = 0;
    for (; n < sizeof text - 1 && n < size; ++n) {const char c = (char)gSmemW.va[at + n]; if (!c) break; text[n] = c >= 32 && c < 127 ? c : '.';}
    text[n] = 0;
    if (n) note("crash: ", text);
}

struct ScmResult {int64_t x0; uint64_t x1;};
ScmResult scm(uint32_t command, uint32_t arginfo, uint64_t a, uint64_t b, uint64_t c) {
    ScmResult result = {-1, 0};
    for (unsigned busy = 0; busy < 20; ++busy) {
        uint64_t function = qcom_scm_fn(QCOM_SCM_SVC_PIL, command), session = 0;
        unsigned resumes = 0;
        for (;;) {
            register uint64_t x0 __asm__("x0") = function, x1 __asm__("x1") = arginfo, x2 __asm__("x2") = a, x3 __asm__("x3") = b,
                              x4 __asm__("x4") = c, x5 __asm__("x5") = 0, x6 __asm__("x6") = session, x7 __asm__("x7") = 0;
            __asm__ volatile("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3), "+r"(x4), "+r"(x5), "+r"(x6), "+r"(x7)
                             :: "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
            result = {(int64_t)x0, x1};
            if ((int64_t)x0 != QCOM_SCM_INTERRUPTED || ++resumes > 100000) break;
            function = QCOM_SCM_INTERRUPTED;
            session = x6;
        }
        if (result.x0 != QCOM_SCM_V2_EBUSY) break;
        IOSleep(30);
    }
    return result;
}
bool scmOk(const ScmResult &r) {return r.x0 == 0 && r.x1 == 0;}
void cleanToPoc(const void *start, size_t length) {
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const uintptr_t line = static_cast<uintptr_t>(4) << ((ctr >> 16) & 15);
    for (uintptr_t a = reinterpret_cast<uintptr_t>(start) & ~(line - 1); a < reinterpret_cast<uintptr_t>(start) + length; a += line)
        __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

// ---- the firmware image, read from the Data addon file ----
struct Image {vnode_t vp; uint64_t size; QcomMdtImage mdt; IOBufferMemoryDescriptor *meta;};
Image gImage;
int fileRead(void *context, uint64_t offset, void *to, size_t length) {
    Image *image = static_cast<Image *>(context);
    if (offset > image->size || length > image->size - offset) return EINVAL;
    int resid = 0;
    vfs_context_t ctx = vfs_context_kernel();
    int error = vn_rdwr(UIO_READ, image->vp, (caddr_t)to, (int)length, (off_t)offset, UIO_SYSSPACE, IO_NOAUTH, vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
    return error ? error : resid ? EIO : 0;
}
void release(Image &image) {
    if (image.meta) {image.meta->complete(); image.meta->release();}
    if (image.vp) vnode_close(image.vp, FREAD, vfs_context_kernel());
    image.vp = nullptr; image.meta = nullptr;
}
int openImage(Image &image) {
    vfs_context_t ctx = vfs_context_kernel();
    int error = vnode_open(MARBLE_SLPI_FIRMWARE, FREAD, 0, 0, &image.vp, ctx);
    if (error) {image.vp = nullptr; return error;}
    struct vnode_attr va;
    VATTR_INIT(&va);
    VATTR_WANTED(&va, va_data_size);
    error = vnode_getattr(image.vp, &va, ctx);
    if (error || vnode_vtype(image.vp) != VREG || !va.va_data_size) {vnode_close(image.vp, FREAD, ctx); image.vp = nullptr; return error ? error : EINVAL;}
    image.size = va.va_data_size;
    error = qcom_mdt_parse(&image.mdt, image.size, fileRead, &image);
    return error ? 1000 - error : 0;
}
int openFirmware(Image &image) {
    static const uint32_t pauses[] = {1, 2, 4, 8, 16, 30, 30, 30};
    for (unsigned i = 0;; ++i) {
        if (__atomic_load_n(&marble_addon_install_result, __ATOMIC_ACQUIRE) == 1) {
            const int rc = openImage(image);
            if (!rc || (rc != ENOENT && rc != ENXIO && rc != EIO)) return rc;
        }
        if (i == sizeof pauses / sizeof pauses[0]) return ENOENT;
        IOSleep(pauses[i] * 1000);
    }
}
int authenticateHeader(Image &image) {
    const uint64_t bytes = qcom_mdt_metadata_size(&image.mdt);
    image.meta = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, (IOOptionBits)kIODirectionInOut | (IOOptionBits)kIOMemoryPhysicallyContiguous, bytes, 0xfffffffffffff000ull);
    if (!image.meta || image.meta->prepare() != kIOReturnSuccess) return -12;
    uint8_t *va = static_cast<uint8_t *>(image.meta->getBytesNoCopy());
    if (qcom_mdt_metadata(&image.mdt, fileRead, &image, va, bytes)) return -5;
    cleanToPoc(va, bytes);
    const uint64_t phys = image.meta->getPhysicalSegment(0, nullptr, kIOMemoryMapperNone);
    ScmResult r = scm(QCOM_SCM_PAS_INIT_IMAGE, qcom_scm_args(2, QCOM_SCM_VAL, QCOM_SCM_RW, 0), kPasSlpi, phys, 0);
    if (!scmOk(r)) return -1000 - (int)r.x1;
    if (image.mdt.relocatable && !scmOk(r = scm(QCOM_SCM_PAS_MEM_SETUP, qcom_scm_args(3, 0, 0, 0), kPasSlpi, kSlpiBase, qcom_mdt_span(&image.mdt))))
        return -2000 - (int)r.x1;
    return 0;
}
int loadSegments(Image &image) {
    Window region = {};
    if (!mapWindow(region, kSlpiBase, kSlpiSize, kIOMapWriteCombineCache)) return -12;
    constexpr size_t kChunk = 256 * 1024;
    uint8_t *bounce = static_cast<uint8_t *>(IOMallocData(kChunk));
    int rc = bounce ? 0 : -12;
    for (unsigned i = 0; !rc && i < image.mdt.count; ++i) {
        const QcomMdtSegment &s = image.mdt.segment[i];
        uint64_t at = 0;
        if (!s.load) continue;
        if (qcom_mdt_place(&image.mdt, i, kSlpiBase, kSlpiSize, &at)) {rc = -7; break;}
        uint8_t *to = const_cast<uint8_t *>(region.va) + at;
        for (uint64_t done = 0; !rc && done < s.file_size;) {
            const size_t n = s.file_size - done < kChunk ? (size_t)(s.file_size - done) : kChunk;
            if (fileRead(&image, s.file_offset + done, bounce, n)) {rc = -5; break;}
            memcpy(to + done, bounce, n);
            done += n;
        }
        if (!rc && s.memory_size > s.file_size) bzero(to + s.file_size, (size_t)(s.memory_size - s.file_size));
    }
    __asm__ volatile("dsb sy" ::: "memory");
    if (bounce) IOFreeData(bounce, kChunk);
    unmap(region);
    return rc;
}
void shutdownSlpi() {scm(QCOM_SCM_PAS_SHUTDOWN, qcom_scm_args(1, 0, 0, 0), kPasSlpi, 0, 0);}

// ---- QRTR and the sensor client (on this thread: GLINK callbacks run inside qcom_glink_poll) ----
struct Tx {uint32_t length; uint8_t data[kTxBytes];};
Tx *gTx;
uint32_t gTxHead, gTxCount;
QcomGlinkChannel *gRouter;
uint8_t *gRouterStorage;
uint32_t gRemoteNode = MARBLE_QRTR_NODE_BCAST;
bool gHelloSent, gHelloAnswered, gSnsFound;
uint32_t gServers, gSnsNode, gSnsPort;
uint16_t gTxn = 1;
int gClientState;
MarbleSuid gAccel;
uint32_t gHz = 25;
const char *const kSurvey[] = {"accel", "gyro", "mag", "ambient_light", "registry", "device_orient", "proximity", "pressure"};

bool queue(const uint8_t *data, size_t length) {
    if (!gTx || gTxCount == kTxSlots || length > kTxBytes) return false;
    Tx &t = gTx[(gTxHead + gTxCount) % kTxSlots];
    memcpy(t.data, data, length);
    t.length = (uint32_t)length;
    gTxCount++;
    return true;
}
void pump() {
    while (gTxCount && gRouter && gRouter->up) {
        Tx &t = gTx[gTxHead];
        if (qcom_glink_send(&gGlink, gRouter, t.data, t.length) != QcomGlinkOk) break;
        gTxHead = (gTxHead + 1) % kTxSlots;
        gTxCount--;
    }
}
void sendHello(uint32_t node) {
    uint8_t p[64];
    const size_t n = marble_qrtr_ctrl(p, sizeof p, MARBLE_QRTR_HELLO, MARBLE_QRTR_NODE_APPS, node, 0, 0, 0, 0);
    if (n) queue(p, n);
}
bool sendSns(uint32_t port, MarbleSuid suid, uint32_t msg_id, const uint8_t *payload, size_t payload_length) {
    uint8_t request[512], qmi[600], packet[kTxBytes];
    const size_t r = marble_sns_request(request, sizeof request, suid, msg_id, payload, payload_length);
    const size_t q = r ? marble_sns_qmi_request(qmi, sizeof qmi, gTxn++, request, r) : 0;
    const size_t p = q ? marble_qrtr_pack(packet, sizeof packet, MARBLE_QRTR_DATA, MARBLE_QRTR_NODE_APPS, port, gSnsNode, gSnsPort, 0, qmi, (uint32_t)q) : 0;
    return p && queue(packet, p);
}
void sscNote(const char *type, int n) {
    const size_t at = strnlen(marble_slpi_text, sizeof marble_slpi_text);
    if (at < sizeof marble_slpi_text - 1) snprintf(marble_slpi_text + at, sizeof marble_slpi_text - at, "%s%s:%d", at ? " " : "", type, n);
}
void askSuid() {
    const MarbleSuid suidSensor = {MARBLE_SUID_SENSOR_LOW, MARBLE_SUID_SENSOR_HIGH};
    for (const char *type : kSurvey) {
        uint8_t payload[64];
        const size_t n = marble_sns_suid_req(payload, sizeof payload, type, 1, 1);
        if (n && sendSns(kPortSuid, suidSensor, MARBLE_SNS_SUID_REQ, payload, n)) marble_slpi_ssc[7] = marble_slpi_ssc[7] + 1;
    }
    gClientState = 1;
}
void configure() {
    uint8_t payload[32];
    const size_t n = marble_sns_sensor_config(payload, sizeof payload, gHz);
    if (n && sendSns(kPortAccel, gAccel, MARBLE_SNS_STD_SENSOR_CONFIG, payload, n)) gClientState = 2;
}
void onEvent(void *, MarbleSuid suid, uint32_t msg_id, uint64_t, const uint8_t *payload, size_t length) {
    marble_slpi_ssc[2] = marble_slpi_ssc[2] + 1;
    marble_slpi_ssc[3] = (int32_t)msg_id;
    if (msg_id == MARBLE_SNS_SUID_EVENT) {
        char type[24];
        MarbleSuid found[4];
        const int n = marble_sns_suid_event(payload, length, type, sizeof type, found, 4);
        marble_slpi_ssc[4] = marble_slpi_ssc[4] + 1;
        sscNote(type, n);
        if (n > 0 && !strcmp(type, "accel") && gClientState < 2) {
            gAccel = found[0];
            stage(StSuid);
            if (gLevel >= 4) configure();
        }
        return;
    }
    if (msg_id == MARBLE_SNS_STD_SENSOR_EVENT && suid.low == gAccel.low && suid.high == gAccel.high) {
        uint32_t data[4];
        int32_t status = -1;
        if (marble_sns_sensor_event(payload, length, data, 4, &status) >= 3) {
            const int32_t raw[3] = {marble_f32_scale(data[0], 1000), marble_f32_scale(data[1], 1000), marble_f32_scale(data[2], 1000)};
            // Android reports the reaction to gravity (+9.8 m/s^2 up); iPadOS reports gravity, so every axis is negated. mm/s^2 -> mg.
            int32_t out[3];
            for (unsigned i = 0; i < 3; ++i) out[i] = (int32_t)((int64_t)(-raw[i]) * 1000 / 9807);
            const int32_t count = marble_slpi_accel[0] + 1;
            marble_slpi_accel[0] = count;
            for (unsigned i = 0; i < 3; ++i) {marble_slpi_accel[1 + i] = out[i]; marble_slpi_accel[4 + i] = raw[i];}
            marble_slpi_accel[7] = status;
            stage(StStream);
            marble_sensors_feed(out[0], out[1], out[2]);
        }
    }
}
void onData(const MarbleQrtrPacket &p) {
    if (p.confirm_rx) {
        uint8_t body[20] = {}, r[64];
        const uint32_t words[3] = {MARBLE_QRTR_RESUME_TX, MARBLE_QRTR_NODE_APPS, p.dst_port};
        memcpy(body, words, sizeof words);
        const size_t n = marble_qrtr_pack(r, sizeof r, MARBLE_QRTR_RESUME_TX, MARBLE_QRTR_NODE_APPS, p.dst_port, p.src_node, p.src_port, 0, body, sizeof body);
        if (n) queue(r, n);
    }
    MarbleQmiMessage m;
    if (marble_qmi_parse(p.payload, p.size, &m)) return;
    if (m.type == MARBLE_QMI_RESPONSE && m.msg == MARBLE_SNS_CLIENT_REQ) {
        uint16_t result = 0, error = 0; uint64_t client = 0; int32_t sns = -1;
        marble_slpi_ssc[0] = marble_slpi_ssc[0] + 1;
        if (!marble_sns_qmi_response(&m, &result, &error, &client, &sns)) {
            marble_slpi_ssc[5] = sns;
            marble_slpi[15] = result || error ? (int32_t)((uint32_t)result << 16 | error) : (int32_t)(0x10000000u | (uint32_t)(sns & 0xffff));
        }
        return;
    }
    if (m.type == MARBLE_QMI_INDICATION && (m.msg == MARBLE_SNS_CLIENT_REPORT_IND || m.msg == MARBLE_SNS_CLIENT_JUMBO_REPORT_IND)) {
        uint64_t client = 0; const uint8_t *event = nullptr; uint16_t length = 0;
        marble_slpi_ssc[1] = marble_slpi_ssc[1] + 1;
        if (!marble_sns_qmi_report(&m, &client, &event, &length)) marble_sns_events(event, length, onEvent, nullptr);
        return;
    }
    marble_slpi_ssc[6] = marble_slpi_ssc[6] + 1;
}
void routerReceive(void *, QcomGlinkChannel *, const uint8_t *data, uint32_t length) {
    MarbleQrtrPacket p;
    if (marble_qrtr_parse(data, length, &p)) return;
    marble_slpi[12] = marble_slpi[12] + 1;
    if (p.type == MARBLE_QRTR_DATA && p.dst_port != MARBLE_QRTR_PORT_CTRL) {onData(p); return;}
    MarbleQrtrCtrl c;
    if (marble_qrtr_parse_ctrl(&p, &c)) return;
    switch (p.type) {
    case MARBLE_QRTR_HELLO:
        gRemoteNode = p.src_node;
        if (!gHelloAnswered) {gHelloAnswered = true; sendHello(gRemoteNode);}
        stage(StRouter);
        break;
    case MARBLE_QRTR_NEW_SERVER:
        if (gServers < 8) marble_slpi_servers[gServers] = (c.a & 0xffff) | (c.b & 0xffff) << 16;
        gServers++;
        if (c.a == MARBLE_SNS_SERVICE && !gSnsFound) {
            gSnsFound = true; gSnsNode = c.c; gSnsPort = c.d;
            marble_slpi[14] = (int32_t)(gSnsNode << 16 | (gSnsPort & 0xffff));
            stage(StService);
            if (gLevel >= 4 && !gClientState) askSuid();
        }
        break;
    case MARBLE_QRTR_DEL_SERVER:
        if (c.a == MARBLE_SNS_SERVICE && gSnsFound && c.c == gSnsNode && c.d == gSnsPort) {gSnsFound = false; gClientState = 0;}
        break;
    default:
        break;
    }
    marble_slpi[13] = (int32_t)((gRemoteNode & 0xffff) | (gServers & 0x7fff) << 16);
}
void routerState(void *, QcomGlinkChannel *, int up) {
    if (up && gLevel >= 3 && !gHelloSent) {gHelloSent = true; sendHello(MARBLE_QRTR_NODE_BCAST);}
}

void serviceSmp2p() {
    if (!gP2p.out) return;
    if (!gP2p.in) {
        if (volatile uint8_t *in = item(kItemIn, nullptr)) gP2p.in = reinterpret_cast<volatile uint32_t *>(in);
        else return;
    }
    uint32_t value = 0, changed = 0;
    if (qcom_smp2p_service(&gP2p, "slave-kernel", &value, &changed)) kickSmp2p();
    gSlave = value;
    marble_slpi[3] = (int32_t)value;
    if (changed & value & kFatal) readCrashReason();
    if ((value & kHandover) && !gHandedOver) {gHandedOver = true; marble_adsp_rail_vote(0);}
}
void serviceGlink() {
    if (!gGlinkStarted) return;
    if (!gGlink.rx.data) {
        uint32_t size = 0;
        if (volatile uint8_t *rx = item(kItemGlinkRx, &size)) qcom_glink_set_rx(&gGlink, rx, size);
    }
    qcom_glink_poll(&gGlink);
    pump();
    marble_slpi[8] = (int32_t)gGlink.rx_messages;
    marble_slpi[9] = (int32_t)gGlink.tx_messages;
    marble_slpi[10] = (int32_t)((gRouter && gRouter->up ? 1u : 0u) | (uint32_t)gGlink.version_agreed << 14 | (uint32_t)gGlink.broken << 15);
    marble_slpi[11] = (int32_t)gGlink.unknown_opens;
    if (gGlink.version_agreed) stage(StGlink);
    if (gRouter && gRouter->up) stage(StChannel);
}
void service(uint32_t) {
    serviceSmp2p();
    serviceGlink();
}
template <typename F> bool waitUntil(uint32_t ms, F done) {
    uint64_t deadline;
    clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
    while (!done()) {
        const uint64_t now = mach_absolute_time();
        if (now >= deadline) return done();
        uint64_t left = 0;
        absolutetime_to_nanoseconds(deadline - now, &left);
        uint32_t wait = (uint32_t)(left / 1000000) + 1;
        if (wait > 20) wait = 20;
        service(waitEvents(wait));
    }
    return true;
}

void survey() {
    int32_t bits = 0;
    if (!qcom_smem_partition(&gSmem, QCOM_SMEM_HOST_APPS, kRemotePid, &gPart)) {
        bits |= 1 << 8;
        const uint16_t ids[5] = {kItemIn, kItemOut, kItemGlinkDesc, kItemGlinkTx, kItemGlinkRx};
        for (unsigned i = 0; i < 5; ++i) if (item(ids[i], nullptr)) bits |= 1 << i;
    }
    marble_slpi[4] = bits;
    marble_slpi[3] = -1;
    if (volatile uint8_t *in = item(kItemIn, nullptr)) {
        QcomSmp2p view = {};
        view.in = reinterpret_cast<volatile uint32_t *>(in);
        view.local_pid = 0; view.remote_pid = kRemotePid;
        const int index = qcom_smp2p_check_in(view.in, 0, kRemotePid) ? -1 : qcom_smp2p_find_in(&view, "slave-kernel");
        if (index >= 0) marble_slpi[3] = (int32_t)qcom_smp2p_in_value(&view, index);
    }
    readCrashReason();
}

bool start() {
    int rc = openFirmware(gImage);
    if (rc) {note("fw: ", MARBLE_SLPI_FIRMWARE); fail(StFirmware, rc); return false;}
    marble_slpi[6] = (int32_t)(gImage.size >> 10);
    stage(StFirmware);
    if (marble_slpi[3] > 0) {fail(StFirmware, -114); release(gImage); return false;}
    if ((rc = allocItem(kItemOut, QCOM_SMP2P_ITEM_BYTES))) {fail(StSmp2p, rc); release(gImage); return false;}
    qcom_smp2p_init_out(&gP2p, reinterpret_cast<volatile uint32_t *>(item(kItemOut, nullptr)), 0, kRemotePid);
    qcom_smp2p_add_entry(&gP2p, "master-kernel");
    stage(StSmp2p);
    kickSmp2p();
    stage(StDoorbells);
    rc = -1;
    for (unsigned tries = 0; tries < 20; ++tries) {
        rc = marble_adsp_qmp_send("{class: image, res: load_state, name: slpi, val: on}");
        if (rc != -1 && rc != -2) break;
        IOSleep(250);
    }
    marble_slpi[5] = rc;
    if (rc) {fail(StLoadState, rc); release(gImage); return false;}
    stage(StLoadState);
    if ((rc = marble_adsp_rail_vote(1))) {fail(StRails, rc); release(gImage); return false;}
    stage(StRails);
    if ((rc = authenticateHeader(gImage)) || (rc = loadSegments(gImage))) {
        fail(StLoaded, rc); shutdownSlpi(); marble_adsp_rail_vote(0); release(gImage); return false;
    }
    stage(StLoaded);
    const uint64_t began = mach_absolute_time();
    if (!scmOk(scm(QCOM_SCM_PAS_AUTH_AND_RESET, qcom_scm_args(1, 0, 0, 0), kPasSlpi, 0, 0))) {
        fail(StStarted, -3); shutdownSlpi(); marble_adsp_rail_vote(0); release(gImage); return false;
    }
    stage(StStarted);
    const bool ready = waitUntil(5000, [] {return (gSlave & (kReady | kFatal)) != 0;});
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(mach_absolute_time() - began, &ns);
    marble_slpi[7] = (int32_t)(ns / 1000000);
    release(gImage);
    if (!ready || (gSlave & kFatal)) {
        readCrashReason();
        fail(StReady, ready ? -5 : -60);
        shutdownSlpi();
        if (!gHandedOver) marble_adsp_rail_vote(0);
        return false;
    }
    stage(StReady);
    return true;
}
bool startGlink() {
    int rc = allocItem(kItemGlinkDesc, 32);
    if (!rc) rc = allocItem(kItemGlinkTx, kGlinkFifo);
    uint32_t size = 0;
    volatile uint8_t *desc = item(kItemGlinkDesc, nullptr), *txf = item(kItemGlinkTx, &size);
    if (rc || !desc || !txf) {fail(StGlink, rc ? rc : -2); return false;}
    volatile uint32_t *d = reinterpret_cast<volatile uint32_t *>(desc);
    const QcomGlinkFifo tx = {&d[1], &d[0], txf, size}, rx = {&d[3], &d[2], nullptr, 0};
    qcom_glink_init(&gGlink, tx, rx, kickGlink, nullptr);
    gGlinkStarted = true;
    static const QcomGlinkClient router = {routerState, routerReceive};
    gRouter = qcom_glink_channel(&gGlink, "IPCRTR", kIntentSize, kIntentCount, gRouterStorage, &router, nullptr, 0);
    if (!gRouter) {fail(StGlink, -4); return false;}
    serviceGlink();
    return true;
}

void sensorsThread(void *, wait_result_t) {
    thread_set_thread_name(current_thread(), "marble-slpi");
    if (!mapWindow(gSmemW, kSmem, kSmemSize) || !mapWindow(gMutex, kMutex, 0x1000) || !mapWindow(gIpcc, kIpcc, 0x1000)) {fail(StMapped, -12); return;}
    gSmem = {gSmemW.va, (uint32_t)kSmemSize};
    stage(StMapped);
    survey();
    stage(StSurveyed);
    if (gLevel < 2) return;
    // The ADSP thread owns the IPCC interrupt and the AOSS mailbox: wait for its GLINK stage before asking it to send load_state.
    uint64_t deadline;
    clock_interval_to_deadline(300000, kMillisecondScale, &deadline);
    while (native_adsp_stats[0] >= 0 && native_adsp_stats[0] < 12 && mach_absolute_time() < deadline) IOSleep(250);
    if (native_adsp_stats[0] < 12) {fail(StDoorbells, -11); return;}
    gTx = static_cast<Tx *>(IOMallocData(sizeof(Tx) * kTxSlots));
    gRouterStorage = static_cast<uint8_t *>(IOMallocData((vm_size_t)kIntentSize * kIntentCount));
    if (!gTx || !gRouterStorage) {fail(StMapped, -12); return;}
    if (!start() || !startGlink()) return;
    for (;;) service(waitEvents(gTxCount ? 20 : 250));
}
}  // namespace

extern "C" void marble_ipcc_forward(uint32_t id) {
    const uint32_t bits = eventFor(id);
    marble_slpi[2] = marble_slpi[2] + 1;
    if (bits) wake(bits);
}

extern "C" void native_marble_slpi_start(void) {
    unsigned mode = 0;
    if (!PE_parse_boot_argn("marble-slpi", &mode, sizeof mode) || !mode || marble_slpi[0]) return;
    gLevel = mode;
    thread_t thread = nullptr;
    if (kernel_thread_start(sensorsThread, nullptr, &thread) != KERN_SUCCESS) {fail(StMapped, -7); return;}
    thread_deallocate(thread);
}
