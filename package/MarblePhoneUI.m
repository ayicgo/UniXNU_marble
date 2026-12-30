// SPDX-License-Identifier: MIT
// Single-surface composition for the board display backend.
#import <Foundation/Foundation.h>
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include <IOKit/IOKitLib.h>
#endif
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static bool signature(Method method, char result, unsigned count, const char *arguments)
{
    if (!method || method_getNumberOfArguments(method) != count + 2) return false;
    char *type = method_copyReturnType(method);
    bool valid = type && type[strspn(type, "rnNoORV")] == result;
    free(type);
    for (unsigned i = 0; valid && i < count; ++i) {
        type = method_copyArgumentType(method, i + 2);
        valid = type && type[strspn(type, "rnNoORV")] == arguments[i];
        free(type);
    }
    return valid;
}

// QuartzCore iOS 27.3.1 (24C101): enable CAEnableFramebufferCompression in
// backboardd so CA::OGL::MetalContext::get_surface skips AGX hardware
// tile-store rotation (bit 0x400 / setRotation:) and landscape apps render via
// standard GPU shader rotation (matching iOS 18.7.11 22H384 behavior).
static bool hwRotDisabled;
static void installDisableHardwareSurfaceRotation(const struct mach_header *header, intptr_t slide)
{
    if (__atomic_load_n(&hwRotDisabled, __ATOMIC_ACQUIRE)) return;
    if (!header || header->magic != MH_MAGIC_64) return;
    if (strcmp(getprogname(), "backboardd") != 0) return;
    static const uint8_t kQuartzCoreUUID[16] = {
        0xf4, 0x90, 0xad, 0x80, 0x44, 0x16, 0x30, 0xa1,
        0xb0, 0x81, 0xd7, 0xcd, 0x13, 0x86, 0xac, 0x61
    };
    const struct mach_header_64 *mh = (const struct mach_header_64 *)header;
    const uint8_t *cmd = (const uint8_t *)(mh + 1);
    bool matched = false;
    for (uint32_t i = 0; i < mh->ncmds; ++i) {
        const struct load_command *lc = (const struct load_command *)cmd;
        if (lc->cmd == LC_UUID && lc->cmdsize >= sizeof(struct uuid_command)) {
            const struct uuid_command *uc = (const struct uuid_command *)lc;
            if (memcmp(uc->uuid, kQuartzCoreUUID, 16) == 0) matched = true;
            break;
        }
        if (lc->cmdsize == 0) break;
        cmd += lc->cmdsize;
    }
    if (!matched) return;
    const uint32_t *helper = (const uint32_t *)((uintptr_t)0x18438890cULL + (uintptr_t)slide);
    const uint32_t *callSite = (const uint32_t *)((uintptr_t)0x18438a5dcULL + (uintptr_t)slide);
    // The two 24C101 caches share a UUID and text addresses. Match both
    // ADRPs before selecting the cache-specific page containing the globals.
    uintptr_t page;
    if (helper[0] == 0x90335e48u && helper[6] == 0x90335e49u)
        page = 0x1eaf50000ULL; // N104
    else if (helper[0] == 0x903364a8u && helper[6] == 0x903364a9u)
        page = 0x1eb01c000ULL; // D83
    else return;
    page += (uintptr_t)slide;
    if (helper[1] != 0xf943ed08u ||
        helper[7] != 0x395f8129u || helper[8] != 0x0a280128u ||
        *callSite != 0x97fff8ccu) return;
    volatile uint8_t *fbcFlag = (volatile uint8_t *)(page + 0x7e0);
    volatile int64_t *fbcOnce = (volatile int64_t *)(page + 0x7d8);
    __atomic_store_n(fbcFlag, (uint8_t)1u, __ATOMIC_RELEASE);
    __atomic_store_n(fbcOnce, (int64_t)-1LL, __ATOMIC_RELEASE);
    __atomic_store_n(&hwRotDisabled, true, __ATOMIC_RELEASE);
}

#ifdef MARBLE_DISPLAY_RADIUS
// 24C101 also derives corners from SBHDisplayCornerMetricsForScreenType.
// Its four CGFloat results are used independently of the product ADT.
typedef struct { double a, b, c, d; } MarbleCorners;
typedef struct { double x, y; } MarblePoint;
typedef struct { double width, height; } MarbleSize;
typedef struct { double x, y, width, height; } MarbleRect;
static IMP screenRadius, unscaledRadius, screenExclusionArea, displayInfoExclusionArea;
static IMP origSensorRegionSize, origMinimumScreenEdgeInset, origLayerSetPosition;
static SEL isEmbedded;
static unsigned installedRadii;
static unsigned installedIconSizes;
static unsigned installedDisplayZoom;
static IMP origSplitNormalIconSize, origSplitExpandedIconSize;
static IMP origDisplayZoomModeSize, origCurrentDisplayZoomMode;

// marble 1080x2400 panel metrics mapped onto the 393x852 @ 3x logical canvas:
//   - physical punch-hole spans y ~ 8.5..25.5 pt (center ~ 17.0 pt)
//   - outer panel radius = 70 px -> 25.5 pt
//   - edge inset 4.0 pt encloses the hole cleanly with 21.5 pt concentric corners
//   - 284x110 px (94.67x36.67 pt) matches 24C101's short Dynamic Island and
//     selects STUIStatusBarVisualProvider_DynamicSplitMediumSmallIsland
//   - rounded_corner_content_padding = 47 px -> 17.10 pt (17.0 pt)
#define MARBLE_APERTURE_EDGE_INSET 4.0
#define MARBLE_APERTURE_HEIGHT (110.0 / 3.0)
#define MARBLE_APERTURE_IDLE_WIDTH (284.0 / 3.0)
#if TARGET_OS_IPHONE
#include "MarbleIdleAperture.inc"
#endif

static bool structReturnMatches(Method method, const char *expected)
{
    if (!signature(method, '{', 0, "")) return false;
    char *type = method_copyReturnType(method);
    const char *fields = type ? strchr(type, '=') : NULL;
    bool matches = fields && !strcmp(fields, expected);
    free(type);
    return matches;
}

static bool mainScreenIsZoomed(void)
{
    Class screenClass = objc_lookUpClass("UIScreen");
    if (!screenClass) return false;
    Method mainSel = class_getClassMethod(screenClass, sel_registerName("mainScreen"));
    if (!signature(mainSel, '@', 0, "")) return false;
    id screen = ((id (*)(id, SEL))objc_msgSend)((id)screenClass, sel_registerName("mainScreen"));
    if (!screen) return false;
    Method boundsMethod = class_getInstanceMethod(object_getClass(screen), sel_registerName("bounds"));
    if (!structReturnMatches(boundsMethod, "={CGPoint=dd}{CGSize=dd}}")) return false;
    MarbleRect b = ((MarbleRect (*)(id, SEL))objc_msgSend)(screen, sel_registerName("bounds"));
    double shortSide = (b.width > 0.0 && b.height > 0.0) ? (b.width < b.height ? b.width : b.height) : b.width;
    return shortSide > 0.0 && shortSide < 360.0;
}

static id makeMarbleExclusionShape(double width)
{
    Class shapeClass = objc_lookUpClass("UISDisplaySingleRectShape");
    Method initRect = shapeClass ? class_getInstanceMethod(shapeClass, sel_registerName("initWithRect:")) : NULL;
    if (!shapeClass || !initRect) return nil;
    if (width <= 0.0) width = 393.0;
    MarbleRect hole = {
        (width - MARBLE_APERTURE_IDLE_WIDTH) * 0.5,
        MARBLE_APERTURE_EDGE_INSET,
        MARBLE_APERTURE_IDLE_WIDTH,
        MARBLE_APERTURE_HEIGHT
    };
    id obj = ((id (*)(id, SEL))objc_msgSend)((id)shapeClass, sel_registerName("alloc"));
    obj = ((id (*)(id, SEL, MarbleRect))objc_msgSend)(obj, sel_registerName("initWithRect:"), hole);
    return obj ? [obj autorelease] : nil;
}

static double deviceRadius(id screen, SEL selector)
{
    if (((BOOL (*)(id, SEL))objc_msgSend)(screen, isEmbedded))
        return MARBLE_DISPLAY_RADIUS;
    IMP original = selector == sel_registerName("_displayCornerRadius") ? screenRadius : unscaledRadius;
    return ((double (*)(id, SEL))original)(screen, selector);
}

