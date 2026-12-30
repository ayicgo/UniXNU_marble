// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adaptation of breezeczz/unixnu-xigua cba129f XiguaIOA2Audio.
// The stock IOAudio2Device owns access checks, engine state and notifications.
#include "xigua/OriginalIOAudio2ABI.h"
#include "xigua/XiguaIOA2Audio.h"
#include "audio/MarbleCodecClock.h"
#include "audio/MarbleInputAbi.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLocks.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <sys/systm.h>

extern "C" {
extern kmod_info_t g_kernel_kmod_info;
extern volatile uint32_t marble_haptics_runtime_stats[32];
volatile uint32_t native_xigua_ioa2[20], marble_speaker_ioa2[20];
void marble_speaker_feed(const int16_t *,unsigned,unsigned,unsigned,unsigned);
void marble_ioa2_init(void) __asm__("__GLOBAL__sub_I_MarbleCodecDevice.cpp");
bool marble_input_publish(void);
void marble_input_close(void *);
int marble_input_read(void *,int16_t *,unsigned,unsigned *);
void marble_ioa2_super_free(IOAudio2Device *);
bool marble_ioa2_super_start(IOAudio2Device *,IOService *);
void marble_ioa2_super_stop(IOAudio2Device *,IOService *);
IOReturn marble_ioa2_super_start_io(IOAudio2Device *);
IOReturn marble_ioa2_super_stop_io(IOAudio2Device *);
IOAudio2EngineStatus *marble_ioa2_super_status(const IOAudio2Device *);
}
namespace {
#include "MarbleIOAudioHelpers.inc"
constexpr unsigned frames=XIGUA_IOA2_RING_FRAMES;
constexpr unsigned maxPull=960;
static_assert(XIGUA_IOA2_RATE==MARBLE_INPUT_RATE && maxPull<=MARBLE_INPUT_MAX_FRAMES);
static_assert(!(frames&(frames-1)));
static auto *const diag=native_xigua_ioa2;
static const OSMetaClass *parentClass;
static bool setArray(IOService *s,const char *key,OSArray *a) {
    if (!a) return false;
    const bool ok=s->setProperty(key,a);
    a->release();return ok;
}
// marble Forte_acdb_cal.acdb (dbc60be17969...), SG 0xb0000006,
// IID 0x4014, 0x08001038. Q28, loudest first. Reserve one step at
// full scale to leave 3 dB of headroom at the AWINIC_SP_RX input.
static const uint32_t kForteGain[] = {
    0x10000000, 0xb53bef5, 0x804dce8, 0x5ad50ce, 0x404de62, 0x2d8621c,
    0x203a7e6, 0x16d0e6f, 0x10270ac, 0xb6f62b, 0x8186e2, 0x5bb2b1,
    0x40eacf, 0x2df537, 0x208923, 0x170894
};
static unsigned speakerGain(unsigned volume) {
    if (!volume) return 0;
    const unsigned position = (100 - volume) * 14;
    const unsigned index = 1 + position / 100, fraction = position % 100;
    const uint64_t gain = uint64_t(kForteGain[index]) * (100 - fraction)
                        + uint64_t(kForteGain[index + 1]) * fraction;
    return unsigned((gain + 409600) / 819200); // Q28 to Q15
}

static bool audioPort(IOService *s,uint32_t port) {
    auto *data=OSData::withBytes(&port,sizeof port);
    auto *entry=OSDictionary::withCapacity(7);
    auto *list=OSArray::withCapacity(1);
    const bool ok=data && entry && list && s->setProperty("ptyp",data) &&
        setU32(entry,"property selector",kPropPortType) && setStr(entry,"registry key","ptyp") &&
        setU32(entry,"property scope",kScopeGlobal) &&
        entry->setObject("property is invariant",kOSBooleanTrue) &&
        entry->setObject("property is settable",kOSBooleanFalse) &&
        setU32(entry,"property data type",kCustomDataRaw) &&
        setU32(entry,"property qualifier data type",0) &&
        list->setObject(entry) && s->setProperty("custom property info",list);
    OSSafeReleaseNULL(data);OSSafeReleaseNULL(entry);OSSafeReleaseNULL(list);
    return ok;
}
}
// Same readiness service as fuxi NativeIOA2Audio. HapticServerManager
// observes this class before it starts processing queued system sounds.
class AHSFirmwareReadyNotifier final : public IOService {
    OSDeclareDefaultStructors(AHSFirmwareReadyNotifier)
};
OSDefineMetaClassAndStructors(AHSFirmwareReadyNotifier,IOService)

