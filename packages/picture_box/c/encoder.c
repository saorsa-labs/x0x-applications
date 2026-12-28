// Pictures to H.264, with the system's own encoder.
#include "engine.h"
#include <VideoToolbox/VideoToolbox.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef ENCODED_MOST
#define ENCODED_MOST 900000
#endif

enum { WAITING_MOST = 3, FPS_MOST = 60, KBIT_LEAST = 50, KBIT_MOST = 20000, KEY_EVERY_S = 10 };

bool engine_software, engine_hurried;

typedef struct {
    uint8_t *bytes;
    PictureBoxEncoded about;
} Made;

// The door is held for the whole of a call, the desk only for what the encoder's own threads touch too. Never call
// the system with the desk held. Whoever needs both takes the door first.
typedef struct {
    pthread_mutex_t door, desk;
    _Atomic uint32_t handle;
    uint32_t w, h, fps, kbit;
    uint64_t last_ms;
    bool begun;
    VTCompressionSessionRef session;
    Starts starts;

    // Of the session whose answers still count.
    uint32_t ticket;
    int inside, ready;
    // Bytes made, less what the rate has paid for since.
    uint64_t owed;
    Made made[WAITING_MOST];
    // The next picture has to be a keyframe; nothing gets out before there is one.
    bool want_key, broken;
} Encoder;

static Encoder encoders[SLOTS] = {[0 ... SLOTS - 1] = {.door = PTHREAD_MUTEX_INITIALIZER, .desk = PTHREAD_MUTEX_INITIALIZER}};

uint32_t engine_ticket(int slot) {
    static _Atomic uint32_t count;
    // Above 0, and still above 0 as an int32_t.
    uint32_t n = atomic_fetch_add(&count, 1) % (INT32_MAX / SLOTS - 1) + 1;
    return n * SLOTS + (uint32_t)slot;
}

bool engine_may_start(Starts *s) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    int64_t now = (int64_t)t.tv_sec * 1000000000 + t.tv_nsec, *oldest = &s->at[s->next];
    if (*oldest && now - *oldest < 1000000000 && !engine_hurried) return false;
    *oldest = now;
    s->next = (s->next + 1) % STARTS_A_SECOND;
    return true;
}

static uint8_t *add(uint8_t *to, const uint8_t *piece, size_t len) {
    memcpy(to, (uint8_t[]){0, 0, 0, 1}, 4);
    memcpy(to + 4, piece, len);
    return to + 4 + len;
}

// What the encoder made, with start codes instead of lengths. NULL when it cannot be used or is too large.
static uint8_t *for_the_wire(CMSampleBufferRef sample, PictureBoxEncoded *about) {
    CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription(sample);
    CMBlockBufferRef block = CMSampleBufferGetDataBuffer(sample), whole = NULL;
    const uint8_t *sps, *pps;
    size_t sps_len, pps_len, count, len;
    int length_bytes;
    char *data;
    if (!format || !block) return NULL;
    if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, 0, &sps, &sps_len, &count, &length_bytes) || count != 2 ||
        length_bytes != 4 || CMVideoFormatDescriptionGetH264ParameterSetAtIndex(format, 1, &pps, &pps_len, NULL, NULL))
        return NULL;
    if (CMBlockBufferCreateContiguous(NULL, block, NULL, NULL, 0, 0, 0, &whole)) return NULL;
    uint8_t *bytes = NULL, *to;
    if (CMBlockBufferGetDataPointer(whole, 0, NULL, &len, &data) || len > ENCODED_MOST) goto end;
    bytes = to = malloc(len + sps_len + pps_len + 8);
    if (!bytes) goto end;
    for (size_t at = 0; at + 4 < len;) {
        const uint8_t *from = (const uint8_t *)data + at;
        size_t piece = (size_t)from[0] << 24 | (size_t)from[1] << 16 | (size_t)from[2] << 8 | from[3];
        if (!piece || piece > len - at - 4) goto bad;
        at += 4 + piece;
        int kind = from[4] & 31;
        // Only the picture itself. Notes about it are nobody's business.
        if (kind != 1 && kind != 5) continue;
        if (kind == 5 && !about->key) {
            if (to != bytes) goto bad;
            about->key = 1;
            to = add(add(to, sps, sps_len), pps, pps_len);
        }
        to = add(to, from + 4, piece);
    }
    about->len = (uint64_t)(to - bytes);
    if (about->len && about->len <= ENCODED_MOST) goto end;