static id deviceExclusionArea(id screen, SEL selector)
{
    if (((BOOL (*)(id, SEL))objc_msgSend)(screen, isEmbedded)) {
        double width = 393.0;
        Method boundsMethod = class_getInstanceMethod(object_getClass(screen), sel_registerName("bounds"));
        if (structReturnMatches(boundsMethod, "={CGPoint=dd}{CGSize=dd}}")) {
            MarbleRect b = ((MarbleRect (*)(id, SEL))objc_msgSend)(screen, sel_registerName("bounds"));
            double shortSide = (b.width > 0.0 && b.height > 0.0) ? (b.width < b.height ? b.width : b.height) : b.width;
            if (shortSide > 0.0 && shortSide < 360.0)
                return ((id (*)(id, SEL))screenExclusionArea)(screen, selector);
        }
        Method refBounds = class_getInstanceMethod(object_getClass(screen), sel_registerName("_referenceBounds"));
        if (!structReturnMatches(refBounds, "={CGPoint=dd}{CGSize=dd}}"))
            refBounds = boundsMethod;
        if (structReturnMatches(refBounds, "={CGPoint=dd}{CGSize=dd}}")) {
            MarbleRect b = ((MarbleRect (*)(id, SEL))objc_msgSend)(screen, method_getName(refBounds));
            double shortSide = (b.width > 0.0 && b.height > 0.0) ? (b.width < b.height ? b.width : b.height) : b.width;
            if (shortSide > 0.0 && shortSide < 360.0)
                return ((id (*)(id, SEL))screenExclusionArea)(screen, selector);
            if (shortSide > 0.0) width = shortSide;
        }
        id shape = makeMarbleExclusionShape(width);
        if (shape) return shape;
    }
    return ((id (*)(id, SEL))screenExclusionArea)(screen, selector);
}

static id displayInfoExclusion(id provider, SEL selector)
{
    SEL configSel = sel_registerName("displayConfiguration");
    if (class_getInstanceMethod(object_getClass(provider), configSel)) {
        id config = ((id (*)(id, SEL))objc_msgSend)(provider, configSel);
        if (config) {
            SEL mainSel = sel_registerName("isMainDisplay");
            Method isMain = class_getInstanceMethod(object_getClass(config), mainSel);
            if (signature(isMain, 'B', 0, "") && ((BOOL (*)(id, SEL))objc_msgSend)(config, mainSel)) {
                double width = 393.0;
                Method boundsMethod = class_getInstanceMethod(object_getClass(config), sel_registerName("bounds"));
                if (structReturnMatches(boundsMethod, "={CGPoint=dd}{CGSize=dd}}")) {
                    MarbleRect b = ((MarbleRect (*)(id, SEL))objc_msgSend)(config, sel_registerName("bounds"));
                    double shortSide = (b.width > 0.0 && b.height > 0.0) ? (b.width < b.height ? b.width : b.height) : b.width;
                    if (shortSide > 0.0 && shortSide < 360.0)
                        return ((id (*)(id, SEL))displayInfoExclusionArea)(provider, selector);
                    if (shortSide > 0.0) width = shortSide;
                }
                id shape = makeMarbleExclusionShape(width);
                if (shape) return shape;
            }
        }
    }
    return ((id (*)(id, SEL))displayInfoExclusionArea)(provider, selector);
}

static MarbleCorners displayCorners(id object, SEL selector)
{
    (void)object;
    (void)selector;
    const double radius = MARBLE_DISPLAY_RADIUS;
    return (MarbleCorners){radius, radius, radius, radius};
}

// Keep SBSystemApertureViewController._configureVariableBlur intact so
// variableBlurView exists and blurFrame animations settle immediately.
// Disable the full-width backdrop through SBSystemApertureSettings instead.
static BOOL disableApertureBackgroundBlur(id object, SEL selector)
{
    (void)object;
    (void)selector;
    return NO;
}

static MarbleSize marbleSensorRegionSize(id object, SEL selector)
{
    if (mainScreenIsZoomed() && origSensorRegionSize)
        return ((MarbleSize (*)(id, SEL))origSensorRegionSize)(object, selector);
    return (MarbleSize){MARBLE_APERTURE_IDLE_WIDTH, MARBLE_APERTURE_HEIGHT};
}

static double marbleMinimumScreenEdgeInset(id object, SEL selector)
{
    if (mainScreenIsZoomed() && origMinimumScreenEdgeInset)
        return ((double (*)(id, SEL))origMinimumScreenEdgeInset)(object, selector);
    return MARBLE_APERTURE_EDGE_INSET;
}

static void installAperturePolicy(void)
{
    if (!(installedRadii & 8)) {
        Class settings = objc_lookUpClass("SBSystemApertureSettings");
        Method blur = settings ? class_getInstanceMethod(settings, sel_registerName("backgroundBlurEnabled")) : NULL;
        if (signature(blur, 'B', 0, "")) {
            method_setImplementation(blur, (IMP)disableApertureBackgroundBlur);
            installedRadii |= 8;
        }
    }
    if (!(installedRadii & 16)) {
        Class metrics = objc_lookUpClass("SBUISystemApertureLayoutMetrics");
        Method size = metrics ? class_getInstanceMethod(metrics, sel_registerName("sensorRegionSize")) : NULL;
        Method inset = metrics ? class_getInstanceMethod(metrics, sel_registerName("_minimumScreenEdgeInset")) : NULL;
        if (structReturnMatches(size, "=dd}") && signature(inset, 'd', 0, "")) {
            if (method_getImplementation(size) != (IMP)marbleSensorRegionSize)
                origSensorRegionSize = method_getImplementation(size);
            if (method_getImplementation(inset) != (IMP)marbleMinimumScreenEdgeInset)
                origMinimumScreenEdgeInset = method_getImplementation(inset);
            method_setImplementation(size, (IMP)marbleSensorRegionSize);
            method_setImplementation(inset, (IMP)marbleMinimumScreenEdgeInset);
            installedRadii |= 16;
        }
    }
}

static void marbleLayerSetPosition(id layer, SEL selector, MarblePoint pos)
{
    // Ignore an incomplete transform rather than moving the model layer to
    // the origin while its presentation layer is still animating.
    if (!__builtin_isfinite(pos.x) || !__builtin_isfinite(pos.y)) return;
    ((void (*)(id, SEL, MarblePoint))origLayerSetPosition)(layer, selector, pos);
}

static void installLayerPositionGuard(void)
{
    if (origLayerSetPosition) return;
    Class layer = objc_lookUpClass("CALayer");
    Method m = layer ? class_getInstanceMethod(layer, sel_registerName("setPosition:")) : NULL;
    if (!m || !signature(m, 'v', 1, "{")) return;
    IMP current = method_getImplementation(m);
    if (current == (IMP)marbleLayerSetPosition) return;
    origLayerSetPosition = current;
    method_setImplementation(m, (IMP)marbleLayerSetPosition);
}

static double mainScreenScale(void)
{
    Class screenClass = objc_lookUpClass("UIScreen");
    if (!screenClass) return 0.0;
    Method mainSel = class_getClassMethod(screenClass, sel_registerName("mainScreen"));
    if (!signature(mainSel, '@', 0, "")) return 0.0;
    id screen = ((id (*)(id, SEL))objc_msgSend)((id)screenClass, sel_registerName("mainScreen"));
    if (!screen) return 0.0;
    Method scaleMethod = class_getInstanceMethod(object_getClass(screen), sel_registerName("scale"));
    if (!signature(scaleMethod, 'd', 0, "")) return 0.0;
    return ((double (*)(id, SEL))objc_msgSend)(screen, sel_registerName("scale"));
}

static long marbleSplitIconSize(id object, SEL selector)
{
    IMP orig = selector == sel_registerName("normalIconSize")
        ? origSplitNormalIconSize : origSplitExpandedIconSize;
    long size = orig ? ((long (*)(id, SEL))orig)(object, selector) : 1;
    // On 24C101, -[STUIStatusBarVisualProvider_Split normalIconSize] and
    // -expandedIconSize only match 1.07 (5), 1.16 (11), and 1.2412 (13) when
    // screen.scale <= 2.5. DynamicSplit* (D83 island) uses 1.18 / 1.26 / 1.32 /
    // 1.2992, falling back to iconSize=1 (battery 22x11.5, Wi-Fi 15.5, bars 3.0 pt).
    // Remap that miss to iconSize=11 (2x-aligned: battery 28x14, Wi-Fi 17.5, bars 4.0 pt)
    // only on 2x scale; 3x stays untouched.
    double scale = mainScreenScale();
    return (scale > 0.0 && scale <= 2.5 && size == 1) ? 11 : size;
}

