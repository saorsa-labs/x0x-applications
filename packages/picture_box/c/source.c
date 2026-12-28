// The switch of the camera and that of the screen, and for each the guard that closes it when nothing else does. The devices
// themselves are in camera_mac.m and screen_mac.m.
#include "source.h"
#include <dispatch/dispatch.h>
#include <string.h>
#include <time.h>

#ifndef STILL_MS
#define STILL_MS 8000
#endif

// A picture that does not change is sent again after REST_MS, so that it gets sharper and nobody takes it for a broken one.
enum { PATIENCE_MS = 2000, LOOK_MS = 100, REST_MS = 900 };

const char SOURCE_UNDECIDED[] = "Nobody has decided yet.";
static const char NO_GUARD[] = "The guard of it could not be started.";

// The door is for starting and stopping, the desk for what the pictures touch. Whoever needs both takes the door first.
struct Source {
    // What it is, and never changes.
    const Device *real;
    const char *nobody_looked, *no_pictures, *not_fit, *away, *awake_for;
    uint32_t kbit, fps;
    // Pictures that come sooner after each other are left out.
    int64_t least_ms;
    // It gives nothing while nothing changes, and that is no trouble.
    bool rests;

    pthread_once_t once;
    dispatch_semaphore_t work;
    pthread_mutex_t door, desk;

    // What somebody wants, or 0. It is set by opening and cleared by closing. Nothing starts without it, and only
    // pictures that were taken for it are let in.
    _Atomic uint32_t wish, count;
    _Atomic int64_t asked, seen;
    _Atomic bool want_key;
    _Atomic(const char *) why, broken;

    // Of the door. The device was asked whether it may start for this wish, and whether it did.
    uint32_t touched;
    bool runs;
    // What keeps the screen from going dark.
    uint32_t awake;

    // Of the desk. All of it is of one wish.
    uint32_t of;
    int32_t encoder;
    size_t w, h;
    int64_t last;
    CVPixelBufferRef newest;
    // The newest has not been sent.
    bool waits;

    // The wish that a pretended one runs for.
    _Atomic uint32_t pretended;
};

#define NEW .once = PTHREAD_ONCE_INIT, .door = PTHREAD_MUTEX_INITIALIZER, .desk = PTHREAD_MUTEX_INITIALIZER, .why = ""

// Of 60 pictures a second every other one is taken, and of 30 all.
Source source_camera = {.real = &source_camera_device,
                        .nobody_looked = "Nothing asked for pictures for 2 seconds, so the camera was closed.",
                        .no_pictures = "The camera stopped answering, so it was closed.",
                        .not_fit = "The pictures of this camera cannot be sent.",
                        .away = "The screen is locked or off, so the camera is closed.",
                        .awake_for = "The camera is on in a call",
                        .kbit = 1500, .fps = 30, .least_ms = 28, NEW};
// Few pictures, and sharp ones, because there is something to read in them.
Source source_screen = {.real = &source_screen_device,
                        .nobody_looked = "Nothing asked for pictures for 2 seconds, so nothing is shared any more.",
                        .no_pictures = "Your screen gave no pictures, so nothing is shared.",
                        .not_fit = "Pictures of this size cannot be sent.",
                        .away = "The screen is locked or off, so nothing is shared any more.",
                        .awake_for = "A window or the screen is shared in a call",
                        .kbit = 3000, .fps = 15, .least_ms = 60, .rests = true, NEW};

// Goes on while the computer sleeps, so that nothing outlives a sleep.
static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// Pictures.

// The encoder is made for the first picture, because only that says how large they are.
static bool encoder_for(Source *s, CVPixelBufferRef picture) {
    size_t w = CVPixelBufferGetWidth(picture), h = CVPixelBufferGetHeight(picture);
    if (s->encoder > 0 && w == s->w && h == s->h) return true;
    picture_box_close_encoder(s->encoder);
    s->encoder = picture_box_open_encoder((uint32_t)w, (uint32_t)h, s->fps, s->kbit);
    s->w = w, s->h = h;
    return s->encoder > 0;
}

