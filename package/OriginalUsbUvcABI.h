// Generated from scripts/usb-uvc-24A446-v57ap.json; opaque IOUSBHostFamily ABI only.
#pragma once
#include <IOKit/IOService.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <stdint.h>

#define HC_CREATE_DEVICE uvc297_132469
#define HC_DESTROY_DEVICE uvc298_44395
#define HC_CREATE_IOUSB_DEVICE uvc299_8344
#define HC_CREATE_PIPE_GATED uvc322_58708
#define HC_IO_GATED uvc323_34835
#define HC_ABORT_PIPE_GATED uvc324_31807
#define HC_CLEAR_PIPE_STALL_GATED uvc325_11901
#define HC_SUSPEND_PIPES_GATED uvc326_18233
#define HC_RESUME_PIPES_GATED uvc327_205718
#define HC_ADJUST_PIPE_GATED uvc328_131827
#define HC_CLOSE_PIPE_GATED uvc329_5533
#define HC_ENABLE_STREAMS_GATED uvc330_9687
#define HC_DISABLE_STREAMS_GATED uvc331_5289
#define HC_CREATE_STREAM_GATED uvc332_43417
#define HC_ABORT_STREAM_GATED uvc333_45834
#define HC_CLOSE_STREAM_GATED uvc334_63315
#define HC_GET_DMA_COMMAND uvc336_41941
#define HC_CREATE_PORTS uvc360_32735
#define HC_FILTER_OCCURRED uvc361_4168
#define HC_INTERRUPT_OCCURRED uvc362_87233
#define HC_GET_RAW_MICROFRAME uvc381_173151
#define HC_MAKE_MICROFRAME uvc382_136545
#define HC_GEN_REF_MICROFRAME uvc383_34811
class AppleUSBHostController : public IOService {
    OSDeclareAbstractStructors(AppleUSBHostController)
    unsigned char originalPrivate[0x600 - sizeof(IOService)];
public:
    void free() override;
    bool init(OSDictionary *properties = nullptr) override;
    IOReturn setProperties(OSObject *properties) override;
    bool didTerminate(IOService *provider, IOOptionBits options, bool *defer) override;
    void systemWillShutdown(IOOptionBits specifier) override;
    void registerService(IOOptionBits options = 0) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    bool open(IOService *forClient, IOOptionBits options = 0, void *arg = nullptr) override;
    void close(IOService *forClient, IOOptionBits options = 0) override;
    bool handleOpen(IOService *forClient, IOOptionBits options, void *arg) override;
    void handleClose(IOService *forClient, IOOptionBits options) override;
    bool handleIsOpen(const IOService *forClient) const override;
    bool terminate(IOOptionBits options = 0) override;
    bool matchPropertyTable(OSDictionary *table, SInt32 *score) override;
    bool attach(IOService *provider) override;
    IOWorkLoop *getWorkLoop() const override;
    IOReturn message(UInt32 type, IOService *provider, void *argument = nullptr) override;
    void PMstop() override;
    IOReturn setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) override;
    unsigned long maxCapabilityForDomainState(IOPMPowerFlags domainState) override;
    unsigned long initialPowerStateForDomainState(IOPMPowerFlags domainState) override;
    IOReturn powerStateWillChangeTo(IOPMPowerFlags capabilities, unsigned long stateNumber, IOService *whatDevice) override;
    IOReturn powerStateDidChangeTo(IOPMPowerFlags capabilities, unsigned long stateNumber, IOService *whatDevice) override;
    virtual void uvc272_88507();
    virtual void uvc273_26742();
    virtual void uvc274_1061();
    virtual void uvc275_6745();
    virtual void uvc276_236808();
    virtual void uvc277_223689();
    virtual void uvc278_3964();
    virtual void uvc279_50398();
    virtual void uvc280_53949();
    virtual void uvc281_49857();
    virtual void uvc282_36058();
    virtual void uvc283_57468();
    virtual void uvc284_12078();
    virtual void uvc285_79304();
    virtual void uvc286_58381();
    virtual void uvc287_21519();
    virtual void uvc288_147770();
    virtual void uvc289_24743();
    virtual void uvc290_37244();
    virtual void uvc291_223849();
    virtual void uvc292_71457();
    virtual void uvc293_17593();
    virtual void uvc294_45435();
    virtual void uvc295_17675();
    virtual void uvc296_52614();
    virtual IOService * uvc297_132469(uint32_t, uint32_t, uint32_t);
    virtual IOReturn uvc298_44395(IOService *);
    virtual IOService * uvc299_8344(uint32_t, uint16_t, uint32_t);
    virtual void uvc300_4027();
    virtual void uvc301_84388();
    virtual void uvc302_146137();
    virtual void uvc303_74256();
    virtual void uvc304_24626();
    virtual void uvc305_74035();
    virtual void uvc306_20098();
    virtual void uvc307_9606();
    virtual void uvc308_13328();
    virtual void uvc309_116788();
    virtual void uvc310_298186();
    virtual void uvc311_31871();
    virtual void uvc312_11599();
    virtual void uvc313_23740();
    virtual void uvc314_54060();
    virtual void uvc315_3957();
    virtual void uvc316_15205();
    virtual void uvc317_31101();
    virtual void uvc318_168340();
    virtual void uvc319_63808();
    virtual void uvc320_49076();
    virtual void uvc321_3635();
    virtual IOReturn uvc322_58708(void *, void **);
    virtual IOReturn uvc323_34835(void *);
    virtual IOReturn uvc324_31807(void *, IOReturn, IOService *);
    virtual IOReturn uvc325_11901(void *);
    virtual IOReturn uvc326_18233(void *);
    virtual IOReturn uvc327_205718(void *);
    virtual IOReturn uvc328_131827(void *, void *);
    virtual IOReturn uvc329_5533(void *);
    virtual IOReturn uvc330_9687(void *);
    virtual IOReturn uvc331_5289(void *);
    virtual IOReturn uvc332_43417(void *, void *, uint32_t, void **);
    virtual IOReturn uvc333_45834(void *, IOReturn);
    virtual IOReturn uvc334_63315(void *);
    virtual void uvc335_3530();
    virtual void * uvc336_41941(uint32_t, uint32_t);
    virtual void uvc337_68270();
    virtual void uvc338_40899();
    virtual void uvc339_46838();
    virtual void uvc340_953();
    virtual void uvc341_12601();
    virtual void uvc342_157851();
    virtual void uvc343_34090();
    virtual void uvc344_65037();
    virtual void uvc345_98720();
    virtual void uvc346_61415();
    virtual void uvc347_237360();
    virtual void uvc348_306297();
    virtual void uvc349_128199();
    virtual void uvc350_124183();
    virtual void uvc351_72764();
    virtual void uvc352_22626();
    virtual void uvc353_99324();
    virtual void uvc354_49592();
    virtual void uvc355_68346();
    virtual void uvc356_83317();
    virtual void uvc357_26643();
    virtual void uvc358_16141();
    virtual void uvc359_16603();
    virtual IOReturn uvc360_32735();
    virtual bool uvc361_4168(void *);
    virtual void uvc362_87233(void *, int);
    virtual void uvc363_12187();
    virtual void uvc364_141231();
    virtual void uvc365_56260();
    virtual void uvc366_6805();
    virtual void uvc367_112319();
    virtual void uvc368_99146();
    virtual void uvc369_68922();
    virtual void uvc370_6830();
    virtual void uvc371_26999();
    virtual void uvc372_90125();
    virtual void uvc373_43614();
    virtual void uvc374_143274();
    virtual void uvc375_2139();
    virtual void uvc376_7895();
    virtual void uvc377_104286();
    virtual void uvc378_2180();
    virtual void uvc379_21787();
    virtual void uvc380_44590();
    virtual uint64_t uvc381_173151();
    virtual uint64_t uvc382_136545(uint64_t, uint64_t) const;
    virtual IOReturn uvc383_34811(uint64_t &);
    virtual void uvc384_66580();
};
static_assert(sizeof(AppleUSBHostController) == 0x600, "AppleUSBHostController instance size");