static void installSplitIconSizes(void)
{
    if (installedIconSizes == 3) return;
    Class split = objc_lookUpClass("STUIStatusBarVisualProvider_Split");
    if (!split) return;
    if (!(installedIconSizes & 1)) {
        Method m = class_getInstanceMethod(split, sel_registerName("normalIconSize"));
        if (signature(m, 'q', 0, "")) {
            IMP cur = method_getImplementation(m);
            if (cur != (IMP)marbleSplitIconSize) origSplitNormalIconSize = cur;
            method_setImplementation(m, (IMP)marbleSplitIconSize);
            installedIconSizes |= 1;
        }
    }
    if (!(installedIconSizes & 2)) {
        Method m = class_getInstanceMethod(split, sel_registerName("expandedIconSize"));
        if (signature(m, 'q', 0, "")) {
            IMP cur = method_getImplementation(m);
            if (cur != (IMP)marbleSplitIconSize) origSplitExpandedIconSize = cur;
            method_setImplementation(m, (IMP)marbleSplitIconSize);
            installedIconSizes |= 2;
        }
    }
}

// Locked single display mode: 786x1704 @ 2x (393x852 pt, 3x UI size).
static MarbleSize marbleDisplayZoomModeSize(id object, SEL selector)
{
    (void)object;
    (void)selector;
    return (MarbleSize){786.0, 1704.0};
}

static id marbleCurrentDisplayZoomMode(id object, SEL selector)
{
    SEL modesSel = sel_registerName("displayZoomModes");
    Method modesMethod = class_getInstanceMethod(object_getClass(object), modesSel);
    if (signature(modesMethod, '@', 0, "")) {
        id modesObj = ((id (*)(id, SEL))objc_msgSend)(object, modesSel);
        if ([modesObj isKindOfClass:[NSDictionary class]]) {
            NSDictionary *modes = (NSDictionary *)modesObj;
            SEL optSel = sel_registerName("displayZoomOption");
            for (id key in modes) {
                id mode = modes[key];
                Method optMethod = mode ? class_getInstanceMethod(object_getClass(mode), optSel) : NULL;
                if (signature(optMethod, 'Q', 0, "") || signature(optMethod, 'q', 0, "")) {
                    unsigned long opt = ((unsigned long (*)(id, SEL))objc_msgSend)(mode, optSel);
                    if (opt == 0) return mode;
                }
            }
        }
    }
    return origCurrentDisplayZoomMode
        ? ((id (*)(id, SEL))origCurrentDisplayZoomMode)(object, selector)
        : nil;
}

static void marbleIgnoreSetDisplayZoomMode3(id object, SEL selector, id mode, id url, BOOL transition)
{
    (void)object;
    (void)selector;
    (void)mode;
    (void)url;
    (void)transition;
}

static void marbleIgnoreSetDisplayZoomMode2(id object, SEL selector, id mode, id url)
{
    (void)object;
    (void)selector;
    (void)mode;
    (void)url;
}

static void installDisplayZoomModes(void)
{
    if (installedDisplayZoom == 15) return;
    if (!(installedDisplayZoom & 1)) {
        Class modeCls = objc_lookUpClass("DBSDisplayZoomMode");
        Method m = modeCls ? class_getInstanceMethod(modeCls, sel_registerName("size")) : NULL;
        if (structReturnMatches(m, "=dd}")) {
            IMP cur = method_getImplementation(m);
            if (cur != (IMP)marbleDisplayZoomModeSize) origDisplayZoomModeSize = cur;
            method_setImplementation(m, (IMP)marbleDisplayZoomModeSize);
            installedDisplayZoom |= 1;
        }
    }
    Class ctrlCls = objc_lookUpClass("DBSDisplayZoomConfigurationController");
    if (!ctrlCls) return;
    if (!(installedDisplayZoom & 2)) {
        Method m = class_getInstanceMethod(ctrlCls, sel_registerName("currentDisplayZoomMode"));
        if (signature(m, '@', 0, "")) {
            IMP cur = method_getImplementation(m);
            if (cur != (IMP)marbleCurrentDisplayZoomMode) origCurrentDisplayZoomMode = cur;
            method_setImplementation(m, (IMP)marbleCurrentDisplayZoomMode);
            installedDisplayZoom |= 2;
        }
    }
    if (!(installedDisplayZoom & 4)) {
        Method m = class_getInstanceMethod(ctrlCls, sel_registerName("setDisplayZoomMode:withRelaunchURL:transitionWithScreenshot:"));
        if (signature(m, 'v', 3, "@@B")) {
            method_setImplementation(m, (IMP)marbleIgnoreSetDisplayZoomMode3);
            installedDisplayZoom |= 4;
        }
    }
    if (!(installedDisplayZoom & 8)) {
        Method m = class_getInstanceMethod(ctrlCls, sel_registerName("setDisplayZoomMode:withRelaunchURL:"));
        if (signature(m, 'v', 2, "@@")) {
            method_setImplementation(m, (IMP)marbleIgnoreSetDisplayZoomMode2);
            installedDisplayZoom |= 8;
        }
    }
}

static void installDisplayRadii(void)
{
    installSplitIconSizes();
    installDisplayZoomModes();
    if (installedRadii == 255) return;
    if (!(installedRadii & 1)) {
        Class screen = objc_lookUpClass("UIScreen");
        if (screen) {
            isEmbedded = sel_registerName("_isEmbeddedScreen");
            Method scaled = class_getInstanceMethod(screen, sel_registerName("_displayCornerRadius"));
            Method raw = class_getInstanceMethod(screen, sel_registerName("_displayCornerRadiusIgnoringZoom"));
            if (class_getInstanceMethod(screen, isEmbedded) && signature(scaled, 'd', 0, "") &&
                signature(raw, 'd', 0, "")) {
                screenRadius = method_getImplementation(scaled);
                unscaledRadius = method_getImplementation(raw);
                method_setImplementation(scaled, (IMP)deviceRadius);
                method_setImplementation(raw, (IMP)deviceRadius);
                installedRadii |= 1;
            }
        }
    }
    if (!(installedRadii & 64)) {
        Class screen = objc_lookUpClass("UIScreen");
        Method excl = screen ? class_getInstanceMethod(screen, sel_registerName("_exclusionArea")) : NULL;
        if (screen && class_getInstanceMethod(screen, isEmbedded) &&
            objc_lookUpClass("UISDisplaySingleRectShape") && signature(excl, '@', 0, "")) {
            if (method_getImplementation(excl) != (IMP)deviceExclusionArea)
                screenExclusionArea = method_getImplementation(excl);
            method_setImplementation(excl, (IMP)deviceExclusionArea);
            installedRadii |= 64;
        }
    }
    if (!(installedRadii & 128)) {
        Class info = objc_lookUpClass("_UIDisplayInfoProvider");
        Method excl = info ? class_getInstanceMethod(info, sel_registerName("exclusionArea")) : NULL;
        if (info && objc_lookUpClass("UISDisplaySingleRectShape") && signature(excl, '@', 0, "")) {
            if (method_getImplementation(excl) != (IMP)displayInfoExclusion)
                displayInfoExclusionArea = method_getImplementation(excl);
            method_setImplementation(excl, (IMP)displayInfoExclusion);
            installedRadii |= 128;
        }
    }
    installedRadii |= 32;
    if (strcmp(getprogname(), "SpringBoard")) { installedRadii |= 30; return; }
    installLayerPositionGuard();
    installAperturePolicy();
    static const char *const targets[][2] = {
        {"SBFluidSwitcherViewController", "displayCornerRadii"},
        {"SBDeviceApplicationSceneViewController", "_displayCornerRadii"},
    };
    for (unsigned i = 0; i < 2; ++i) {
        unsigned bit = 2u << i;
        if (installedRadii & bit) continue;
        Class cls = objc_lookUpClass(targets[i][0]);
        if (!cls) continue;
        Method method = class_getInstanceMethod(cls, sel_registerName(targets[i][1]));
        if (!structReturnMatches(method, "=dddd}")) continue;
        method_setImplementation(method, (IMP)displayCorners);
        installedRadii |= bit;
    }
}
#endif

#include "MarblePosterGallery.inc"

// Temporary Camera.app startup diagnostics.  MarblePhoneUI.dylib is injected
// into /Applications/Camera.app/Camera by MarbleUiPolicy27; this records the
// AVFoundation and CameraUI call sequence to a file the mediacapture provider
// can read through AppleCamera's diagnostic selector.
static int cameraDiagFd = -1;
static bool cameraDiagInitTried;
static bool cameraDiagHandlers;

