// H.264 from strangers to pictures, with the system's own decoder. parse.c has looked at all that comes here.
#include "engine.h"
#include <VideoToolbox/VideoToolbox.h>
#include <sys/sysctl.h>

// The door and the desk are as in encoder.c. Here a call waits for the decoder, so nothing ever queues.
typedef struct {
    pthread_mutex_t door, desk;
    _Atomic uint32_t handle;
    VTDecompressionSessionRef session;
    CMVideoFormatDescriptionRef format;
    Starts starts;
    Sps sps;
    // Whether what comes next can be built on what came last.
    bool going;
    uint32_t frame_num;
    CVPixelBufferRef newest;

    // Of the picture that is inside now, or 0.
    uint32_t ticket;
    OSStatus status;
    CVPixelBufferRef arrived;
} Decoder;

static Decoder decoders[SLOTS] = {[0 ... SLOTS - 1] = {.door = PTHREAD_MUTEX_INITIALIZER, .desk = PTHREAD_MUTEX_INITIALIZER}};

static void decoded(void *user, void *frame, OSStatus status, VTDecodeInfoFlags flags, CVImageBufferRef image, CMTime at, CMTime length) {
    (void)user, (void)at, (void)length;
    uint32_t ticket = (uint32_t)(uintptr_t)frame;
    Decoder *d = &decoders[engine_slot(ticket)];
    // Nothing can be built on a picture that the decoder left out.
    if (!status && flags & kVTDecodeInfo_FrameDropped) status = kVTVideoDecoderBadDataErr;
    pthread_mutex_lock(&d->desk);
    if (ticket && d->ticket == ticket) {
        if (status) d->status = status;
        if (!status && image && !d->arrived) d->arrived = CVPixelBufferRetain(image);
    }
    pthread_mutex_unlock(&d->desk);
}

static void stop_locked(Decoder *d) {
    d->going = false;
    if (d->session) {
        VTDecompressionSessionInvalidate(d->session);
        CFRelease(d->session);
    }
    if (d->format) CFRelease(d->format);
    d->session = NULL;
    d->format = NULL;
}

// All programs of a virtual Mac share one decoder, and what is damaged in one makes it refuse what is good in the others.
static bool virtual_mac(void) {
    int yes = 0;
    size_t len = sizeof yes;
    return !sysctlbyname("kern.hv_vmm_present", &yes, &len, NULL, 0) && yes;
}

static VTDecompressionSessionRef start(CMVideoFormatDescriptionRef format) {
    CFDictionaryRef out = engine_video_form();
    bool software = engine_software || virtual_mac();
    CFDictionaryRef kind = engine_one(kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder, software ? kCFBooleanFalse : kCFBooleanTrue);
    VTDecompressionOutputCallbackRecord to = {decoded, NULL};
    VTDecompressionSessionRef s = NULL;
    OSStatus status = VTDecompressionSessionCreate(NULL, format, kind, out, &to, &s);
    CFRelease(kind);
    CFRelease(out);
    if (status) return NULL;
    VTSessionSetProperty(s, kVTDecompressionPropertyKey_RealTime, kCFBooleanTrue);
    return s;
}

// A session that knows this keyframe: the one there is, or a new one if there were not too many lately.
static bool follow_locked(Decoder *d, const Message *m) {
    const uint8_t *at[1 + PPS_MOST];
    size_t len[1 + PPS_MOST];
    for (int i = 0; i < m->parameters; i++) at[i] = m->parameter[i].at, len[i] = m->parameter[i].len;
    CMVideoFormatDescriptionRef format = NULL;
    if (CMVideoFormatDescriptionCreateFromH264ParameterSets(NULL, (size_t)m->parameters, at, len, 4, &format)) return false;
    if (d->session && CMFormatDescriptionEqual(format, d->format)) {
        CFRelease(format);
        return true;
    }
    if (!engine_may_start(&d->starts)) {
        CFRelease(format);
        return false;
    }
    stop_locked(d);
    d->format = format;
    d->session = start(format);
    d->sps = m->sps;
    return d->session;
}

