// SPDX-License-Identifier: BSD-2-Clause-Patent
// Boot-time user-space probe (launchd job org.unixnu.marble.probe, root, boot argument marble-probe=1).
// Answers what the kernel cannot see: which HID services the event system has, whether CoreMotion reports an
// accelerometer, what AVFoundation's device list holds. Each fact goes to the kernel log through the MarbleCameraLog
// user client as "[cam] ios: probe ...". Nothing here changes system state.
#import <Foundation/Foundation.h>

#import <IOKit/IOKitLib.h>
#include <dlfcn.h>
#include <objc/message.h>
#include <unistd.h>

static io_connect_t gLog;
static void say(NSString *text)
{
    if (!gLog) {
        io_service_t service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("MarbleCameraLog"));
        if (service) { if (IOServiceOpen(service, mach_task_self(), 0, &gLog) != KERN_SUCCESS) gLog = 0; IOObjectRelease(service); }
    }
    const char *line = [text UTF8String];
    char buffer[96];
    snprintf(buffer, sizeof buffer, "probe %s", line);
    if (gLog) IOConnectCallStructMethod(gLog, 0, buffer, strlen(buffer) + 1, NULL, NULL);
    NSLog(@"[marble-probe] %s", buffer);
}
static void hidServices(void)
{
    CFMutableDictionaryRef match = IOServiceMatching("IOHIDEventService");
    io_iterator_t it = 0;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, match, &it)) { say(@"hid: no iterator"); return; }
    io_object_t entry;
    unsigned count = 0;
    while ((entry = IOIteratorNext(it))) {
        CFTypeRef page = IORegistryEntryCreateCFProperty(entry, CFSTR("PrimaryUsagePage"), kCFAllocatorDefault, 0);
        CFTypeRef usage = IORegistryEntryCreateCFProperty(entry, CFSTR("PrimaryUsage"), kCFAllocatorDefault, 0);
        CFTypeRef builtIn = IORegistryEntryCreateCFProperty(entry, CFSTR("Built-In"), kCFAllocatorDefault, 0);
        CFTypeRef product = IORegistryEntryCreateCFProperty(entry, CFSTR("Product"), kCFAllocatorDefault, 0);
        CFTypeRef clients = IORegistryEntryCreateCFProperty(entry, CFSTR("HIDEventServiceProperties"), kCFAllocatorDefault, 0);
        say([NSString stringWithFormat:@"hid%u p=%@/%@ bi=%@ %@", count++, page, usage, builtIn, product]);
        if (page) CFRelease(page); if (usage) CFRelease(usage); if (builtIn) CFRelease(builtIn);
        if (product) CFRelease(product); if (clients) CFRelease(clients);
        IOObjectRelease(entry);
    }
    IOObjectRelease(it);
}
static void motion(void)
{
    if (!dlopen("/System/Library/Frameworks/CoreMotion.framework/CoreMotion", RTLD_NOW)) { say(@"motion: CoreMotion not loadable"); return; }
    id manager = [[NSClassFromString(@"CMMotionManager") alloc] init];
    if (!manager) { say(@"motion: no manager"); return; }
    BOOL accel = ((BOOL (*)(id, SEL))objc_msgSend)(manager, NSSelectorFromString(@"isAccelerometerAvailable"));
    BOOL gyro = ((BOOL (*)(id, SEL))objc_msgSend)(manager, NSSelectorFromString(@"isGyroAvailable"));
    BOOL mag = ((BOOL (*)(id, SEL))objc_msgSend)(manager, NSSelectorFromString(@"isMagnetometerAvailable"));
    say([NSString stringWithFormat:@"motion accel=%d gyro=%d mag=%d", accel, gyro, mag]);
}
static int gFrames;
static id gSession;
@interface ProbeSink : NSObject
@end
@implementation ProbeSink
- (void)captureOutput:(id)output didOutputSampleBuffer:(void *)sample fromConnection:(id)connection
{
    if (++gFrames <= 3 || gFrames % 100 == 0) say([NSString stringWithFormat:@"capture: frame %d", gFrames]);
}
@end
static void session(id device)
{
    if (gSession) {
        BOOL running = ((BOOL (*)(id, SEL))objc_msgSend)(gSession, NSSelectorFromString(@"isRunning"));
        BOOL interrupted = ((BOOL (*)(id, SEL))objc_msgSend)(gSession, NSSelectorFromString(@"isInterrupted"));
        say([NSString stringWithFormat:@"capture: session frames=%d running=%d interrupted=%d", gFrames, running, interrupted]);
        return;
    }
    NSError *error = nil;
    id input = ((id (*)(id, SEL, id, NSError **))objc_msgSend)(NSClassFromString(@"AVCaptureDeviceInput"), NSSelectorFromString(@"deviceInputWithDevice:error:"), device, &error);
    if (!input) { say([NSString stringWithFormat:@"capture: input failed %@", error]); return; }
    id captureSession = [[NSClassFromString(@"AVCaptureSession") alloc] init];
    id output = [[NSClassFromString(@"AVCaptureVideoDataOutput") alloc] init];
    static ProbeSink *sink;
    sink = [[ProbeSink alloc] init];
    ((void (*)(id, SEL, id, dispatch_queue_t))objc_msgSend)(output, NSSelectorFromString(@"setSampleBufferDelegate:queue:"), sink, dispatch_queue_create("probe.cam", DISPATCH_QUEUE_SERIAL));
    BOOL canIn = ((BOOL (*)(id, SEL, id))objc_msgSend)(captureSession, NSSelectorFromString(@"canAddInput:"), input);
    BOOL canOut = ((BOOL (*)(id, SEL, id))objc_msgSend)(captureSession, NSSelectorFromString(@"canAddOutput:"), output);
    say([NSString stringWithFormat:@"capture: canAddInput=%d canAddOutput=%d", canIn, canOut]);
    if (!canIn || !canOut) return;
    ((void (*)(id, SEL, id))objc_msgSend)(captureSession, NSSelectorFromString(@"addInput:"), input);
    ((void (*)(id, SEL, id))objc_msgSend)(captureSession, NSSelectorFromString(@"addOutput:"), output);
    gSession = captureSession;
    for (NSString *name in @[@"AVCaptureSessionRuntimeErrorNotification", @"AVCaptureSessionWasInterruptedNotification", @"AVCaptureSessionDidStartRunningNotification", @"AVCaptureSessionDidStopRunningNotification"])
        [[NSNotificationCenter defaultCenter] addObserverForName:name object:captureSession queue:nil usingBlock:^(NSNotification *note) {
            NSString *flat = [[[NSString stringWithFormat:@"%@", note.userInfo] stringByReplacingOccurrencesOfString:@"\n" withString:@" "] stringByReplacingOccurrencesOfString:@"  " withString:@""];
            say([NSString stringWithFormat:@"note %@", [note.name substringFromIndex:9]]);
            for (NSUInteger at = 0; at < flat.length && at < 240; at += 70)
                say([NSString stringWithFormat:@"  %@", [flat substringWithRange:NSMakeRange(at, MIN((NSUInteger)70, flat.length - at))]]);
        }];
    ((void (*)(id, SEL))objc_msgSend)(captureSession, NSSelectorFromString(@"startRunning"));
    say(@"capture: startRunning returned");
}
static void capture(void)
{
    dlopen("/System/Library/Frameworks/AVFoundation.framework/AVFoundation", RTLD_NOW);
    Class device = NSClassFromString(@"AVCaptureDevice");
    Class fig = NSClassFromString(@"AVCaptureFigVideoDevice");
    say(@"capture: begin");
    if (fig) {
        id sources = ((id (*)(id, SEL))objc_msgSend)(fig, NSSelectorFromString(@"_newFigCaptureSources"));
        say([NSString stringWithFormat:@"capture: figSources=%lu", (unsigned long)[sources count]]);
        id figDevices = ((id (*)(id, SEL))objc_msgSend)(fig, NSSelectorFromString(@"_devices"));
        say([NSString stringWithFormat:@"capture: figDevices=%lu", (unsigned long)[figDevices count]]);
        for (id item in figDevices) {
            id type = ((id (*)(id, SEL))objc_msgSend)(item, NSSelectorFromString(@"deviceType"));
            NSInteger position = ((NSInteger (*)(id, SEL))objc_msgSend)(item, NSSelectorFromString(@"position"));
            BOOL connected = ((BOOL (*)(id, SEL))objc_msgSend)(item, NSSelectorFromString(@"isConnected"));
            BOOL hasVideo = ((BOOL (*)(id, SEL, id))objc_msgSend)(item, NSSelectorFromString(@"hasMediaType:"), @"vide");
            id uid = ((id (*)(id, SEL))objc_msgSend)(item, NSSelectorFromString(@"uniqueID"));
            id model = ((id (*)(id, SEL))objc_msgSend)(item, NSSelectorFromString(@"modelID"));
            say([NSString stringWithFormat:@"capture: dev type=%@ pos=%ld connected=%d video=%d uid=%@ model=%@", type, (long)position, connected, hasVideo, uid, model]);
        }
        NSString *one = [[sources description] stringByReplacingOccurrencesOfString:@"\n" withString:@" "];
        say([NSString stringWithFormat:@"capture: src %@", one]);
        id external = *(__unsafe_unretained id *)dlsym(RTLD_DEFAULT, "AVCaptureDeviceTypeExternal");
        id listed = ((id (*)(id, SEL, id, id, NSInteger))objc_msgSend)(device, NSSelectorFromString(@"_devicesWithDeviceTypes:mediaType:position:"), @[external], @"vide", 0);
        say([NSString stringWithFormat:@"capture: _devicesWithDeviceTypes external=%lu", (unsigned long)[listed count]]);
        id discovery = ((id (*)(id, SEL, id, id, NSInteger))objc_msgSend)(NSClassFromString(@"AVCaptureDeviceDiscoverySession"), NSSelectorFromString(@"discoverySessionWithDeviceTypes:mediaType:position:"), @[external], @"vide", 0);
        id found = ((id (*)(id, SEL))objc_msgSend)(discovery, NSSelectorFromString(@"devices"));
        say([NSString stringWithFormat:@"capture: discovery external=%lu", (unsigned long)[found count]]);
        id mediaVideo = @"vide";
        id byId = ((id (*)(id, SEL, id))objc_msgSend)(device, NSSelectorFromString(@"deviceWithUniqueID:"), [(id)[(NSArray *)listed firstObject] valueForKey:@"uniqueID"]);
        say([NSString stringWithFormat:@"capture: deviceWithUniqueID=%@", byId ? @"yes" : @"no"]);
        (void)mediaVideo;
        if (byId) session(byId);
    } else {
        say(@"capture: no AVCaptureFigVideoDevice");
    }
    NSArray *all = [device performSelector:NSSelectorFromString(@"devicesWithMediaType:") withObject:@"vide"];
    say([NSString stringWithFormat:@"avcapture video devices=%lu", (unsigned long)all.count]);
    NSInteger auth = ((NSInteger (*)(id, SEL, id))objc_msgSend)(device, NSSelectorFromString(@"authorizationStatusForMediaType:"), @"vide");
    say([NSString stringWithFormat:@"avcapture auth=%ld", (long)auth]);
}
int main(void)
{
    @autoreleasepool {
        sleep(90);
        say(@"start");
        hidServices();
        say(@"stage hid done");
        capture();
        say(@"stage capture done");
        motion();
        say(@"stage motion done");
        // One follow-up pass catches late provider registration; exit afterwards so the
        // diagnostic probe does not keep a 20-second wakeup loop running all boot.
        sleep(20); hidServices(); capture();
    }
    return 0;
}