static void cameraLog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void cameraLog(const char *fmt, ...)
{
    if (cameraDiagFd < 0) return;
    char line[480];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t len = (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1;
    ssize_t written = write(cameraDiagFd, line, len);
    (void)written;
}

static void cameraDiagInit(void)
{
    if (cameraDiagInitTried) return;
    cameraDiagInitTried = true;
    static const char *const paths[] = {
        "/private/var/tmp/marble_camera_diag.log",
        "/private/var/mobile/tmp/marble_camera_diag.log",
        "/private/var/mobile/Library/Caches/marble_camera_diag.log",
    };
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        cameraDiagFd = open(paths[i], O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (cameraDiagFd >= 0) break;
    }
}

static const char *cameraDescribe(id obj, char *buf, size_t size);

@interface MarbleCameraDiagObserver : NSObject
@end
@implementation MarbleCameraDiagObserver
- (void)cameraNote:(NSNotification *)note
{
    if (!note) return;
    char b[160];
    const char *name = [[note name] UTF8String];
    const char *obj = cameraDescribe([note object], b, sizeof(b));
    id err = [[note userInfo] objectForKey:@"AVCaptureSessionErrorKey"];
    if (!err) err = [[note userInfo] objectForKey:@"error"];
    char eb[192] = "nil";
    if (err) cameraDescribe(err, eb, sizeof(eb));
    cameraLog("[NOTE %s obj=%s err=%s]\n", name ? name : "?", obj, eb);
    if (err) {
        id info = [err userInfo];
        if (info) cameraLog("  errinfo=%.300s\n", [[info description] UTF8String]);
    }
}
@end

static const char *cameraDescribe(id obj, char *buf, size_t size)
{
    if (!obj) {
        snprintf(buf, size, "nil");
        return buf;
    }
    const char *cls = object_getClassName(obj);
    if (!cls) cls = "?";
    if ([obj isKindOfClass:[NSString class]]) {
        const char *text = [(NSString *)obj UTF8String];
        snprintf(buf, size, "%s(\"%.110s\")", cls, text ? text : "");
    } else if ([obj isKindOfClass:[NSArray class]]) {
        snprintf(buf, size, "%s(count=%lu)", cls,
                 (unsigned long)[(NSArray *)obj count]);
    } else if ([obj isKindOfClass:[NSError class]]) {
        NSError *error = (NSError *)obj;
        const char *domain = error.domain ? [error.domain UTF8String] : NULL;
        const char *desc = error.localizedDescription ?
            [error.localizedDescription UTF8String] : NULL;
        snprintf(buf, size, "%s(domain=%.40s code=%ld desc=%.80s)", cls,
                 domain ? domain : "", (long)error.code, desc ? desc : "");
    } else {
        snprintf(buf, size, "%s@%p", cls, (void *)obj);
    }
    return buf;
}

static Method cameraOwnMethod(Class cls, SEL sel, bool classMethod)
{
    if (!cls) return NULL;
    Class target = classMethod ? object_getClass((id)cls) : cls;
    unsigned count = 0;
    Method *methods = class_copyMethodList(target, &count);
    Method found = NULL;
    for (unsigned i = 0; i < count; ++i) {
        if (method_getName(methods[i]) == sel) {
            found = methods[i];
            break;
        }
    }
    free(methods);
    return found;
}

static bool cameraSwizzle(const char *className, const char *selectorName,
    bool classMethod, char resultType, unsigned argumentCount,
    IMP replacement, IMP *original)
{
    if (!original || *original) return false;
    Class cls = objc_lookUpClass(className);
    if (!cls) return false;
    Method method = cameraOwnMethod(cls, sel_registerName(selectorName), classMethod);
    if (!method || method_getNumberOfArguments(method) != argumentCount + 2)
        return false;
    char *type = method_copyReturnType(method);
    char actualType = type ? type[strspn(type, "rnNoORV")] : 0;
    bool matches = actualType == resultType || (resultType == 'c' && actualType == 'B');
    free(type);
    if (!matches) return false;
    *original = method_setImplementation(method, replacement);
    return *original != NULL;
}

#define CAMERA_SWIZZLE_INSTANCE(cls, sel, ret, args, fn, orig) \
    do { if (!(orig)) (void)cameraSwizzle((cls), (sel), false, (ret), (args), (IMP)(fn), &(orig)); } while (0)
#define CAMERA_SWIZZLE_CLASS(cls, sel, ret, args, fn, orig) \
    do { if (!(orig)) (void)cameraSwizzle((cls), (sel), true, (ret), (args), (IMP)(fn), &(orig)); } while (0)

static IMP origDeviceDevices, origDeviceDevicesWithMediaType, origDeviceDefaultWithMediaType;
static IMP origDeviceDefaultWithTypeMediaPosition, origDeviceAuthorizationStatus;
static IMP origDeviceRequestAccess, origDeviceWithUniqueID;

static id cameraDeviceDevices(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origDeviceDevices)(self, cmd);
    char b[192];
    cameraLog("+[AVCaptureDevice devices] -> %s\n", cameraDescribe(result, b, sizeof(b)));
    return result;
}

static id cameraDeviceDevicesWithMediaType(id self, SEL cmd, id mediaType)
{
    id result = ((id (*)(id, SEL, id))origDeviceDevicesWithMediaType)(self, cmd, mediaType);
    char b1[192], b2[192];
    cameraLog("+[AVCaptureDevice devicesWithMediaType:%s] -> %s\n",
              cameraDescribe(mediaType, b1, sizeof(b1)), cameraDescribe(result, b2, sizeof(b2)));
    return result;
}

static id cameraDeviceDefaultWithMediaType(id self, SEL cmd, id mediaType)
{
    id result = ((id (*)(id, SEL, id))origDeviceDefaultWithMediaType)(self, cmd, mediaType);
    char b1[192], b2[192];
    cameraLog("+[AVCaptureDevice defaultDeviceWithMediaType:%s] -> %s\n",
              cameraDescribe(mediaType, b1, sizeof(b1)), cameraDescribe(result, b2, sizeof(b2)));
    return result;
}

static id cameraDeviceDefaultWithTypeMediaPosition(id self, SEL cmd, id deviceType, id mediaType, long position)
{
    id result = ((id (*)(id, SEL, id, id, long))origDeviceDefaultWithTypeMediaPosition)(
        self, cmd, deviceType, mediaType, position);
    char b1[192], b2[192], b3[192];
    cameraLog("+[AVCaptureDevice defaultDeviceWithDeviceType:%s mediaType:%s position:%ld] -> %s\n",
              cameraDescribe(deviceType, b1, sizeof(b1)), cameraDescribe(mediaType, b2, sizeof(b2)),
              position, cameraDescribe(result, b3, sizeof(b3)));
    return result;
}

static long cameraDeviceAuthorizationStatus(id self, SEL cmd, id mediaType)
{
    long result = ((long (*)(id, SEL, id))origDeviceAuthorizationStatus)(self, cmd, mediaType);
    char b[192];
    cameraLog("+[AVCaptureDevice authorizationStatusForMediaType:%s] -> %ld\n",
              cameraDescribe(mediaType, b, sizeof(b)), result);
    return result;
}

static void cameraDeviceRequestAccess(id self, SEL cmd, id mediaType, id completion)
{
    char b[192];
    cameraLog("+[AVCaptureDevice requestAccessForMediaType:%s completion:%p]\n",
              cameraDescribe(mediaType, b, sizeof(b)), (void *)completion);
    ((void (*)(id, SEL, id, id))origDeviceRequestAccess)(self, cmd, mediaType, completion);
}

static id cameraDeviceWithUniqueID(id self, SEL cmd, id uniqueID)
{
    id result = ((id (*)(id, SEL, id))origDeviceWithUniqueID)(self, cmd, uniqueID);
    char b1[192], b2[192];
    cameraLog("+[AVCaptureDevice deviceWithUniqueID:%s] -> %s\n",
              cameraDescribe(uniqueID, b1, sizeof(b1)), cameraDescribe(result, b2, sizeof(b2)));
    return result;
}

static IMP origDiscoveryInit, origDiscoveryWithTypes, origDiscoveryDevices;

