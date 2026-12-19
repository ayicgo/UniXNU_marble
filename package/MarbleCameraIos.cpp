// SPDX-License-Identifier: BSD-2-Clause-Patent
// Kernel half of the MediaCapture test-pattern camera (boot argument marble-camera=1). CMCapture's
// FigCaptureGetCaptureDeviceCreateFunction looks for an IOService of class AppleH16CamIn, H13, H10, H9 and
// finally H6, and then dlopens /System/Library/MediaCapture/<H..>ISP.mediacapture. H6 is the last entry and
// not one of the 22H384 kernel's own camera classes, so publishing it leaves the real classes alone. The
// plug-in (package/MarbleCamera/, the H6ISP.mediacapture overlay mounted from /private/var/ngpu/mediacapture)
// supplies the test pattern; this file publishes the service, a user client that only cameracaptured may open
// (it takes the plug-in's log lines), and /product/camera "flash" is deliberately not set: no torch exists.
// The classes register late, from marble_camera_commit(), so a kernel without the argument has neither.
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>

extern "C" {
void proc_selfname(char *buf, int size);
extern kmod_info_t g_kernel_kmod_info;
void marble_camera_static_init(void) __asm__("__GLOBAL__sub_I_MarbleCameraIos.cpp");
// [0] 1 planned, 2 published, negative: failure stage, [1] user client opens, [2] log lines, [3] last line length
volatile int32_t marble_camera_status[4];
}

class AppleH6CamIn : public IOService {
    OSDeclareDefaultStructors(AppleH6CamIn)
};
OSDefineMetaClassAndStructors(AppleH6CamIn, IOService)

class MarbleCameraLog : public IOService {
    OSDeclareDefaultStructors(MarbleCameraLog)
};
OSDefineMetaClassAndStructors(MarbleCameraLog, IOService)

class MarbleCameraUserClient : public IOUserClient {
    OSDeclareDefaultStructors(MarbleCameraUserClient)
public:
    bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *properties) override {
        char name[17] = {};
        proc_selfname(name, sizeof name);
        static const char *const allowed[] = {"cameracaptured", "mediaserverd", "marble-probe"};
        bool match = false;
        for (const char *candidate : allowed) {
            unsigned i = 0;
            while (candidate[i] && name[i] == candidate[i]) ++i;
            if (!candidate[i] && !name[i]) { match = true; break; }
        }
        if (!match) return false;
        if (__atomic_fetch_add(&marble_camera_status[1], 1, __ATOMIC_RELAXED) < 3)
            kprintf("[cam] ios: cameracaptured opened the service\n");
        return IOUserClient::initWithTask(task, security, type, properties);
    }
    bool start(IOService *provider) override {
        return (OSDynamicCast(AppleH6CamIn, provider) || OSDynamicCast(MarbleCameraLog, provider)) && IOUserClient::start(provider);
    }
    IOReturn clientClose() override {
        terminate();
        return kIOReturnSuccess;
    }
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *args, IOExternalMethodDispatch *, OSObject *, void *) override {
        if (selector != 0 || args->scalarInputCount || !args->structureInput || !args->structureInputSize || args->structureInputSize > 96)
            return kIOReturnBadArgument;
        char line[96] = {};
        memcpy(line, args->structureInput, args->structureInputSize - 1);
        line[sizeof line - 1] = 0;
        __atomic_fetch_add(&marble_camera_status[2], 1, __ATOMIC_RELAXED);
        marble_camera_status[3] = int32_t(strnlen(line, sizeof line));
        kprintf("[cam] ios: %s\n", line);
        return kIOReturnSuccess;
    }
};
OSDefineMetaClassAndStructors(MarbleCameraUserClient, IOUserClient)

namespace {
volatile uint32_t gCommitted;

bool registerClasses() {
    void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!handle) return false;
    marble_camera_static_init();
    return OSMetaClass::postModLoad(handle) == kIOReturnSuccess;
}
template <typename T> bool publish(const char *client) {
    IOService *home = IOService::getResourceService();
    T *service = OSTypeAlloc(T);
    if (!service || !home || !service->init() || !service->attach(home)) {
        if (service) service->release();
        return false;
    }
    service->setProperty("NativeSandboxGrantProcess", "cameracaptured,mediaserverd,marble-probe");
    service->setProperty("IOUserClientClass", client);
    if (!service->start(home)) {
        service->detach(home);
        service->release();
        return false;
    }
    service->registerService();
    service->release();
    return true;
}
// The client's remote queue reader looks the received surfaces up through IOSurfaceRootUserClient. A process with
// no sandbox profile (the probe) is refused that class by System Policy, so the surface root carries the same
// grant: IOUserClient's native_sandbox_grant then stands in for the sandbox's verdict on that open too.
bool grantSurfaceRoot() {
    OSDictionary *matching = IOService::nameMatching("IOCoreSurfaceRoot");
    IOService *surface = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
    if (matching) matching->release();
    if (!surface) return false;
    bool granted = surface->setProperty("NativeSandboxGrantProcess", "cameracaptured,mediaserverd,marble-probe");
    surface->release();
    return granted;
}
}  // namespace

extern "C" void marble_camera_commit(int plugin_visible) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("marble-camera", &enabled, sizeof(enabled)) || enabled != 1) return;
    if (__atomic_exchange_n(&gCommitted, 1u, __ATOMIC_ACQ_REL)) return;
    marble_camera_status[0] = 1;
    if (!plugin_visible) { marble_camera_status[0] = -5; kprintf("[cam] ios not made: the plug-in overlay is not visible\n"); return; }
    if (!registerClasses()) { marble_camera_status[0] = -3; return; }
    if (!publish<AppleH6CamIn>("MarbleCameraUserClient") || !publish<MarbleCameraLog>("MarbleCameraUserClient")) {
        marble_camera_status[0] = -4;
        kprintf("[cam] ios not made: the service was not published\n");
        return;
    }
    marble_camera_status[0] = 2;
    kprintf("[cam] ios: AppleH6CamIn published%s\n", grantSurfaceRoot() ? ", surface grant" : ", surface grant missing");
}