// Needs the desk.
static void send_newest(Source *s, int64_t now) {
    if (!encoder_for(s, s->newest)) {
        atomic_store(&s->broken, s->not_fit);
        // Nobody else sees it, so neither does this person.
        CVPixelBufferRelease(s->newest);
        s->newest = NULL;
        return;
    }
    s->last = now;
    // The rate may allow no more for now, or too many wait already.
    s->waits = !engine_encode(s->encoder, s->newest, (uint64_t)now, atomic_exchange(&s->want_key, false));
}

void source_frame(Source *s, uint32_t ticket, CVPixelBufferRef picture) {
    pthread_mutex_lock(&s->desk);
    // Looked at behind the desk, so that nothing comes in after stop_locked has cleared it.
    if (ticket && atomic_load(&s->wish) == ticket) {
        int64_t now = now_ms();
        // One that rests has shown that it works, and may give nothing for a long time now.
        atomic_store(&s->seen, s->rests ? INT64_MAX : now);
        bool soon = now - s->last < s->least_ms;
        // One that rests may give no other after this, so `again` has to have it.
        if (!soon || s->rests) {
            s->of = ticket;
            if (s->newest) CVPixelBufferRelease(s->newest);
            s->newest = CVPixelBufferRetain(picture);
            s->waits = soon;
        }
        if (!soon) send_newest(s, now);
    }
    pthread_mutex_unlock(&s->desk);
}

// Sends the newest once more, for one that rests.
static void again(Source *s) {
    pthread_mutex_lock(&s->desk);
    int64_t now = now_ms(), since = now - s->last;
    if (s->newest && since >= s->least_ms && (s->waits || atomic_load(&s->want_key) || since >= REST_MS)) send_newest(s, now);
    pthread_mutex_unlock(&s->desk);
}

// The device. A pretended one is always allowed and never fails, and its pictures come from picture_box_source_pretend.

static bool pretends(uint32_t wish) { return wish % 2; }

static const char *allowed(Source *s, uint32_t wish) {
    if (pretends(wish)) return NULL;
    // Also while somebody is asked, or a yes after the lock would open it without another click.
    if (source_away()) return s->away;
    source_listen_for_sleep();
    return s->real->allowed(wish);
}

static const char *start(Source *s, uint32_t wish) {
    if (pretends(wish)) {
        atomic_store(&s->pretended, wish);
        return NULL;
    }
    const char *why = s->real->start(wish);
    if (!why) s->awake = source_stay_awake(s->awake_for);
    return why;
}

static void stop(Source *s, uint32_t wish) {
    if (pretends(wish)) {
        atomic_store(&s->pretended, 0);
        return;
    }
    s->real->stop();
    source_sleep_again(s->awake);
    s->awake = 0;
}

static const char *check(Source *s, uint32_t wish) {
    if (pretends(wish)) return NULL;
    return source_away() ? s->away : s->real->check();
}

// Starting and stopping. All that end in _locked need the door.

// Whatever it was started or asked for is not wished any more.
static void stop_locked(Source *s) {
    if (!s->touched) return;
    stop(s, s->touched);
    // Nothing that was seen is kept, neither made nor half made.
    pthread_mutex_lock(&s->desk);
    picture_box_close_encoder(s->encoder);
    s->encoder = 0;
    s->of = 0;
    s->last = 0;
    s->waits = false;
    if (s->newest) CVPixelBufferRelease(s->newest);
    s->newest = NULL;
    pthread_mutex_unlock(&s->desk);
    s->touched = 0;
    s->runs = false;
}

static void end_locked(Source *s, uint32_t wish, const char *why) {
    // Before the wish ends, so that whoever sees it closed can read why.
    if (atomic_load(&s->wish) == wish) atomic_store(&s->why, why);
    atomic_compare_exchange_strong(&s->wish, &(uint32_t){wish}, 0);
    stop_locked(s);
}