static id cameraDiscoveryInit(id self, SEL cmd, id deviceTypes, id mediaType, long position)
{
    id result = ((id (*)(id, SEL, id, id, long))origDiscoveryInit)(self, cmd, deviceTypes, mediaType, position);
    char b1[192], b2[192], b3[192];
    cameraLog("-[AVCaptureDeviceDiscoverySession initWithDeviceTypes:%s mediaType:%s position:%ld] -> %s\n",
              cameraDescribe(deviceTypes, b1, sizeof(b1)), cameraDescribe(mediaType, b2, sizeof(b2)),
              position, cameraDescribe(result, b3, sizeof(b3)));
    return result;
}

static id cameraDiscoveryWithTypes(id self, SEL cmd, id deviceTypes, id mediaType, long position)
{
    id result = ((id (*)(id, SEL, id, id, long))origDiscoveryWithTypes)(self, cmd, deviceTypes, mediaType, position);
    char b1[192], b2[192], b3[192];
    cameraLog("+[AVCaptureDeviceDiscoverySession discoverySessionWithDeviceTypes:%s mediaType:%s position:%ld] -> %s\n",
              cameraDescribe(deviceTypes, b1, sizeof(b1)), cameraDescribe(mediaType, b2, sizeof(b2)),
              position, cameraDescribe(result, b3, sizeof(b3)));
    return result;
}

static id cameraDiscoveryDevices(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origDiscoveryDevices)(self, cmd);
    char b[192];
    cameraLog("-[AVCaptureDeviceDiscoverySession devices] -> %s\n", cameraDescribe(result, b, sizeof(b)));
    return result;
}

static IMP origDeviceUniqueID, origDeviceType, origDevicePosition, origDeviceHasMediaType;
static IMP origDeviceActiveFormat, origDeviceFormats, origDeviceConnected, origDeviceSuspended;
static IMP origDeviceTorchAvailable, origDeviceFlashAvailable, origDeviceFocusPOI, origDeviceExposurePOI;

static id cameraDeviceUniqueID(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origDeviceUniqueID)(self, cmd);
    char b1[192], b2[192];
    cameraLog("[AVCaptureDevice %s uniqueID] -> %s\n",
              object_getClassName(self), cameraDescribe(result, b1, sizeof(b1)));
    (void)b2;
    return result;
}

static id cameraDeviceType(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origDeviceType)(self, cmd);
    char b[192];
    cameraLog("[AVCaptureDevice %s deviceType] -> %s\n",
              object_getClassName(self), cameraDescribe(result, b, sizeof(b)));
    return result;
}

static long cameraDevicePosition(id self, SEL cmd)
{
    long result = ((long (*)(id, SEL))origDevicePosition)(self, cmd);
    cameraLog("[AVCaptureDevice %s position] -> %ld\n", object_getClassName(self), result);
    return result;
}

static BOOL cameraDeviceHasMediaType(id self, SEL cmd, id mediaType)
{
    BOOL result = ((BOOL (*)(id, SEL, id))origDeviceHasMediaType)(self, cmd, mediaType);
    char b[192];
    cameraLog("[AVCaptureDevice %s hasMediaType:%s] -> %d\n",
              object_getClassName(self), cameraDescribe(mediaType, b, sizeof(b)), (int)result);
    return result;
}

static id cameraDeviceActiveFormat(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origDeviceActiveFormat)(self, cmd);
    char b[192];
    cameraLog("[AVCaptureDevice %s activeFormat] -> %s\n",
              object_getClassName(self), cameraDescribe(result, b, sizeof(b)));
    return result;
}

static id cameraDeviceFormats(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origDeviceFormats)(self, cmd);
    char b[192];
    cameraLog("[AVCaptureDevice %s formats] -> %s\n",
              object_getClassName(self), cameraDescribe(result, b, sizeof(b)));
    return result;
}

static BOOL cameraDeviceBoolProperty(id self, SEL cmd, const char *name, IMP original)
{
    BOOL result = ((BOOL (*)(id, SEL))original)(self, cmd);
    cameraLog("[AVCaptureDevice %s %s] -> %d\n", object_getClassName(self), name, (int)result);
    return result;
}

static BOOL cameraDeviceConnected(id self, SEL cmd) { return cameraDeviceBoolProperty(self, cmd, "isConnected", origDeviceConnected); }
static BOOL cameraDeviceSuspended(id self, SEL cmd) { return cameraDeviceBoolProperty(self, cmd, "isSuspended", origDeviceSuspended); }
static BOOL cameraDeviceTorchAvailable(id self, SEL cmd) { return cameraDeviceBoolProperty(self, cmd, "isTorchAvailable", origDeviceTorchAvailable); }
static BOOL cameraDeviceFlashAvailable(id self, SEL cmd) { return cameraDeviceBoolProperty(self, cmd, "isFlashAvailable", origDeviceFlashAvailable); }
static BOOL cameraDeviceFocusPOI(id self, SEL cmd) { return cameraDeviceBoolProperty(self, cmd, "isFocusPointOfInterestSupported", origDeviceFocusPOI); }
static BOOL cameraDeviceExposurePOI(id self, SEL cmd) { return cameraDeviceBoolProperty(self, cmd, "isExposurePointOfInterestSupported", origDeviceExposurePOI); }

static IMP origSessionInit, origSessionBegin, origSessionCommit, origSessionStart, origSessionStop;
static IMP origSessionAddInput, origSessionAddOutput, origSessionCanAddInput, origSessionCanAddOutput;
static IMP origSessionSetPreset, origSessionIsRunning, origSessionCanAddInputPrivate;

static BOOL cameraSessionCanAddInputPrivate(id self, SEL cmd, id input, id *reason)
{
    BOOL result = ((BOOL (*)(id, SEL, id, id *))origSessionCanAddInputPrivate)(self, cmd, input, reason);
    char b1[160], b2[200];
    const char *why = "nil";
    if (reason && *reason) {
        why = cameraDescribe(*reason, b2, sizeof(b2));
    }
    id preset = ((id (*)(id, SEL))objc_msgSend)(self, sel_registerName("sessionPreset"));
    const char *ps = "nil";
    if (preset && [preset isKindOfClass:[NSString class]]) ps = [(NSString *)preset UTF8String];
    cameraLog("-[AVCaptureSession %p _canAddInput:%s preset=%s failureReason:%s] -> %d\n",
              (void *)self, cameraDescribe(input, b1, sizeof(b1)), ps ? ps : "?",
              why, (int)result);
    return result;
}

static id cameraSessionInit(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origSessionInit)(self, cmd);
    char b[192];
    cameraLog("-[AVCaptureSession init] -> %s\n", cameraDescribe(result, b, sizeof(b)));
    return result;
}

static void cameraSessionBegin(id self, SEL cmd)
{
    cameraLog("-[AVCaptureSession %p beginConfiguration]\n", (void *)self);
    ((void (*)(id, SEL))origSessionBegin)(self, cmd);
    cameraLog("-[AVCaptureSession %p beginConfiguration] returned\n", (void *)self);
}

static void cameraSessionCommit(id self, SEL cmd)
{
    cameraLog("-[AVCaptureSession %p commitConfiguration]\n", (void *)self);
    ((void (*)(id, SEL))origSessionCommit)(self, cmd);
    cameraLog("-[AVCaptureSession %p commitConfiguration] returned\n", (void *)self);
}

static void cameraSessionStart(id self, SEL cmd)
{
    cameraLog("-[AVCaptureSession %p startRunning]\n", (void *)self);
    ((void (*)(id, SEL))origSessionStart)(self, cmd);
    cameraLog("-[AVCaptureSession %p startRunning] returned\n", (void *)self);
}

static void cameraSessionStop(id self, SEL cmd)
{
    cameraLog("-[AVCaptureSession %p stopRunning]\n", (void *)self);
    ((void (*)(id, SEL))origSessionStop)(self, cmd);
}

static void cameraSessionAddInput(id self, SEL cmd, id input)
{
    char b[192];
    cameraLog("-[AVCaptureSession %p addInput:%s]\n",
              (void *)self, cameraDescribe(input, b, sizeof(b)));
    ((void (*)(id, SEL, id))origSessionAddInput)(self, cmd, input);
}

static void cameraSessionAddOutput(id self, SEL cmd, id output)
{
    char b[192];
    cameraLog("-[AVCaptureSession %p addOutput:%s]\n",
              (void *)self, cameraDescribe(output, b, sizeof(b)));
    ((void (*)(id, SEL, id))origSessionAddOutput)(self, cmd, output);
}