static CMSampleBufferRef wrap(const Message *m, CMVideoFormatDescriptionRef format) {
    size_t len = 0, at = 0;
    for (int i = 0; i < m->slices; i++) len += 4 + m->slice[i].len;
    CMBlockBufferRef block = NULL;
    CMSampleBufferRef sample = NULL;
    OSStatus status = CMBlockBufferCreateWithMemoryBlock(NULL, NULL, len, NULL, NULL, 0, len, kCMBlockBufferAssureMemoryNowFlag, &block);
    for (int i = 0; !status && i < m->slices; i++) {
        size_t n = m->slice[i].len;
        uint8_t head[4] = {(uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n};
        status = CMBlockBufferReplaceDataBytes(head, block, at, 4);
        if (!status) status = CMBlockBufferReplaceDataBytes(m->slice[i].at, block, at + 4, n);
        at += 4 + n;
    }
    if (!status) CMSampleBufferCreateReady(NULL, block, format, 1, 0, NULL, 1, &len, &sample);
    if (block) CFRelease(block);
    return sample;
}

// What the decoder made of it, or NULL. False when it could not.
static bool run_locked(Decoder *d, const Message *m, CVPixelBufferRef *picture) {
    CMSampleBufferRef sample = wrap(m, d->format);
    if (!sample) return false;
    uint32_t ticket = engine_ticket((int)(d - decoders));
    pthread_mutex_lock(&d->desk);
    d->ticket = ticket;
    d->status = noErr;
    pthread_mutex_unlock(&d->desk);
    // Without flags it does not return before the callback was there.
    OSStatus status = VTDecompressionSessionDecodeFrame(d->session, sample, 0, (void *)(uintptr_t)ticket, NULL);
    pthread_mutex_lock(&d->desk);
    d->ticket = 0;
    if (!status) status = d->status;
    *picture = d->arrived;
    d->arrived = NULL;
    pthread_mutex_unlock(&d->desk);
    CFRelease(sample);
    return !status;
}

static int32_t decode_locked(Decoder *d, const uint8_t *bytes, size_t len) {
    Message m;
    if (!parse_message(bytes, len, &d->sps, &m)) {
        // It may have been a picture that others build on.
        d->going = false;
        return PICTURE_BOX_BAD;
    }
    if (!m.slices) return PICTURE_BOX_WAITS;
    if (m.key) d->going = m.parameters && follow_locked(d, &m);
    // Each picture that others build on counts one further, so a gap means that one was lost.
    else if (d->going) d->going = m.frame_num == (d->frame_num + 1) % ((uint32_t)1 << d->sps.frame_num_bits);
    if (!d->going) return PICTURE_BOX_NEEDS_KEY;

    CVPixelBufferRef picture = NULL;
    bool done = run_locked(d, &m, &picture);
    // The size is that of the picture itself, and has to be the one that was promised.
    if (picture && (CVPixelBufferGetWidth(picture) != d->sps.w || CVPixelBufferGetHeight(picture) != d->sps.h)) done = false;
    if (!done) {
        if (picture) CVPixelBufferRelease(picture);
        stop_locked(d);
        return PICTURE_BOX_NEEDS_KEY;
    }
    if (m.referenced) d->frame_num = m.frame_num;
    if (!picture) return PICTURE_BOX_WAITS;
    if (d->newest) CVPixelBufferRelease(d->newest);
    d->newest = picture;
    return PICTURE_BOX_PICTURE;
}

static Decoder *enter(int32_t handle) {
    if (handle <= 0) return NULL;
    Decoder *d = &decoders[engine_slot((uint32_t)handle)];
    pthread_mutex_lock(&d->door);
    if (atomic_load(&d->handle) == (uint32_t)handle) return d;
    pthread_mutex_unlock(&d->door);
    return NULL;
}

// The session comes with the first keyframe, because only that says what to expect.
int32_t picture_box_open_decoder(void) {
    for (int i = 0; i < SLOTS; i++) {
        Decoder *d = &decoders[i];
        if (atomic_load(&d->handle)) continue;
        pthread_mutex_lock(&d->door);
        uint32_t handle = atomic_load(&d->handle) ? 0 : engine_ticket(i);
        if (handle) {
            d->starts = (Starts){0};
            d->sps = (Sps){0};
            atomic_store(&d->handle, handle);
        }
        pthread_mutex_unlock(&d->door);
        if (handle) return (int32_t)handle;
    }
    return PICTURE_BOX_TOO_MANY;
}

int32_t picture_box_decode(int32_t handle, const uint8_t *bytes, size_t len) {
    Decoder *d = enter(handle);
    if (!d) return PICTURE_BOX_BAD;
    int32_t what = decode_locked(d, bytes, len);
    pthread_mutex_unlock(&d->door);
    return what;
}

uint32_t picture_box_next_picture(int32_t handle, PictureBoxSize *size) {
    Decoder *d = enter(handle);
    if (!d) return 0;
    bool any = d->newest;
    if (any) *size = (PictureBoxSize){(uint32_t)CVPixelBufferGetWidth(d->newest), (uint32_t)CVPixelBufferGetHeight(d->newest)};
    pthread_mutex_unlock(&d->door);
    return any;
}

uint32_t picture_box_take_picture(int32_t handle, uint8_t *pixels, size_t len) {
    Decoder *d = enter(handle);
    if (!d) return 0;
    CVPixelBufferRef picture = d->newest;
    bool done = false;
    if (picture && len == CVPixelBufferGetWidth(picture) * CVPixelBufferGetHeight(picture) * 4) {
        d->newest = NULL;
        done = convert_out(picture, pixels);
        CVPixelBufferRelease(picture);
    }
    pthread_mutex_unlock(&d->door);
    return done;
}

void picture_box_close_decoder(int32_t handle) {
    Decoder *d = enter(handle);
    if (!d) return;
    stop_locked(d);
    if (d->newest) CVPixelBufferRelease(d->newest);
    d->newest = NULL;
    atomic_store(&d->handle, 0);
    pthread_mutex_unlock(&d->door);
}
