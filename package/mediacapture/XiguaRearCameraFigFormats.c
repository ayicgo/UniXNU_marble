/* SPDX-License-Identifier: BSD-2-Clause */
#include "XiguaRearCameraFigFormats.h"
#include "XiguaRearCameraTransport.h"

#include <CoreMedia/CMFormatDescription.h>
#include <CoreVideo/CVPixelBuffer.h>
#include <math.h>
#include <stdbool.h>

static CFMutableDictionaryRef dictionary(void)
{
    return CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
}

static bool number(CFMutableDictionaryRef dict, CFStringRef key, double value)
{
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberDoubleType, &value);
    if (!n)
        return false;
    CFDictionarySetValue(dict, key, n);
    CFRelease(n);
    return true;
}

static CFArrayRef output_pixel_formats(void)
{
    const int32_t formats[] = {
        kCVPixelFormatType_420YpCbCr8BiPlanarFullRange,
        kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,
    };
    CFNumberRef full = CFNumberCreate(NULL, kCFNumberSInt32Type, &formats[0]);
    CFNumberRef video = CFNumberCreate(NULL, kCFNumberSInt32Type, &formats[1]);
    const void *values[] = {full, video};
    CFArrayRef result = full && video ? CFArrayCreate(NULL, values, 2, &kCFTypeArrayCallBacks) : NULL;
    if (video) CFRelease(video);
    if (full) CFRelease(full);
    return result;
}

static CFDictionaryRef output_format(CFArrayRef pixels, int32_t width, int32_t height)
{
    CFMutableDictionaryRef result = dictionary();
    if (!result)
        return NULL;
    CFDictionarySetValue(result, CFSTR("SupportedPixelFormats"), pixels);
    if (!number(result, CFSTR("NativeWidth"), width) ||
        !number(result, CFSTR("NativeHeight"), height) ||
        !number(result, CFSTR("MaxDownscaleFactor"), 32) ||
        !number(result, CFSTR("MaxScaleFactor"), 2) ||
        !number(result, CFSTR("MinScaleFactor"), 1.0 / 32) ||
        !number(result, CFSTR("OutputWidthAlignmentRequirement"), 2)) {
        CFRelease(result);
        return NULL;
    }
    return result;
}

/*
 * Report exact FigCaptureStreamFormats matching our dual-camera D94 AVCaptureSession.plist:
 *   Back Camera (IMX890):  Photo = 4096x3072 @ 30fps, Video-30 = 4096x2304 @ 30fps
 *   Front Camera (S5K3P9): Photo = 2304x1728 @ 30fps, Video-30 = 2304x1296 @ 30fps
 */
static CFDictionaryRef sensor_format(const CFStringRef output_keys[XiguaCameraFigOutputCount],
    CFArrayRef pixels, int32_t sensor_w, int32_t sensor_h, int32_t crop_h, double fov,
    CFStringRef name, int32_t match_sensor_w, int32_t match_sensor_h, int32_t match_fes_w,
    int32_t match_fes_h, int32_t match_max_fps, bool match_fes, bool match_sifr)
{
    CFMutableDictionaryRef result = dictionary();
    CFMutableDictionaryRef outputs = dictionary();
    CMVideoFormatDescriptionRef description = NULL;
    if (!result || !outputs || CMVideoFormatDescriptionCreate(NULL,
        kCVPixelFormatType_420YpCbCr8BiPlanarFullRange, sensor_w,
        crop_h, NULL, &description))
        goto fail;

    for (unsigned i = 0; i < XiguaCameraFigOutputCount; ++i) {
        CFDictionaryRef output = output_format(pixels, sensor_w, crop_h);
        if (!output)
            goto fail;
        CFDictionarySetValue(outputs, output_keys[i], output);
        CFRelease(output);
    }
    CFDictionarySetValue(result, CFSTR("Name"), name);
    CFDictionarySetValue(result, CFSTR("FormatDescription"), description);
    CFDictionarySetValue(result, CFSTR("SupportedOutputs"), outputs);
    CFDictionarySetValue(result, CFSTR("VideoIsBinned"), kCFBooleanFalse);
    /* Fields consumed by CMCapture's _csu_resolveFormatIndexForNamedStreamFormat() to
     * match a FigCaptureStreamFormats entry in the D83 AVCaptureSession.plist. These are
     * sensor-mode geometry/properties, distinct from the transport output dimensions used
     * for FormatDescription/SupportedOutputs above. Keep them aligned with D83 plist:
     *   Back Camera  Photo: 4224x3024, FES=false, MaxFrameRate=60, SIFR=true
     *   Back Camera  Video-FullSensor-FES-30: 4224x3024, FES=2464x1764, MaxFrameRate=30, SIFR=true
     *   Front Camera Photo: 4032x3024, FES=false, MaxFrameRate unconstrained, SIFR=true
     *   Front Camera Video-FullSensor-FES-30: 4032x3024, FES=2112x1584, MaxFrameRate=30, SIFR=true */
    if (!number(result, CFSTR("SensorWidth"), match_sensor_w) ||
        !number(result, CFSTR("SensorHeight"), match_sensor_h) ||
        !number(result, CFSTR("FrontEndScalerOutputWidth"), match_fes_w) ||
        !number(result, CFSTR("FrontEndScalerOutputHeight"), match_fes_h) ||
        !number(result, CFSTR("SensorHDRMode"), 0) ||
        !number(result, CFSTR("QuadraBinningFactor"), 0) ||
        !number(result, CFSTR("SIFRBinningFactor"), 1) ||
        !number(result, CFSTR("VideoMaxFrameRate"), match_max_fps) ||
        !number(result, CFSTR("VideoMaxWidth"), sensor_w) ||
        !number(result, CFSTR("VideoMaxHeight"), crop_h) ||
        !number(result, CFSTR("SensorCropWidth"), sensor_w) ||
        !number(result, CFSTR("SensorCropHeight"), crop_h) ||
        !number(result, CFSTR("PreGDCSensorCropWidth"), sensor_w) ||
        !number(result, CFSTR("PreGDCSensorCropHeight"), crop_h) ||
        !number(result, CFSTR("PostGDCCropWidth"), sensor_w) ||
        !number(result, CFSTR("PostGDCCropHeight"), crop_h) ||
        !number(result, CFSTR("GeometricDistortionCorrectedNativeWidth"), sensor_w) ||
        !number(result, CFSTR("GeometricDistortionCorrectedNativeHeight"), crop_h) ||
        !number(result, CFSTR("VideoRawBitDepth"), 10) ||
        !number(result, CFSTR("VideoFieldOfView"), fov) ||
        !number(result, CFSTR("VideoMinFrameRate"), 1))
        goto fail;
    CFDictionarySetValue(result, CFSTR("FES"), match_fes ? kCFBooleanTrue : kCFBooleanFalse);
    CFDictionarySetValue(result, CFSTR("SIFREnabled"), match_sifr ? kCFBooleanTrue : kCFBooleanFalse);
    CFDictionarySetValue(result, CFSTR("OptimizedForMidFrameSynchronization"), kCFBooleanFalse);
    CFDictionarySetValue(result, CFSTR("SensorSigningEnabled"), kCFBooleanFalse);
    CFRelease(description);
    CFRelease(outputs);
    return result;

fail:
    if (description) CFRelease(description);
    if (outputs) CFRelease(outputs);
    if (result) CFRelease(result);
    return NULL;
}