static BOOL cameraSessionCanAddInput(id self, SEL cmd, id input)
{
    BOOL result = ((BOOL (*)(id, SEL, id))origSessionCanAddInput)(self, cmd, input);
    char b[192];
    cameraLog("-[AVCaptureSession %p canAddInput:%s] -> %d\n",
              (void *)self, cameraDescribe(input, b, sizeof(b)), (int)result);
    return result;
}

static BOOL cameraSessionCanAddOutput(id self, SEL cmd, id output)
{
    BOOL result = ((BOOL (*)(id, SEL, id))origSessionCanAddOutput)(self, cmd, output);
    char b[192];
    cameraLog("-[AVCaptureSession %p canAddOutput:%s] -> %d\n",
              (void *)self, cameraDescribe(output, b, sizeof(b)), (int)result);
    return result;
}

static void cameraSessionSetPreset(id self, SEL cmd, id preset)
{
    char b[192];
    cameraLog("-[AVCaptureSession %p setSessionPreset:%s]\n",
              (void *)self, cameraDescribe(preset, b, sizeof(b)));
    ((void (*)(id, SEL, id))origSessionSetPreset)(self, cmd, preset);
}

static BOOL cameraSessionIsRunning(id self, SEL cmd)
{
    BOOL result = ((BOOL (*)(id, SEL))origSessionIsRunning)(self, cmd);
    static int budget = 40;
    if (budget > 0) {
        --budget;
        cameraLog("-[AVCaptureSession %p isRunning] -> %d\n", (void *)self, (int)result);
    }
    return result;
}

static IMP origDeviceInputWithDevice, origDeviceInputInitWithDevice;
static IMP origPreviewInitWithSession, origPreviewLayerWithSession;
static IMP origXpcInitWithServiceName;
static IMP origVcViewDidLoad, origVcViewWillAppear, origVcViewDidAppear, origVcViewWillDisappear, origVcViewDidDisappear;
static IMP origWindowMakeKey;

static id cameraDeviceInputWithDevice(id self, SEL cmd, id device, void *error)
{
    id result = ((id (*)(id, SEL, id, void *))origDeviceInputWithDevice)(self, cmd, device, error);
    char b1[192], b2[192];
    cameraLog("+[AVCaptureDeviceInput deviceInputWithDevice:%s error:...] -> %s\n",
              cameraDescribe(device, b1, sizeof(b1)), cameraDescribe(result, b2, sizeof(b2)));
    return result;
}

static id cameraDeviceInputInitWithDevice(id self, SEL cmd, id device, void *error)
{
    id result = ((id (*)(id, SEL, id, void *))origDeviceInputInitWithDevice)(self, cmd, device, error);
    char b1[192], b2[192];
    cameraLog("-[AVCaptureDeviceInput initWithDevice:%s error:...] -> %s\n",
              cameraDescribe(device, b1, sizeof(b1)), cameraDescribe(result, b2, sizeof(b2)));
    return result;
}

static id cameraPreviewInitWithSession(id self, SEL cmd, id session)
{
    id result = ((id (*)(id, SEL, id))origPreviewInitWithSession)(self, cmd, session);
    char b[192];
    cameraLog("-[AVCaptureVideoPreviewLayer initWithSession:%p] -> %s\n",
              (void *)session, cameraDescribe(result, b, sizeof(b)));
    return result;
}

static id cameraPreviewLayerWithSession(id self, SEL cmd, id session)
{
    id result = ((id (*)(id, SEL, id))origPreviewLayerWithSession)(self, cmd, session);
    char b[192];
    cameraLog("+[AVCaptureVideoPreviewLayer layerWithSession:%p] -> %s\n",
              (void *)session, cameraDescribe(result, b, sizeof(b)));
    return result;
}

static id cameraXpcInitWithServiceName(id self, SEL cmd, id name)
{
    id result = ((id (*)(id, SEL, id))origXpcInitWithServiceName)(self, cmd, name);
    char b[192];
    cameraLog("-[NSXPCConnection initWithServiceName:%s] -> %s\n",
              cameraDescribe(name, b, sizeof(b)), result ? "ok" : "nil");
    return result;
}

static void cameraVcViewDidLoad(id self, SEL cmd)
{
    cameraLog("-[%s viewDidLoad]\n", object_getClassName(self));
    ((void (*)(id, SEL))origVcViewDidLoad)(self, cmd);
}

static void cameraVcViewWillAppear(id self, SEL cmd, BOOL animated)
{
    cameraLog("-[%s viewWillAppear:%d]\n", object_getClassName(self), (int)animated);
    ((void (*)(id, SEL, BOOL))origVcViewWillAppear)(self, cmd, animated);
}

static void cameraVcViewDidAppear(id self, SEL cmd, BOOL animated)
{
    cameraLog("-[%s viewDidAppear:%d]\n", object_getClassName(self), (int)animated);
    ((void (*)(id, SEL, BOOL))origVcViewDidAppear)(self, cmd, animated);
}

static void cameraVcViewWillDisappear(id self, SEL cmd, BOOL animated)
{
    cameraLog("-[%s viewWillDisappear:%d]\n", object_getClassName(self), (int)animated);
    ((void (*)(id, SEL, BOOL))origVcViewWillDisappear)(self, cmd, animated);
}

static void cameraVcViewDidDisappear(id self, SEL cmd, BOOL animated)
{
    cameraLog("-[%s viewDidDisappear:%d]\n", object_getClassName(self), (int)animated);
    ((void (*)(id, SEL, BOOL))origVcViewDidDisappear)(self, cmd, animated);
}

static void cameraWindowMakeKeyAndVisible(id self, SEL cmd)
{
    cameraLog("-[%s makeKeyAndVisible]\n", object_getClassName(self));
    ((void (*)(id, SEL))origWindowMakeKey)(self, cmd);
}

static void cameraUncaughtException(NSException *exception)
{
    const char *name = exception.name ? [exception.name UTF8String] : NULL;
    const char *reason = exception.reason ? [exception.reason UTF8String] : NULL;
    cameraLog("!! uncaught exception %s: %.300s\n", name ? name : "?", reason ? reason : "");
}

static IMP origFigCopySourceProp;

static id cameraFigCopySourceProp(id self, SEL cmd, id key)
{
    id result = ((id (*)(id, SEL, id))origFigCopySourceProp)(self, cmd, key);
    char kb[96], rb[200];
    const char *ks = "?";
    if (key && [key isKindOfClass:[NSString class]]) ks = [(NSString *)key UTF8String];
    else ks = cameraDescribe(key, kb, sizeof(kb));
    cameraLog("[AVCaptureFigVideoDevice %p %s _copyFigCaptureSourceProperty:%s] -> %s\n",
              (void *)self, object_getClassName(self), ks ? ks : "?", cameraDescribe(result, rb, sizeof(rb)));
    return result;
}

static IMP origFigSupportsPreset, origFormatSessionPresets, origFigFormats;

static BOOL cameraFigSupportsPreset(id self, SEL cmd, id preset)
{
    BOOL result = ((BOOL (*)(id, SEL, id))origFigSupportsPreset)(self, cmd, preset);
    char b1[160];
    const char *p = "nil";
    if (preset && [preset isKindOfClass:[NSString class]])
        p = [(NSString *)preset UTF8String];
    else p = cameraDescribe(preset, b1, sizeof(b1));
    static int budget = 40;
    if (budget > 0) {
        --budget;
        cameraLog("[AVCaptureFigVideoDevice %p %s supportsAVCaptureSessionPreset:%s] -> %d\n",
                  (void *)self, object_getClassName(self), p ? p : "?", (int)result);
    }
    return result;
}

static id cameraFormatSessionPresets(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origFormatSessionPresets)(self, cmd);
    char b[200];
    static int budget = 30;
    if (budget > 0) {
        --budget;
        cameraLog("[AVCaptureDeviceFormat %s AVCaptureSessionPresets] -> %s desc=%s\n",
                  object_getClassName(self), cameraDescribe(result, b, sizeof(b)),
                  result ? [[result description] UTF8String] : "nil");
    }
    return result;
}