static const char *start_locked(Source *s, uint32_t wish) {
    // It may have been closed since.
    if (atomic_load(&s->wish) != wish) return NULL;
    s->runs = true;
    atomic_store(&s->broken, NULL);
    atomic_store(&s->want_key, true);
    atomic_store(&s->seen, 0);
    const char *why = start(s, wish);
    // The time for the first picture begins when it runs. One that rests may have given its only one already.
    atomic_compare_exchange_strong(&s->seen, &(int64_t){0}, now_ms());
    return why;
}

static const char *look_locked(Source *s, uint32_t wish) {
    if (now_ms() - atomic_load(&s->asked) > PATIENCE_MS) return s->nobody_looked;
    if (s->runs) {
        const char *broken = atomic_load(&s->broken);
        if (broken) return broken;
        if (now_ms() - atomic_load(&s->seen) > STILL_MS) return s->no_pictures;
        if (s->rests) again(s);
        return check(s, wish);
    }
    s->touched = wish;
    const char *why = allowed(s, wish);
    if (why == SOURCE_UNDECIDED) return NULL;
    return why ? why : start_locked(s, wish);
}

// It has a thread of its own, so it works when nothing in Blood does, and nobody who opens the source has to wait for it.
static void *guard(void *source) {
    Source *s = source;
    for (bool busy = false;;) {
        dispatch_semaphore_wait(s->work, busy ? dispatch_time(DISPATCH_TIME_NOW, LOOK_MS * (int64_t)NSEC_PER_MSEC) : DISPATCH_TIME_FOREVER);
        pthread_mutex_lock(&s->door);
        uint32_t wish = atomic_load(&s->wish);
        if (s->touched != wish) stop_locked(s);
        const char *why = wish ? look_locked(s, wish) : NULL;
        if (why) end_locked(s, wish, why);
        busy = atomic_load(&s->wish);
        pthread_mutex_unlock(&s->door);
    }
    return NULL;
}

static void start_guard(Source *s) {
    pthread_t thread;
    dispatch_semaphore_t work = dispatch_semaphore_create(0);
    s->work = work;
    if (work && !pthread_create(&thread, NULL, guard, s)) pthread_detach(thread);
    else s->work = NULL;
}

static void start_camera_guard(void) { start_guard(&source_camera); }
static void start_screen_guard(void) { start_guard(&source_screen); }

// What Blood calls.

static Source *the(uint32_t source) { return source == PICTURE_BOX_CAMERA ? &source_camera : &source_screen; }

// Whether what is there is of the wish that stands. An earlier one may only just be ending. Needs the desk.
static bool ours(Source *s) { return s->of && s->of == atomic_load(&s->wish); }

uint32_t picture_box_source_here(uint32_t source) { return the(source)->real->here(); }

uint32_t picture_box_screen_whole(void) {
    uint32_t wish = atomic_load(&source_screen.wish);
    return wish && !pretends(wish) && source_screen_whole();
}

void picture_box_source_open(uint32_t source, uint32_t pretend) {
    Source *s = the(source);
    pthread_once(&s->once, s == &source_camera ? start_camera_guard : start_screen_guard);
    atomic_store(&s->why, s->work ? "" : NO_GUARD);
    if (!s->work) return;
    atomic_store(&s->asked, now_ms());
    // Never 0, and odd for a pretended one.
    atomic_store(&s->wish, (atomic_fetch_add(&s->count, 1) % (UINT32_MAX / 2 - 1) + 1) * 2 + !!pretend);
    dispatch_semaphore_signal(s->work);
}

void source_shut(Source *s, const char *why) {
    pthread_mutex_lock(&s->door);
    uint32_t wish = atomic_load(&s->wish);
    if (wish) end_locked(s, wish, why);
    stop_locked(s);
    pthread_mutex_unlock(&s->door);
}

void picture_box_source_end(uint32_t source) {
    Source *s = the(source);
    // The guard finds what it started for a wish that is gone, and stops it.
    if (atomic_exchange(&s->wish, 0)) dispatch_semaphore_signal(s->work);
}

void picture_box_source_close(uint32_t source) {
    Source *s = the(source);
    // At once, also while the device is only starting and the door is taken.
    atomic_store(&s->wish, 0);
    pthread_mutex_lock(&s->door);
    stop_locked(s);
    pthread_mutex_unlock(&s->door);
}