CFArrayRef xigua_camera_fig_create_formats(const CFStringRef output_keys[XiguaCameraFigOutputCount],
    uint32_t camera_id)
{
    for (unsigned i = 0; i < XiguaCameraFigOutputCount; ++i)
        if (!output_keys[i])
            return NULL;
    CFArrayRef pixels = output_pixel_formats();
    if (!pixels)
        return NULL;

    int32_t sw = (camera_id == XiguaCameraIdFront) ? XiguaCameraFrontWidth :
        ((camera_id == XiguaCameraIdUltraWide) ? XiguaCameraUltraWideWidth : XiguaCameraTransportWidth);
    int32_t sh = (camera_id == XiguaCameraIdFront) ? XiguaCameraFrontHeight :
        ((camera_id == XiguaCameraIdUltraWide) ? XiguaCameraUltraWideHeight : XiguaCameraTransportHeight);
    int32_t video_h = (sw * 9 / 16) & ~1;
    double fov = (camera_id == XiguaCameraIdFront) ? 72.0 :
        ((camera_id == XiguaCameraIdUltraWide) ? 112.0 : 68.5);

    /* Names must match AVCaptureDevices[i]->MultiStream->FigCaptureStreamFormats keys in the
     * D83 AVCaptureSession.plist; AVCaptureDeviceFormats entries are derived from them. */
    CFStringRef photo_name = CFSTR("Photo");
    CFStringRef video_name = CFSTR("Video-FullSensor-FES-30");
    const bool front = (camera_id == XiguaCameraIdFront);
    const int32_t match_w = front ? 4032 : 4224;
    const int32_t match_h = 3024;
    const int32_t match_fes_w = front ? 2112 : 2464;
    const int32_t match_fes_h = front ? 1584 : 1764;
    CFDictionaryRef photo = sensor_format(output_keys, pixels, sw, sh, sh, fov, photo_name,
        match_w, match_h, 0, 0, front ? 30 : 60, false, true);
    if (photo)
        CFDictionarySetValue((CFMutableDictionaryRef)photo,
            CFSTR("FullBinSIFROnSecondaryCameraAllowed"), kCFBooleanTrue);
    CFDictionaryRef video = sensor_format(output_keys, pixels, sw, sh, video_h, fov, video_name,
        match_w, match_h, match_fes_w, match_fes_h, 30, true, true);
    const void *values[XiguaCameraFigFormatCount] = {photo, video};
    CFArrayRef result = photo && video ?
        CFArrayCreate(NULL, values, XiguaCameraFigFormatCount, &kCFTypeArrayCallBacks) : NULL;
    if (video) CFRelease(video);
    if (photo) CFRelease(photo);
    CFRelease(pixels);
    return result;
}