static void publishHapticReady(IOService *provider) {
    if (!provider || !marble_haptics_runtime_stats[0]) return;
    auto *service=OSTypeAlloc(AHSFirmwareReadyNotifier);
    if (!service) return;
    if (service->init()) {
        service->setName("AHSFirmwareReadyNotifier");
        service->setProperty("FirmwareReadyTimestamp",mach_absolute_time(),64);
        if (service->attach(provider)) {
            if (service->start(provider)) {
                service->registerService();
                marble_speaker_ioa2[1]=1;
            } else service->detach(provider);
        }
    }
    service->release();
}
class MarbleCodecDevice final : public IOAudio2Device {
    OSDeclareDefaultStructors(MarbleCodecDevice)
    // Screen-off D83 writes reached 8948 frames ahead of our read cursor.
    // Even fuxi's 8192-frame ring then aliases the next batch with samples
    // being consumed. Keep the microphone ring and DMA period independent.
    static constexpr unsigned outputFrames=16384;
    static constexpr unsigned readLag=1440;
    static_assert((outputFrames & (outputFrames-1))==0);
    static constexpr unsigned outputPeriod=XIGUA_IOA2_RATE/100;
    static_assert(outputPeriod*2==maxPull);
    bool output=false;
    unsigned volume=100;
    volatile uint32_t *diag=native_xigua_ioa2;
    IOLock *gate=nullptr;
    IOBufferMemoryDescriptor *buffer=nullptr;
    int16_t *samples=nullptr;
    int16_t scratch[maxPull]={};
    thread_call_t work=nullptr;
    marble_codec::Stream stream{};
    uint64_t anchor=0,seed=0,wrap=0;
    bool pulling=false;
    // VirtualAudio on the iOS 27 xigua reference selects HPMic for the bottom input.
    bool properties() {
        if (output) {
            return setProperty("device UID","Speaker") && setProperty("device name","Speaker") &&
                setProperty("device manufacturer","Marble") && setProperty("model UID","Speaker") &&
                setProperty("transport type",kTransportBuiltIn,32) && setProperty("clock domain",kClockDomain,32) &&
                setProperty("sample rate",uint64_t(XIGUA_IOA2_RATE)<<32,64) &&
                setProperty("io buffer frame size",outputFrames,32) && setProperty("allows auto route",kOSBooleanTrue) &&
                setProperty("output latency",XIGUA_IOA2_OUT_LATENCY_FRAMES,32) &&
                setProperty("output safety offset",192u,32) &&
                audioPort(this,kPortSpeaker) && setArray(this,"output streams",makeStreamsArray(2,kTerminalSpeaker)) &&
                setArray(this,"controls",makeVolumeControlsArray(volume));
        }
        return setProperty("device UID","HPMic") && setProperty("device name","Microphone") &&
            setProperty("device manufacturer","Marble") && setProperty("model UID","HPMic") &&
            setProperty("transport type",kTransportBuiltIn,32) && setProperty("clock domain",kClockDomain,32) &&
            setProperty("sample rate",uint64_t(XIGUA_IOA2_RATE)<<32,64) &&
            setProperty("io buffer frame size",frames,32) && setProperty("allows auto route",kOSBooleanTrue) &&
            setProperty("input latency",XIGUA_IOA2_IN_LATENCY_FRAMES,32) &&
            setProperty("input safety offset",XIGUA_IOA2_IN_SAFETY_FRAMES,32) &&
            audioPort(this,kPortMicBottom) && setArray(this,"input streams",makeStreamsArray(1,kTerminalMicrophone)) &&
            setArray(this,"controls",makeMicControlsArray(kSelectorIMic));
    }
    void silence() {
        if (output && pulling) {
            marble_speaker_feed(nullptr,0,0,0,0);
            pulling=false;
        }
        if (pulling) {marble_input_close(this);pulling=false;++diag[10];}
        if (samples) bzero(samples,buffer->getLength());
        bzero(scratch,sizeof scratch);diag[11]=0;
    }
    void stamp(IOAudio2EngineStatus *s,uint64_t frame,bool initial) {
        if (initial) {s->mClientInputPos=0;s->mClientOutputPos=0;}
        s->mSampleTime=frame;s->mHostTime=anchor+framesToTicks(frame);s->mSeed=seed;
        __atomic_thread_fence(__ATOMIC_RELEASE);
    }
    void schedule() {
        uint64_t next=0;
        clock_interval_to_deadline(5,NSEC_PER_MSEC,&next);
        thread_call_enter_delayed(work,next);
    }
    static void tick(thread_call_param_t param,thread_call_param_t) {
        auto *d=static_cast<MarbleCodecDevice *>(param);
        IOLockLock(d->gate);
        if (d->stream.running) {
            d->pump();
            if (d->stream.running) d->schedule();
        }
        IOLockUnlock(d->gate);
    }
    void pump() {
        auto *st=marble_ioa2_super_status(this);
        if (!st) {++diag[14];halt();return;}
        const auto now=mach_absolute_time();
        const auto current=ticksToFrames(now-anchor);
        if (output) {
            // Copy only whole periods. Catch up after a delayed tick without
            // skipping samples, unless the producer could have wrapped.
            const auto pos=__atomic_load_n(&st->mClientOutputPos,__ATOMIC_ACQUIRE);
            diag[8]=unsigned(pos);
            if (stream.mapped && (!stream.explicitState || stream.selected)) {
                const uint64_t end=current>readLag?current-readLag:0;
                if (pos>stream.frames && pos-stream.frames>diag[9] && pos!=UINT64_MAX)
                    diag[9]=unsigned(pos-stream.frames);
                if (end>stream.frames+4*outputPeriod) {
                    if (pulling) marble_speaker_feed(nullptr,0,0,0,0);
                    stream.frames=end-outputPeriod;
                    ++diag[15];
                }
                while (stream.frames+outputPeriod<=end) {
                    const unsigned start=unsigned(stream.frames)&(outputFrames-1);
                    const auto gain=speakerGain(__atomic_load_n(&volume,__ATOMIC_ACQUIRE));
                    marble_speaker_feed(samples,start,outputFrames-1,outputPeriod,gain);
                    for (unsigned i=0;i<outputPeriod;++i) {
                        auto *pair=samples+2*((start+i)&(outputFrames-1));
                        pair[0]=pair[1]=0;
                    }
                    stream.frames+=outputPeriod;
                    pulling=true;
                    diag[12]+=outputPeriod;
                }
            } else stream.frames=current;
        } else {
            const auto period=marble_codec::advance(stream,current,maxPull);
            if (!period.count) return;
            if (period.reset) {silence();++diag[13];}
            const auto pos=__atomic_load_n(&st->mClientInputPos,__ATOMIC_ACQUIRE);
            if (stream.position!=pos) ++diag[8];
            unsigned got=0;
            if (stream.sample(pos)) {
                pulling=true;
                const int rc=marble_input_read(this,scratch,period.count,&got);
                ++diag[9];
                if (rc || got>period.count) {
                    diag[15]=rc?unsigned(rc):UINT32_MAX;
                    stream.revoke();silence();got=0;
                } else {diag[11]=1;diag[12]+=got;}
            } else if (pulling) silence();
            for (unsigned i=0;i<period.count;++i)
                samples[(period.first+i)&(frames-1)]=i<got?scratch[i]:0;
            bzero(scratch,period.count*sizeof(int16_t));
        }
        const auto boundary=current&~uint64_t((output?outputFrames:frames)-1);
        if (boundary>wrap) {
            wrap=boundary;__atomic_thread_fence(__ATOMIC_RELEASE);
            stamp(st,wrap,false);++diag[16];
        }
    }
    void halt() {
        if (stream.running) ++diag[4];
        stream.stop();silence();diag[5]=0;
    }
public:
    void asSpeaker() {output=true;diag=marble_speaker_ioa2;}
    bool start(IOService *provider) override {
        gate=IOLockAlloc();work=thread_call_allocate(tick,this);
        const IOOptionBits options=IOOptionBits(kIODirectionInOut)|IOOptionBits(kIOMemoryKernelUserShared);
        const unsigned size=(output?outputFrames*2:frames)*sizeof(int16_t);
        buffer=IOBufferMemoryDescriptor::inTaskWithOptions(kernel_task,options,size<PAGE_SIZE?PAGE_SIZE:size,PAGE_SIZE);
        samples=buffer?static_cast<int16_t *>(buffer->getBytesNoCopy()):nullptr;
        if (!gate || !work || !samples || !properties()) return false;
        silence();
        if (!marble_ioa2_super_start(this,provider)) return false;
        IOLockLock(gate);
        if (!stream.running) {
            anchor=mach_absolute_time();seed=1;
            if (auto *status=marble_ioa2_super_status(this)) stamp(status,0,true);
        }
        IOLockUnlock(gate);return true;
    }
    void stop(IOService *provider) override {
        IOLockLock(gate);halt();IOLockUnlock(gate);
        thread_call_cancel_wait(work);marble_ioa2_super_stop(this,provider);
    }
    void free() override {
        if (work) {thread_call_cancel_wait(work);thread_call_free(work);work=nullptr;}
        silence();samples=nullptr;OSSafeReleaseNULL(buffer);
        if (gate) {IOLockFree(gate);gate=nullptr;}
        marble_ioa2_super_free(this);
    }
    // The original ...WithFlags methods already dispatch through these two.
    IOReturn startIOEngine() override {
        auto *st=marble_ioa2_super_status(this);
        if (!st || !samples || !work || !gate) return kIOReturnNotReady;
        const auto rc=marble_ioa2_super_start_io(this);
        if (rc) {diag[17]=unsigned(rc);return rc;}
        IOLockLock(gate);
        if (!stream.running) {
            silence();anchor=mach_absolute_time();wrap=0;++seed;
            stamp(st,0,true);stream.start(0);++diag[3];diag[5]=1;schedule();
        }
        IOLockUnlock(gate);return rc;
    }
    IOReturn stopIOEngine() override {
        IOLockLock(gate);halt();IOLockUnlock(gate);
        return marble_ioa2_super_stop_io(this);
    }
    IOReturn getIOBufferForStream(uint32_t streamID,IOOptionBits *opts,IOMemoryDescriptor **mem) override {
        if (!mem || !buffer || streamID!=kStreamID) return kIOReturnBadArgument;
        IOLockLock(gate);
        if (opts) *opts=0;
        buffer->retain();*mem=buffer;stream.mapped=true;++diag[2];
        IOLockUnlock(gate);return kIOReturnSuccess;
    }
    IOReturn setStreamActive(uint32_t streamID,uint32_t active) override {
        if (streamID!=kStreamID || active>1) return kIOReturnBadArgument;
        IOLockLock(gate);stream.activate(active);++diag[active?6:7];
        if (!active) silence();
        IOLockUnlock(gate);return kIOReturnSuccess;
    }
    // Xigua also accepts CoreAudio's client description and fixed-format
    // configuration callbacks. Never retain the client's description.
    IOReturn setClientDescription(uint64_t,int64_t) override {
        ++diag[19];return kIOReturnSuccess;
    }
    IOReturn performConfigChange(IOAudio2Notification *) override {return kIOReturnSuccess;}
    IOReturn setControlValue(uint32_t control,uint32_t value,uint32_t *out) override {
        if (output) {
            if (control!=kVolumeControlID) return kIOReturnBadArgument;
            if (value>100) value=100;
            __atomic_store_n(&volume,value,__ATOMIC_RELEASE);
            if (out) *out=value;
            diag[18]=value;
            return setArray(this,"controls",makeVolumeControlsArray(value))?kIOReturnSuccess:kIOReturnNoMemory;
        }
        // VirtualAudio switches between the two logical HPMic sources
        // at startup. Both use marble's single mono capture path.
        if (control!=kDataSourceControlID) return kIOReturnBadArgument;
        if (value!=kSelectorSMic) value=kSelectorIMic;
        if (!setArray(this,"controls",makeMicControlsArray(value))) return kIOReturnNoMemory;
        if (out) *out=value;
        ++diag[18];return kIOReturnSuccess;
    }
};
MarbleCodecDevice::MetaClass MarbleCodecDevice::gMetaClass;
const OSMetaClass *const MarbleCodecDevice::metaClass=&MarbleCodecDevice::gMetaClass;
MarbleCodecDevice::MarbleCodecDevice(const OSMetaClass *meta):IOAudio2Device(meta) {}
MarbleCodecDevice::~MarbleCodecDevice() {}
const OSMetaClass *MarbleCodecDevice::getMetaClass() const {return &gMetaClass;}
MarbleCodecDevice::MetaClass::MetaClass():OSMetaClass("MarbleCodecDevice",parentClass,sizeof(MarbleCodecDevice)) {}
OSDefineDefaultStructors(MarbleCodecDevice,IOAudio2Device)