bad:
    free(bytes);
    bytes = NULL;
end:
    CFRelease(whole);
    return bytes;
}

// On a thread of the system. Exactly once for each picture that it took, unless the session was ended first.
static void encoded(void *user, void *frame, OSStatus status, VTEncodeInfoFlags flags, CMSampleBufferRef sample) {
    (void)frame;
    uint32_t ticket = (uint32_t)(uintptr_t)user;
    Encoder *e = &encoders[engine_slot(ticket)];
    Made made = {0};
    if (!status && !(flags & kVTEncodeInfo_FrameDropped) && sample) {
        CMTime at = CMSampleBufferGetPresentationTimeStamp(sample);
        made.about.at_ms = (uint64_t)at.value;
        made.bytes = for_the_wire(sample, &made.about);
    }
    pthread_mutex_lock(&e->desk);
    if (e->ticket == ticket) {
        e->inside--;
        e->owed += made.about.len;
        if (made.bytes && made.about.key) e->broken = false;
        // What builds on a picture that is not there is of no use to anybody.
        if (!made.bytes) e->broken = e->want_key = true;
        if (made.bytes && !e->broken && e->ready < WAITING_MOST) {
            e->made[e->ready++] = made;
            made.bytes = NULL;
        }
    }
    pthread_mutex_unlock(&e->desk);
    free(made.bytes);
}

// The session. All that end in _locked need the door.

static bool set_number(VTCompressionSessionRef s, CFStringRef key, int32_t value) {
    CFNumberRef n = CFNumberCreate(NULL, kCFNumberSInt32Type, &value);
    bool done = !VTSessionSetProperty(s, key, n);
    CFRelease(n);
    return done;
}

static uint32_t bytes_a_second_most(uint32_t kbit) { return kbit * 125 * 3 / 2; }

// The average, and never more than half as much again in any one second.
static bool set_rate(VTCompressionSessionRef s, uint32_t kbit) {
    int32_t bytes = (int32_t)bytes_a_second_most(kbit), second = 1;
    CFTypeRef both[2] = {CFNumberCreate(NULL, kCFNumberSInt32Type, &bytes), CFNumberCreate(NULL, kCFNumberSInt32Type, &second)};
    CFArrayRef limits = CFArrayCreate(NULL, both, 2, &kCFTypeArrayCallBacks);
    bool done = set_number(s, kVTCompressionPropertyKey_AverageBitRate, (int32_t)(kbit * 1000)) &&
                !VTSessionSetProperty(s, kVTCompressionPropertyKey_DataRateLimits, limits);
    CFRelease(limits);
    CFRelease(both[0]);
    CFRelease(both[1]);
    return done;
}