#define PORT_SIGNAL_INTERRUPT uvc277_27424
#define PORT_GET_PORT_TYPE uvc279_51298
#define PORT_POWER_OFF uvc305_53874
#define PORT_POWER_ON uvc306_51080
#define PORT_SUSPEND uvc307_23406
#define PORT_RESUME uvc308_327842
#define PORT_RESET_AND_CREATE_DEVICE uvc309_6797
#define PORT_CREATE_DEVICE uvc315_523900
#define PORT_GET_STATUS_GATED uvc337_14457
#define PORT_GET_SPEED uvc338_34646
class AppleUSBHostPort : public IOService {
    OSDeclareAbstractStructors(AppleUSBHostPort)
    unsigned char originalPrivate[0x3f8 - sizeof(IOService)];
public:
    void free() override;
    bool init(OSDictionary *properties = nullptr) override;
    IOReturn setProperties(OSObject *properties) override;
    bool init(IORegistryEntry *from, const IORegistryPlane *inPlane) override;
    bool willTerminate(IOService *provider, IOOptionBits options) override;
    bool didTerminate(IOService *provider, IOOptionBits options, bool *defer) override;
    void systemWillShutdown(IOOptionBits specifier) override;
    void registerService(IOOptionBits options = 0) override;
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    bool open(IOService *forClient, IOOptionBits options = 0, void *arg = nullptr) override;
    void close(IOService *forClient, IOOptionBits options = 0) override;
    bool handleOpen(IOService *forClient, IOOptionBits options, void *arg) override;
    void handleClose(IOService *forClient, IOOptionBits options) override;
    bool handleIsOpen(const IOService *forClient) const override;
    IOWorkLoop *getWorkLoop() const override;
    IOReturn message(UInt32 type, IOService *provider, void *argument = nullptr) override;
    IOReturn setPowerState(unsigned long powerStateOrdinal, IOService *whatDevice) override;
    unsigned long maxCapabilityForDomainState(IOPMPowerFlags domainState) override;
    unsigned long initialPowerStateForDomainState(IOPMPowerFlags domainState) override;
    IOReturn powerStateWillChangeTo(IOPMPowerFlags capabilities, unsigned long stateNumber, IOService *whatDevice) override;
    IOReturn powerStateDidChangeTo(IOPMPowerFlags capabilities, unsigned long stateNumber, IOService *whatDevice) override;
    virtual void uvc272_9903();
    virtual void uvc273_285988();
    virtual void uvc274_55764();
    virtual void uvc275_29725();
    virtual void uvc276_4146();
    virtual IOReturn uvc277_27424(uint32_t);
    virtual void uvc278_185642();
    virtual uint32_t uvc279_51298();
    virtual void uvc280_102991();
    virtual void uvc281_8906();
    virtual void uvc282_162291();
    virtual void uvc283_70132();
    virtual void uvc284_95562();
    virtual void uvc285_99409();
    virtual void uvc286_4062();
    virtual void uvc287_234235();
    virtual void uvc288_99706();
    virtual void uvc289_15098();
    virtual void uvc290_11216();
    virtual void uvc291_66935();
    virtual void uvc292_59260();
    virtual void uvc293_172231();
    virtual void uvc294_58211();
    virtual void uvc295_3868();
    virtual void uvc296_84874();
    virtual void uvc297_14571();
    virtual void uvc298_82256();
    virtual void uvc299_107201();
    virtual void uvc300_86928();
    virtual void uvc301_24739();
    virtual void uvc302_5815();
    virtual void uvc303_34597();
    virtual void uvc304_28912();
    virtual IOReturn uvc305_53874();
    virtual IOReturn uvc306_51080();
    virtual IOReturn uvc307_23406();
    virtual IOReturn uvc308_327842();
    virtual IOService * uvc309_6797(uint32_t);
    virtual void uvc310_122346();
    virtual void uvc311_78939();
    virtual void uvc312_231402();
    virtual void uvc313_5821();
    virtual void uvc314_72315();
    virtual IOService * uvc315_523900(uint32_t);
    virtual void uvc316_33087();
    virtual void uvc317_236171();
    virtual void uvc318_117404();
    virtual void uvc319_135056();
    virtual void uvc320_6447();
    virtual void uvc321_91973();
    virtual void uvc322_95523();
    virtual void uvc323_130738();
    virtual void uvc324_15564();
    virtual void uvc325_53766();
    virtual void uvc326_82003();
    virtual void uvc327_74726();
    virtual void uvc328_55517();
    virtual void uvc329_136149();
    virtual void uvc330_54118();
    virtual void uvc331_3142();
    virtual void uvc332_104289();
    virtual void uvc333_44344();
    virtual void uvc334_17138();
    virtual void uvc335_16921();
    virtual void uvc336_53767();
    virtual IOReturn uvc337_14457(uint32_t &);
    virtual uint32_t uvc338_34646();
    virtual void uvc339_42736();
    virtual void uvc340_110160();
    virtual void uvc341_19411();
    virtual void uvc342_43934();
};
static_assert(sizeof(AppleUSBHostPort) == 0x3f8, "AppleUSBHostPort instance size");