int32_t picture_box_source_next(uint32_t source, PictureBoxEncoded *about, uint32_t key) {
    Source *s = the(source);
    uint32_t wish = atomic_load(&s->wish);
    if (!wish) return -1;
    // In this order, and not over that of an opening that comes in between.
    int64_t before = atomic_load(&s->asked), now = now_ms();
    atomic_compare_exchange_strong(&s->asked, &before, now);
    // After a sleep this may be here before the guard is.
    if (now - before > PATIENCE_MS) {
        pthread_mutex_lock(&s->door);
        if (atomic_load(&s->wish) == wish) end_locked(s, wish, s->nobody_looked);
        pthread_mutex_unlock(&s->door);
        return -1;
    }
    if (key) atomic_store(&s->want_key, true);
    pthread_mutex_lock(&s->desk);
    uint32_t any = ours(s) ? picture_box_next_encoded(s->encoder, about) : 0;
    pthread_mutex_unlock(&s->desk);
    return (int32_t)any;
}

uint32_t picture_box_source_take(uint32_t source, uint8_t *bytes, size_t room) {
    Source *s = the(source);
    pthread_mutex_lock(&s->desk);
    uint32_t done = ours(s) ? picture_box_take_encoded(s->encoder, bytes, room) : 0;
    pthread_mutex_unlock(&s->desk);
    return done;
}

uint32_t picture_box_camera_mirror(PictureBoxSize *size) {
    pthread_mutex_lock(&source_camera.desk);
    CVPixelBufferRef picture = ours(&source_camera) ? source_camera.newest : NULL;
    if (picture) *size = (PictureBoxSize){(uint32_t)CVPixelBufferGetWidth(picture), (uint32_t)CVPixelBufferGetHeight(picture)};
    pthread_mutex_unlock(&source_camera.desk);
    return !!picture;
}

uint32_t picture_box_camera_take_mirror(uint8_t *pixels, size_t len) {
    pthread_mutex_lock(&source_camera.desk);
    CVPixelBufferRef picture = source_camera.newest;
    bool fits = picture && ours(&source_camera) && len == CVPixelBufferGetWidth(picture) * CVPixelBufferGetHeight(picture) * 4;
    if (fits) source_camera.newest = NULL;
    pthread_mutex_unlock(&source_camera.desk);
    if (!fits) return 0;
    size_t w = CVPixelBufferGetWidth(picture), h = CVPixelBufferGetHeight(picture);
    bool done = convert_out(picture, pixels);
    CVPixelBufferRelease(picture);
    // Left is left, as in a mirror. The others get it as it is.
    for (size_t y = 0; done && y < h; y++) {
        uint8_t *row = pixels + y * w * 4;
        for (size_t a = 0, b = w - 1; a < b; a++, b--) {
            uint32_t left, right;
            memcpy(&left, row + a * 4, 4);
            memcpy(&right, row + b * 4, 4);
            memcpy(row + a * 4, &right, 4);
            memcpy(row + b * 4, &left, 4);
        }
    }
    return done;
}

size_t picture_box_source_why(uint32_t source, uint8_t *text, size_t room) {
    const char *why = atomic_load(&the(source)->why);
    size_t len = strlen(why);
    if (len > room) return 0;
    memcpy(text, why, len);
    return len;
}

uint32_t picture_box_source_pretend(uint32_t source, uint32_t w, uint32_t h, const uint8_t *pixels, size_t len) {
    uint32_t ticket = atomic_load(&the(source)->pretended);
    if (!ticket || !w || !h || len / 4 / w != h || len != (size_t)w * h * 4) return 0;
    CFDictionaryRef form = engine_video_form();
    CVPixelBufferRef picture = NULL;
    bool done = !CVPixelBufferCreate(NULL, w, h, kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange, form, &picture) && convert_in(pixels, w, h, picture);
    CFRelease(form);
    if (done) source_frame(the(source), ticket, picture);
    if (picture) CVPixelBufferRelease(picture);
    return done;
}