static bool prepare(VTCompressionSessionRef s, uint32_t fps, uint32_t kbit) {
    // Some encoders do not know these and work as well without.
    VTSessionSetProperty(s, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
    set_number(s, kVTCompressionPropertyKey_ExpectedFrameRate, (int32_t)fps);
    VTSessionSetProperty(s, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_709_2);
    VTSessionSetProperty(s, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_ITU_R_709_2);
    VTSessionSetProperty(s, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2);
    // These are what was agreed. The encoder without hardware only knows the older name; what it makes is constrained too.
    return (!VTSessionSetProperty(s, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_ConstrainedBaseline_AutoLevel) ||
            !VTSessionSetProperty(s, kVTCompressionPropertyKey_ProfileLevel, kVTProfileLevel_H264_Baseline_AutoLevel)) &&
           !VTSessionSetProperty(s, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse) &&
           set_number(s, kVTCompressionPropertyKey_MaxKeyFrameInterval, INT32_MAX) &&
           set_number(s, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, KEY_EVERY_S) &&
           set_rate(s, kbit) && !VTCompressionSessionPrepareToEncodeFrames(s);
}

static VTCompressionSessionRef start(uint32_t w, uint32_t h, uint32_t fps, uint32_t kbit, uint32_t ticket) {
    CFDictionaryRef source = engine_video_form();
    CFDictionaryRef kind = engine_one(kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder, engine_software ? kCFBooleanFalse : kCFBooleanTrue);
    VTCompressionSessionRef s = NULL;
    OSStatus status = VTCompressionSessionCreate(NULL, (int32_t)w, (int32_t)h, kCMVideoCodecType_H264, kind, source, NULL, encoded,
                                                 (void *)(uintptr_t)ticket, &s);
    CFRelease(kind);
    CFRelease(source);
    if (status || !s) return NULL;
    if (prepare(s, fps, kbit)) return s;
    VTCompressionSessionInvalidate(s);
    CFRelease(s);
    return NULL;
}

// What is still inside is lost; its answers find another ticket.
static void stop_locked(Encoder *e) {
    pthread_mutex_lock(&e->desk);
    e->ticket = 0;
    e->inside = 0;
    e->broken = e->want_key = true;
    pthread_mutex_unlock(&e->desk);
    if (!e->session) return;
    VTCompressionSessionInvalidate(e->session);
    CFRelease(e->session);
    e->session = NULL;
}

static bool start_locked(Encoder *e) {
    if (e->session) return true;
    if (!engine_may_start(&e->starts)) return false;
    uint32_t ticket = engine_ticket((int)(e - encoders));
    pthread_mutex_lock(&e->desk);
    e->ticket = ticket;
    pthread_mutex_unlock(&e->desk);
    e->session = start(e->w, e->h, e->fps, e->kbit, ticket);
    return e->session;
}

static void forget_made_locked(Encoder *e) {
    pthread_mutex_lock(&e->desk);
    for (int i = 0; i < e->ready; i++) free(e->made[i].bytes);
    e->ready = 0;
    pthread_mutex_unlock(&e->desk);
}

// NULL when the handle is not open. Else the door is held.
static Encoder *enter(int32_t handle) {
    if (handle <= 0) return NULL;
    Encoder *e = &encoders[engine_slot((uint32_t)handle)];
    pthread_mutex_lock(&e->door);
    if (atomic_load(&e->handle) == (uint32_t)handle) return e;
    pthread_mutex_unlock(&e->door);
    return NULL;
}

static bool good_rate(uint32_t kbit) { return kbit >= KBIT_LEAST && kbit <= KBIT_MOST; }

static uint32_t works;

static void try_it(void) {
    VTCompressionSessionRef s = start(640, 360, 30, 1000, 0);
    if (!s) return;
    works = 1;
    VTCompressionSessionInvalidate(s);
    CFRelease(s);
}

uint32_t picture_box_can(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, try_it);
    return works;
}

int32_t picture_box_open_encoder(uint32_t w, uint32_t h, uint32_t fps, uint32_t kbit) {
    if (w < LEAST_SIDE || h < LEAST_SIDE || w > MOST_WIDE || h > MOST_HIGH || w % 2 || h % 2) return PICTURE_BOX_WRONG_SIZE;
    if (!fps || fps > FPS_MOST || !good_rate(kbit)) return PICTURE_BOX_WRONG_RATE;
    for (int i = 0; i < SLOTS; i++) {
        Encoder *e = &encoders[i];
        if (atomic_load(&e->handle)) continue;
        pthread_mutex_lock(&e->door);
        if (atomic_load(&e->handle)) {
            pthread_mutex_unlock(&e->door);
            continue;
        }
        e->w = w, e->h = h, e->fps = fps, e->kbit = kbit;
        e->begun = false;
        e->owed = 0;
        e->starts = (Starts){0};
        uint32_t handle = start_locked(e) ? engine_ticket(i) : 0;
        if (handle) atomic_store(&e->handle, handle);
        else stop_locked(e);
        pthread_mutex_unlock(&e->door);
        return handle ? (int32_t)handle : PICTURE_BOX_REFUSED;
    }
    return PICTURE_BOX_TOO_MANY;
}

void picture_box_close_encoder(int32_t handle) {
    Encoder *e = enter(handle);
    if (!e) return;
    stop_locked(e);
    forget_made_locked(e);
    atomic_store(&e->handle, 0);
    pthread_mutex_unlock(&e->door);
}

uint32_t picture_box_set_rate(int32_t handle, uint32_t kbit) {
    Encoder *e = good_rate(kbit) ? enter(handle) : NULL;
    if (!e) return 0;
    bool done = !e->session || set_rate(e->session, kbit);
    if (done) e->kbit = kbit;
    pthread_mutex_unlock(&e->door);
    return done;
}