// Direct verified helper bindings into IOUSBHostFamily / AppleUSBCommon
extern "C" {
void *uvc_req_get_pipe(const void *req) __asm__("__ZNK17AppleUSBIORequest7getPipeEv");
IOService *uvc_req_get_device(const void *req) __asm__("__ZNK17AppleUSBIORequest9getDeviceEv");
void uvc_req_complete(void *req) __asm__("__ZN17AppleUSBIORequest8completeEv");
IOMemoryDescriptor *uvc_req_get_buffer(const void *req) __asm__("__ZNK17AppleUSBIORequest9getBufferEv");
uint32_t uvc_req_get_io_length(const void *req) __asm__("__ZNK17AppleUSBIORequest11getIOLengthEv");
const void *uvc_req_get_setup(const void *req) __asm__("__ZNK17AppleUSBIORequest10getRequestEv");
void uvc_req_set_status(void *req, IOReturn status) __asm__("__ZN17AppleUSBIORequest9setStatusEi");
void uvc_req_set_bytes_transferred(void *req, uint32_t bytes) __asm__("__ZN17AppleUSBIORequest19setBytesTransferredEj");
void uvc_req_set_timestamp(void *req, uint64_t ts) __asm__("__ZN17AppleUSBIORequest12setTimeStampEy");
uint16_t uvc_dev_get_address(const IOService *dev) __asm__("__ZNK15IOUSBHostDevice10getAddressEv");
void *uvc_pipe_create(const void *epDesc, const void *cfgDesc, AppleUSBHostController *hc,
                      IOService *dev, IOService *iface, uint8_t speed, uint16_t addr)
    __asm__("__ZN13IOUSBHostPipe24withDescriptorsAndOwnersEPKN11StandardUSB18EndpointDescriptorEPKNS0_23ConfigurationDescriptorEP22AppleUSBHostControllerP15IOUSBHostDeviceP18IOUSBHostInterfaceht");
const void *uvc_pipe_get_ep_desc(void *pipe, uint32_t options)
    __asm__("__ZN13IOUSBHostPipe21getEndpointDescriptorENS_29tGetEndpointDescriptorOptionsE");
IOReturn uvc_port_reset(IOService *port, uint32_t delayMs, uint32_t reason)
    __asm__("__ZN16AppleUSBHostPort5resetEjNS_37AppleUSBHostPortTerminateDeviceReasonE");
}
