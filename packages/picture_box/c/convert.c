// Between RGBA and the form that H.264 is made from: light in full, colour at half the size.
#include "engine.h"
#include <Accelerate/Accelerate.h>

// All of it on the calling thread.
enum { QUIETLY = kvImageDoNotTile };

static vImage_ARGBToYpCbCr to_video;
static vImage_YpCbCrToARGB from_709, from_601;
static bool ready;

static void prepare(void) {
    vImage_YpCbCrPixelRange range = {16, 128, 235, 240, 235, 16, 240, 16};
    vImageYpCbCrType video = kvImage420Yp8_CbCr8;
    vImageARGBType order = kvImageARGB8888;
    ready = !vImageConvert_ARGBToYpCbCr_GenerateConversion(kvImage_ARGBToYpCbCrMatrix_ITU_R_709_2, &range, &to_video, order, video, 0) &&
            !vImageConvert_YpCbCrToARGB_GenerateConversion(kvImage_YpCbCrToARGBMatrix_ITU_R_709_2, &range, &from_709, video, order, 0) &&
            !vImageConvert_YpCbCrToARGB_GenerateConversion(kvImage_YpCbCrToARGBMatrix_ITU_R_601_4, &range, &from_601, video, order, 0);
}

static bool prepared(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, prepare);
    return ready;
}

CFDictionaryRef engine_one(CFStringRef key, CFTypeRef value) {
    return CFDictionaryCreate(NULL, (const void *[]){key}, (const void *[]){value}, 1, &kCFTypeDictionaryKeyCallBacks,
                              &kCFTypeDictionaryValueCallBacks);
}

CFDictionaryRef engine_video_form(void) {
    int32_t form = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    CFNumberRef number = CFNumberCreate(NULL, kCFNumberSInt32Type, &form);
    CFDictionaryRef one = engine_one(kCVPixelBufferPixelFormatTypeKey, number);
    CFRelease(number);
    return one;
}

static vImage_Buffer plane(CVPixelBufferRef b, size_t i) {
    return (vImage_Buffer){CVPixelBufferGetBaseAddressOfPlane(b, i), CVPixelBufferGetHeightOfPlane(b, i),
                           CVPixelBufferGetWidthOfPlane(b, i), CVPixelBufferGetBytesPerRowOfPlane(b, i)};
}

static bool is_video(CVPixelBufferRef b) {
    return CVPixelBufferGetPixelFormatType(b) == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange && CVPixelBufferGetPlaneCount(b) == 2;
}

bool convert_in(const uint8_t *pixels, uint32_t w, uint32_t h, CVPixelBufferRef into) {
    if (!prepared() || !is_video(into) || CVPixelBufferGetWidth(into) != w || CVPixelBufferGetHeight(into) != h) return false;
    if (CVPixelBufferLockBaseAddress(into, 0)) return false;
    vImage_Buffer from = {(void *)(uintptr_t)pixels, h, w, (size_t)w * 4}, light = plane(into, 0), colour = plane(into, 1);
    bool done = !vImageConvert_ARGB8888To420Yp8_CbCr8(&from, &light, &colour, &to_video, (uint8_t[]){3, 0, 1, 2}, QUIETLY);
    CVPixelBufferUnlockBaseAddress(into, 0);
    // Or the system would guess, and change them.
    CVBufferSetAttachment(into, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(into, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(into, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    return done;
}

// Whoever sends without saying which colours, or says others, gets those of our own pictures.
static bool says_601(CVPixelBufferRef b) {
    CFTypeRef matrix = CVBufferCopyAttachment(b, kCVImageBufferYCbCrMatrixKey, NULL);
    bool yes = matrix && CFEqual(matrix, kCVImageBufferYCbCrMatrix_ITU_R_601_4);
    if (matrix) CFRelease(matrix);
    return yes;
}

bool convert_out(CVPixelBufferRef from, uint8_t *pixels) {
    if (!prepared() || !is_video(from)) return false;
    size_t w = CVPixelBufferGetWidth(from), h = CVPixelBufferGetHeight(from);
    const vImage_YpCbCrToARGB *how = says_601(from) ? &from_601 : &from_709;
    if (CVPixelBufferLockBaseAddress(from, kCVPixelBufferLock_ReadOnly)) return false;
    vImage_Buffer light = plane(from, 0), colour = plane(from, 1), into = {pixels, h, w, w * 4};
    bool done = !vImageConvert_420Yp8_CbCr8ToARGB8888(&light, &colour, &into, how, (uint8_t[]){1, 2, 3, 0}, 255, QUIETLY);
    CVPixelBufferUnlockBaseAddress(from, kCVPixelBufferLock_ReadOnly);
    return done;
}