extern "C" bool marble_input_publish() {
    if (diag[0]) return diag[0]==6;
    diag[0]=1;
    if (!initTimebase()) return false;
    const auto loaded=OSKextLoadKextWithIdentifier("com.apple.iokit.IOAudio2Family");
    diag[1]=unsigned(loaded);
    if (loaded!=kOSReturnSuccess) return false;
    diag[0]=2;
    const OSSymbol *name=OSSymbol::withCString("IOAudio2Device");
    parentClass=name?OSMetaClass::getMetaClassWithName(name):nullptr;
    OSSafeReleaseNULL(name);
    if (!parentClass || parentClass->getClassSize()!=sizeof(IOAudio2Device)) return false;
    diag[0]=3;
    void *load=OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if (!load) return false;
    marble_ioa2_init();
    if (OSMetaClass::postModLoad(load)!=kOSReturnSuccess) return false;
    diag[0]=4;
    auto *provider=IOService::getPlatform();
    publishHapticReady(provider);
    auto *device=OSTypeAlloc(MarbleCodecDevice);
    if (!provider || !device || !device->init() || !device->attach(provider)) {
        OSSafeReleaseNULL(device);return false;
    }
    diag[0]=5;
    if (!device->start(provider)) {device->detach(provider);device->release();return false;}
    device->release();diag[0]=6;
    auto *speaker=OSTypeAlloc(MarbleCodecDevice);
    if (!speaker || !speaker->init() || !speaker->attach(provider)) {
        OSSafeReleaseNULL(speaker);return true;
    }
    speaker->asSpeaker();
    if (speaker->start(provider)) marble_speaker_ioa2[0]=6;
    else speaker->detach(provider);
    speaker->release();
    return true;
}