static id cameraFigFormats(id self, SEL cmd)
{
    id result = ((id (*)(id, SEL))origFigFormats)(self, cmd);
    char b[200];
    static int log_budget = 24;
    static int detail_budget = 4;
    static int uid_budget = 8;
    if (log_budget > 0) {
        --log_budget;
        if (uid_budget > 0) {
            --uid_budget;
            id uid = ((id (*)(id, SEL))origDeviceUniqueID)((id)self, sel_registerName("uniqueID"));
            char ub[96];
            cameraLog("[AVCaptureFigVideoDevice %p uid=%s formats] -> %s\n", (void *)self,
                      cameraDescribe(uid, ub, sizeof(ub)),
                      cameraDescribe(result, b, sizeof(b)));
        } else {
            cameraLog("[AVCaptureFigVideoDevice %p %s formats] -> %s\n", (void *)self,
                      object_getClassName(self), cameraDescribe(result, b, sizeof(b)));
        }
    }
    if (detail_budget > 0 && [result isKindOfClass:[NSArray class]]) {
        --detail_budget;
        NSArray *arr = (NSArray *)result;
        for (NSUInteger i = 0; i < [arr count] && i < 6; ++i) {
            id f = [arr objectAtIndex:i];
            cameraLog("  format[%lu] class=%s desc=%.250s\n", (unsigned long)i,
                      object_getClassName(f), f ? [[f description] UTF8String] : "nil");
        }
    }
    return result;
}

static void installCameraDiagnostics(void)
{
    if (strcmp(getprogname(), "Camera") != 0) return;
    cameraDiagInit();
    if (cameraDiagFd < 0) return;
    if (!cameraDiagHandlers) {
        cameraDiagHandlers = true;
        NSSetUncaughtExceptionHandler(cameraUncaughtException);
        cameraLog("--- Camera diag start pid=%d ---\n", getpid());
        static MarbleCameraDiagObserver *noteObserver;
        if (!noteObserver) {
            noteObserver = [[MarbleCameraDiagObserver alloc] init];
            NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
            [nc addObserver:noteObserver selector:@selector(cameraNote:)
                       name:@"AVCaptureSessionRuntimeErrorNotification" object:nil];
            [nc addObserver:noteObserver selector:@selector(cameraNote:)
                       name:@"AVCaptureSessionWasInterruptedNotification" object:nil];
            [nc addObserver:noteObserver selector:@selector(cameraNote:)
                       name:@"AVCaptureSessionInterruptionEndedNotification" object:nil];
            [nc addObserver:noteObserver selector:@selector(cameraNote:)
                       name:@"AVCaptureSessionDidStartRunningNotification" object:nil];
            [nc addObserver:noteObserver selector:@selector(cameraNote:)
                       name:@"AVCaptureSessionDidStopRunningNotification" object:nil];
        }
    }

    CAMERA_SWIZZLE_CLASS("AVCaptureDevice", "devices", '@', 0, cameraDeviceDevices, origDeviceDevices);
    CAMERA_SWIZZLE_CLASS("AVCaptureDevice", "devicesWithMediaType:", '@', 1, cameraDeviceDevicesWithMediaType, origDeviceDevicesWithMediaType);
    CAMERA_SWIZZLE_CLASS("AVCaptureDevice", "defaultDeviceWithMediaType:", '@', 1, cameraDeviceDefaultWithMediaType, origDeviceDefaultWithMediaType);
    CAMERA_SWIZZLE_CLASS("AVCaptureDevice", "defaultDeviceWithDeviceType:mediaType:position:", '@', 3, cameraDeviceDefaultWithTypeMediaPosition, origDeviceDefaultWithTypeMediaPosition);
    CAMERA_SWIZZLE_CLASS("AVCaptureDevice", "authorizationStatusForMediaType:", 'q', 1, cameraDeviceAuthorizationStatus, origDeviceAuthorizationStatus);
    CAMERA_SWIZZLE_CLASS("AVCaptureDevice", "requestAccessForMediaType:completionHandler:", 'v', 2, cameraDeviceRequestAccess, origDeviceRequestAccess);
    CAMERA_SWIZZLE_CLASS("AVCaptureDevice", "deviceWithUniqueID:", '@', 1, cameraDeviceWithUniqueID, origDeviceWithUniqueID);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDeviceDiscoverySession", "initWithDeviceTypes:mediaType:position:", '@', 3, cameraDiscoveryInit, origDiscoveryInit);
    CAMERA_SWIZZLE_CLASS("AVCaptureDeviceDiscoverySession", "discoverySessionWithDeviceTypes:mediaType:position:", '@', 3, cameraDiscoveryWithTypes, origDiscoveryWithTypes);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDeviceDiscoverySession", "devices", '@', 0, cameraDiscoveryDevices, origDiscoveryDevices);

    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "uniqueID", '@', 0, cameraDeviceUniqueID, origDeviceUniqueID);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "deviceType", '@', 0, cameraDeviceType, origDeviceType);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "position", 'q', 0, cameraDevicePosition, origDevicePosition);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "hasMediaType:", 'c', 1, cameraDeviceHasMediaType, origDeviceHasMediaType);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "activeFormat", '@', 0, cameraDeviceActiveFormat, origDeviceActiveFormat);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "formats", '@', 0, cameraDeviceFormats, origDeviceFormats);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "isConnected", 'c', 0, cameraDeviceConnected, origDeviceConnected);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "isSuspended", 'c', 0, cameraDeviceSuspended, origDeviceSuspended);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "isTorchAvailable", 'c', 0, cameraDeviceTorchAvailable, origDeviceTorchAvailable);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "isFlashAvailable", 'c', 0, cameraDeviceFlashAvailable, origDeviceFlashAvailable);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "isFocusPointOfInterestSupported", 'c', 0, cameraDeviceFocusPOI, origDeviceFocusPOI);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDevice", "isExposurePointOfInterestSupported", 'c', 0, cameraDeviceExposurePOI, origDeviceExposurePOI);

    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "init", '@', 0, cameraSessionInit, origSessionInit);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "beginConfiguration", 'v', 0, cameraSessionBegin, origSessionBegin);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "commitConfiguration", 'v', 0, cameraSessionCommit, origSessionCommit);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "startRunning", 'v', 0, cameraSessionStart, origSessionStart);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "stopRunning", 'v', 0, cameraSessionStop, origSessionStop);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "addInput:", 'v', 1, cameraSessionAddInput, origSessionAddInput);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "addOutput:", 'v', 1, cameraSessionAddOutput, origSessionAddOutput);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "canAddInput:", 'c', 1, cameraSessionCanAddInput, origSessionCanAddInput);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "_canAddInput:failureReason:", 'c', 2, cameraSessionCanAddInputPrivate, origSessionCanAddInputPrivate);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureFigVideoDevice", "supportsAVCaptureSessionPreset:", 'c', 1, cameraFigSupportsPreset, origFigSupportsPreset);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDeviceFormat", "AVCaptureSessionPresets", '@', 0, cameraFormatSessionPresets, origFormatSessionPresets);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureFigVideoDevice", "formats", '@', 0, cameraFigFormats, origFigFormats);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureFigVideoDevice", "_copyFigCaptureSourceProperty:", '@', 1, cameraFigCopySourceProp, origFigCopySourceProp);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "canAddOutput:", 'c', 1, cameraSessionCanAddOutput, origSessionCanAddOutput);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "setSessionPreset:", 'v', 1, cameraSessionSetPreset, origSessionSetPreset);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureSession", "isRunning", 'c', 0, cameraSessionIsRunning, origSessionIsRunning);

    CAMERA_SWIZZLE_CLASS("AVCaptureDeviceInput", "deviceInputWithDevice:error:", '@', 2, cameraDeviceInputWithDevice, origDeviceInputWithDevice);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureDeviceInput", "initWithDevice:error:", '@', 2, cameraDeviceInputInitWithDevice, origDeviceInputInitWithDevice);
    CAMERA_SWIZZLE_INSTANCE("AVCaptureVideoPreviewLayer", "initWithSession:", '@', 1, cameraPreviewInitWithSession, origPreviewInitWithSession);
    CAMERA_SWIZZLE_CLASS("AVCaptureVideoPreviewLayer", "layerWithSession:", '@', 1, cameraPreviewLayerWithSession, origPreviewLayerWithSession);
    CAMERA_SWIZZLE_INSTANCE("NSXPCConnection", "initWithServiceName:", '@', 1, cameraXpcInitWithServiceName, origXpcInitWithServiceName);

    CAMERA_SWIZZLE_INSTANCE("UIViewController", "viewDidLoad", 'v', 0, cameraVcViewDidLoad, origVcViewDidLoad);
    CAMERA_SWIZZLE_INSTANCE("UIViewController", "viewWillAppear:", 'v', 1, cameraVcViewWillAppear, origVcViewWillAppear);
    CAMERA_SWIZZLE_INSTANCE("UIViewController", "viewDidAppear:", 'v', 1, cameraVcViewDidAppear, origVcViewDidAppear);
    CAMERA_SWIZZLE_INSTANCE("UIViewController", "viewWillDisappear:", 'v', 1, cameraVcViewWillDisappear, origVcViewWillDisappear);
    CAMERA_SWIZZLE_INSTANCE("UIViewController", "viewDidDisappear:", 'v', 1, cameraVcViewDidDisappear, origVcViewDidDisappear);
    CAMERA_SWIZZLE_INSTANCE("UIWindow", "makeKeyAndVisible", 'v', 0, cameraWindowMakeKeyAndVisible, origWindowMakeKey);
    static bool reported;
    if (!reported) {
        reported = true;
        cameraLog("swizzle dev=%d/%d session=%d/%d input=%d/%d preview=%d/%d xpc=%d/%d vc=%d/%d window=%d/%d\n",
            (origDeviceDevices != NULL) + (origDeviceDevicesWithMediaType != NULL) +
            (origDeviceDefaultWithMediaType != NULL) + (origDeviceDefaultWithTypeMediaPosition != NULL) +
            (origDeviceAuthorizationStatus != NULL) + (origDeviceRequestAccess != NULL) +
            (origDeviceWithUniqueID != NULL) + (origDeviceUniqueID != NULL) +
            (origDeviceType != NULL) + (origDevicePosition != NULL) + (origDeviceHasMediaType != NULL) +
            (origDeviceActiveFormat != NULL) + (origDeviceFormats != NULL) + (origDeviceConnected != NULL) +
            (origDeviceSuspended != NULL) + (origDeviceTorchAvailable != NULL) + (origDeviceFlashAvailable != NULL) +
            (origDeviceFocusPOI != NULL) + (origDeviceExposurePOI != NULL), 19,
            (origSessionInit != NULL) + (origSessionBegin != NULL) + (origSessionCommit != NULL) +
            (origSessionStart != NULL) + (origSessionStop != NULL) + (origSessionAddInput != NULL) +
            (origSessionAddOutput != NULL) + (origSessionCanAddInput != NULL) + (origSessionCanAddOutput != NULL) +
            (origSessionSetPreset != NULL) + (origSessionIsRunning != NULL), 11,
            (origDeviceInputWithDevice != NULL) + (origDeviceInputInitWithDevice != NULL), 2,
            (origPreviewInitWithSession != NULL) + (origPreviewLayerWithSession != NULL), 2,
            (origXpcInitWithServiceName != NULL), 1,
            (origVcViewDidLoad != NULL) + (origVcViewWillAppear != NULL) + (origVcViewDidAppear != NULL) +
            (origVcViewWillDisappear != NULL) + (origVcViewDidDisappear != NULL), 5,
            (origWindowMakeKey != NULL), 1);
    }
}