// What the rate has paid for since the last picture that was taken.
static uint64_t paid(const Encoder *e, uint64_t at_ms) {
    uint64_t ms = e->begun ? at_ms - e->last_ms : 0;
    return ms < 60000 ? bytes_a_second_most(e->kbit) * ms / 1000 : UINT64_MAX;
}

// A place for one more, and a session to put it in. A key that was asked for is remembered until there is one, whatever
// was wrong with the picture that it came with.
static bool ready_locked(Encoder *e, bool fits, uint64_t at_ms, bool key) {
    bool later = at_ms <= INT64_MAX && (!e->begun || at_ms > e->last_ms);
    pthread_mutex_lock(&e->desk);
    e->want_key |= key;
    // The encoder does not get below a certain size, however low the rate. Then there are fewer pictures.
    uint64_t second = bytes_a_second_most(e->kbit);
    bool room = later && e->inside + e->ready < WAITING_MOST && (e->want_key || e->owed < second || e->owed - second < paid(e, at_ms));
    pthread_mutex_unlock(&e->desk);
    return fits && room && start_locked(e);
}

static bool encode_locked(Encoder *e, CVPixelBufferRef picture, uint64_t at_ms) {
    uint64_t less = paid(e, at_ms);
    pthread_mutex_lock(&e->desk);
    bool key = e->want_key;
    e->want_key = false;
    e->inside++;
    e->owed -= less < e->owed ? less : e->owed;
    pthread_mutex_unlock(&e->desk);
    // From here on this time is paid for, even if the system says no.
    e->begun = true;
    e->last_ms = at_ms;
    CFDictionaryRef wish = engine_one(kVTEncodeFrameOptionKey_ForceKeyFrame, key ? kCFBooleanTrue : kCFBooleanFalse);
    OSStatus status = VTCompressionSessionEncodeFrame(e->session, picture, CMTimeMake((int64_t)at_ms, 1000), kCMTimeInvalid, wish, NULL, NULL);
    CFRelease(wish);
    // The next picture starts it anew.
    if (status) stop_locked(e);
    return !status;
}

bool engine_encode(int32_t handle, CVPixelBufferRef picture, uint64_t at_ms, bool key) {
    Encoder *e = enter(handle);
    if (!e) return false;
    bool fits = CVPixelBufferGetWidth(picture) == e->w && CVPixelBufferGetHeight(picture) == e->h;
    bool done = ready_locked(e, fits, at_ms, key) && encode_locked(e, picture, at_ms);
    pthread_mutex_unlock(&e->door);
    return done;
}

uint32_t picture_box_encode(int32_t handle, const uint8_t *pixels, size_t len, uint64_t at_ms, uint32_t key) {
    Encoder *e = enter(handle);
    if (!e) return 0;
    CVPixelBufferRef picture = NULL;
    bool done = false;
    if (ready_locked(e, len == (size_t)e->w * e->h * 4, at_ms, key)) {
        CVPixelBufferPoolRef pool = VTCompressionSessionGetPixelBufferPool(e->session);
        done = pool && !CVPixelBufferPoolCreatePixelBuffer(NULL, pool, &picture) && convert_in(pixels, e->w, e->h, picture) &&
               encode_locked(e, picture, at_ms);
    }
    if (picture) CVPixelBufferRelease(picture);
    pthread_mutex_unlock(&e->door);
    return done;
}

uint32_t picture_box_next_encoded(int32_t handle, PictureBoxEncoded *about) {
    Encoder *e = enter(handle);
    if (!e) return 0;
    pthread_mutex_lock(&e->desk);
    bool any = e->ready;
    if (any) *about = e->made[0].about;
    pthread_mutex_unlock(&e->desk);
    pthread_mutex_unlock(&e->door);
    return any;
}

uint32_t picture_box_take_encoded(int32_t handle, uint8_t *bytes, size_t room) {
    Encoder *e = enter(handle);
    if (!e) return 0;
    Made made = {0};
    pthread_mutex_lock(&e->desk);
    if (e->ready && e->made[0].about.len <= room) {
        made = e->made[0];
        memmove(e->made, e->made + 1, (size_t)--e->ready * sizeof *e->made);
    }
    pthread_mutex_unlock(&e->desk);
    pthread_mutex_unlock(&e->door);
    if (!made.bytes) return 0;
    memcpy(bytes, made.bytes, made.about.len);
    free(made.bytes);
    return 1;
}