static void imageAdded(const struct mach_header *header, intptr_t slide)
{
    installCameraDiagnostics();
    installPosterSectionTitles();
#ifdef MARBLE_DISPLAY_RADIUS
    installDisplayRadii();
#endif
    installDisableHardwareSurfaceRotation(header, slide);
}

static void clearDirContents(NSFileManager *fm, NSString *dir, unsigned long *removed, unsigned long *failed)
{
    BOOL isDir = NO;
    if (![fm fileExistsAtPath:dir isDirectory:&isDir] || !isDir) return;
    NSArray<NSString *> *items = [fm contentsOfDirectoryAtPath:dir error:nil];
    for (NSString *name in items) {
        NSString *path = [dir stringByAppendingPathComponent:name];
        if ([fm removeItemAtPath:path error:nil]) {
            (*removed)++;
        } else {
            (*failed)++;
        }
    }
}

static void purgeStaleIconCacheOnce(void)
{
    const char *prog = getprogname();
    if (!prog) return;
    if (strcmp(prog, "SpringBoard") != 0 &&
        strcmp(prog, "lsd") != 0 &&
        strcmp(prog, "iconservicesagent") != 0) return;
    const char *stampDir = "/private/var/mobile/Library/Caches/org.unixnu.metal";
    const char *stampPath = "/private/var/mobile/Library/Caches/org.unixnu.metal/.iconscache-purged-v123";
    (void)mkdir(stampDir, 0755);
    int fd = open(stampPath, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return;
    unsigned long removed = 0;
    unsigned long failed = 0;
    @autoreleasepool {
        NSFileManager *fm = [NSFileManager defaultManager];
        NSArray<NSString *> *dirs = @[
            @"/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.lsd.iconscache/Library/Caches/com.apple.IconsCache",
            @"/private/var/mobile/Library/Caches/com.apple.IconsCache",
            @"/private/var/mobile/Library/Caches/com.apple.SpringBoard/IconCache",
        ];
        for (NSString *dir in dirs) {
            clearDirContents(fm, dir, &removed, &failed);
        }
    }
    char buf[160];
    int n = snprintf(buf, sizeof(buf), "proc=%s removed=%lu failed=%lu\n", prog, removed, failed);
    if (n > 0) (void)write(fd, buf, (size_t)n);
    close(fd);
}

#include "MarbleMotionUI.inc"

#if TARGET_OS_IPHONE
#define MARBLE_DYLD_INTERPOSE(_replacement, _replacee) \
    __attribute__((used)) static struct { const void *replacement; const void *replacee; } \
    _marble_interpose_##_replacee __attribute__((section("__DATA,__interpose"))) = { \
        (const void *)(unsigned long)&_replacement, \
        (const void *)(unsigned long)&_replacee \
    };

extern CFTypeRef MGCopyAnswer(CFStringRef, CFDictionaryRef);
extern CFDictionaryRef MGCopyMultipleAnswers(CFArrayRef, CFDictionaryRef);

static CFTypeRef marbleDisplayAnswerForKey(CFStringRef key)
{
    if (!key || CFGetTypeID(key) != CFStringGetTypeID()) return NULL;
    if (CFEqual(key, CFSTR("main-screen-scale"))) {
        float scale = 2.0f;
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat32Type, &scale);
    }
    if (CFEqual(key, CFSTR("artwork-scale-factor"))) {
        int32_t scale = 2;
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &scale);
    }
    if (CFEqual(key, CFSTR("main-screen-width"))) {
        int32_t val = 786;
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &val);
    }
    if (CFEqual(key, CFSTR("main-screen-height"))) {
        int32_t val = 1704;
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &val);
    }
    if (CFEqual(key, CFSTR("main-screen-pitch"))) {
        int32_t val = 307;
        return CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &val);
    }
    return NULL;
}

static CFTypeRef marbleMGCopyAnswer(CFStringRef key, CFDictionaryRef options)
{
    CFTypeRef val = marbleDisplayAnswerForKey(key);
    if (val) return val;
    return MGCopyAnswer(key, options);
}

static CFDictionaryRef marbleMGCopyMultipleAnswers(CFArrayRef keys, CFDictionaryRef options)
{
    CFDictionaryRef result = MGCopyMultipleAnswers(keys, options);
    if (!keys || !result) return result;
    static const CFStringRef kKeys[5] = {
        CFSTR("main-screen-scale"),
        CFSTR("artwork-scale-factor"),
        CFSTR("main-screen-width"),
        CFSTR("main-screen-height"),
        CFSTR("main-screen-pitch"),
    };
    CFMutableDictionaryRef mutable = NULL;
    for (unsigned i = 0; i < 5; ++i) {
        if (!CFDictionaryContainsKey(result, kKeys[i])) continue;
        CFTypeRef val = marbleDisplayAnswerForKey(kKeys[i]);
        if (!val) continue;
        if (!mutable) mutable = CFDictionaryCreateMutableCopy(kCFAllocatorDefault, 0, result);
        if (mutable) CFDictionarySetValue(mutable, kKeys[i], val);
        CFRelease(val);
    }
    if (!mutable) return result;
    CFRelease(result);
    return mutable;
}

MARBLE_DYLD_INTERPOSE(marbleMGCopyAnswer, MGCopyAnswer)
MARBLE_DYLD_INTERPOSE(marbleMGCopyMultipleAnswers, MGCopyMultipleAnswers)
#endif

__attribute__((constructor)) static void initialize(void)
{
    installMotionUI();
    installCameraDiagnostics();
#ifdef MARBLE_DISPLAY_RADIUS
#if TARGET_OS_IPHONE
    installIdleAperture();
#endif
    installDisplayRadii();
#endif
    purgeStaleIconCacheOnce();
    _dyld_register_func_for_add_image(imageAdded);
}
