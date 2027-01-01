// Linux microphone and speaker via PipeWire (pipewire-pulse) / PulseAudio.
// Uses runtime dlopen so builds succeed without libpulse-dev; works on Ubuntu 22.04 (PulseAudio)
// and Ubuntu 24.04 (PipeWire via pipewire-pulse) without root privileges.
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "engine.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if defined(__has_include)
#if __has_include(<pulse/pulseaudio.h>)
#include <pulse/pulseaudio.h>
#define VB_HAVE_PULSE_HEADERS 1
#endif
#endif

enum {
    PA_STREAM_PLAYBACK_VAL = 1,
    PA_STREAM_RECORD_VAL = 2,
    PA_SAMPLE_FLOAT32LE_VAL = 5,
    STILL_FOR = 30,
    STARTS_MOST = 3,
};

typedef struct pa_simple pa_simple;

typedef struct {
    int format;
    uint32_t rate;
    uint8_t channels;
} VbPaSampleSpec;

typedef struct {
    uint32_t maxlength;
    uint32_t tlength;
    uint32_t prebuf;
    uint32_t minreq;
    uint32_t fragsize;
} VbPaBufferAttr;

static const char MICROPHONE_GONE[] = "The chosen microphone is not there. The system's own is used now.";
static const char SPEAKER_GONE[] = "The chosen speaker is not there. The system's own is used now.";
static const char CHOICE_REFUSED[] = "What you chose could not be used. The system's own is used now.";
static const char NO_AUDIO[] = "No audio server is available (PipeWire or PulseAudio).";
static const char NO_MICROPHONE[] = "There is no microphone.";
static const char NO_SPEAKER[] = "There is no speaker.";
static const char NOT_STARTED[] = "The microphone and the speaker could not be started.";
static const char NO_ANSWER[] = "The microphone stopped answering, so it was closed.";

static struct {
    bool tried;
    bool ready;
    void *simple_handle;
    pa_simple *(*simple_new)(const char *server, const char *name, int dir, const char *dev, const char *stream_name,
                             const VbPaSampleSpec *ss, const void *map, const VbPaBufferAttr *attr, int *error);
    void (*simple_free)(pa_simple *s);
    int (*simple_read)(pa_simple *s, void *data, size_t bytes, int *error);
    int (*simple_write)(pa_simple *s, const void *data, size_t bytes, int *error);
#if defined(VB_HAVE_PULSE_HEADERS)
    void *pulse_handle;
    pa_mainloop *(*mainloop_new)(void);
    void (*mainloop_free)(pa_mainloop *m);
    pa_mainloop_api *(*mainloop_get_api)(pa_mainloop *m);
    int (*mainloop_iterate)(pa_mainloop *m, int block, int *retval);
    pa_context *(*context_new)(pa_mainloop_api *api, const char *name);
    void (*context_unref)(pa_context *c);
    int (*context_connect)(pa_context *c, const char *server, pa_context_flags_t flags, const pa_spawn_api *api);
    void (*context_disconnect)(pa_context *c);
    pa_context_state_t (*context_get_state)(const pa_context *c);
    pa_operation *(*context_get_server_info)(pa_context *c, pa_server_info_cb_t cb, void *userdata);
    pa_operation *(*context_get_source_info_list)(pa_context *c, pa_source_info_cb_t cb, void *userdata);
    pa_operation *(*context_get_sink_info_list)(pa_context *c, pa_sink_info_cb_t cb, void *userdata);
    pa_operation_state_t (*operation_get_state)(const pa_operation *o);
    void (*operation_unref)(pa_operation *o);
#endif
} pa;

static bool load_pulse(void) {
    if (pa.tried) return pa.ready;
    pa.tried = true;
    pa.simple_handle = dlopen("libpulse-simple.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!pa.simple_handle) pa.simple_handle = dlopen("libpulse-simple.so", RTLD_LAZY | RTLD_LOCAL);
    if (!pa.simple_handle) return false;

    *(void **)&pa.simple_new = dlsym(pa.simple_handle, "pa_simple_new");
    *(void **)&pa.simple_free = dlsym(pa.simple_handle, "pa_simple_free");
    *(void **)&pa.simple_read = dlsym(pa.simple_handle, "pa_simple_read");
    *(void **)&pa.simple_write = dlsym(pa.simple_handle, "pa_simple_write");
    pa.ready = pa.simple_new && pa.simple_free && pa.simple_read && pa.simple_write;

#if defined(VB_HAVE_PULSE_HEADERS)
    pa.pulse_handle = dlopen("libpulse.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!pa.pulse_handle) pa.pulse_handle = dlopen("libpulse.so", RTLD_LAZY | RTLD_LOCAL);
    if (pa.pulse_handle) {
        *(void **)&pa.mainloop_new = dlsym(pa.pulse_handle, "pa_mainloop_new");
        *(void **)&pa.mainloop_free = dlsym(pa.pulse_handle, "pa_mainloop_free");
        *(void **)&pa.mainloop_get_api = dlsym(pa.pulse_handle, "pa_mainloop_get_api");
        *(void **)&pa.mainloop_iterate = dlsym(pa.pulse_handle, "pa_mainloop_iterate");
        *(void **)&pa.context_new = dlsym(pa.pulse_handle, "pa_context_new");
        *(void **)&pa.context_unref = dlsym(pa.pulse_handle, "pa_context_unref");
        *(void **)&pa.context_connect = dlsym(pa.pulse_handle, "pa_context_connect");
        *(void **)&pa.context_disconnect = dlsym(pa.pulse_handle, "pa_context_disconnect");
        *(void **)&pa.context_get_state = dlsym(pa.pulse_handle, "pa_context_get_state");
        *(void **)&pa.context_get_server_info = dlsym(pa.pulse_handle, "pa_context_get_server_info");
        *(void **)&pa.context_get_source_info_list = dlsym(pa.pulse_handle, "pa_context_get_source_info_list");
        *(void **)&pa.context_get_sink_info_list = dlsym(pa.pulse_handle, "pa_context_get_sink_info_list");
        *(void **)&pa.operation_get_state = dlsym(pa.pulse_handle, "pa_operation_get_state");
        *(void **)&pa.operation_unref = dlsym(pa.pulse_handle, "pa_operation_unref");
    }
#endif
    return pa.ready;
}

static bool pipewire_socket_present(void) {
    const char *dir = getenv("PIPEWIRE_RUNTIME_DIR");
    if (!dir || !*dir) dir = getenv("XDG_RUNTIME_DIR");
    if (!dir || !*dir) return false;
    char path[512];
    int n = snprintf(path, sizeof path, "%s/pipewire-0", dir);
    return n > 0 && (size_t)n < sizeof path && access(path, F_OK) == 0;
}

static pa_simple *rec_stream;
static pa_simple *play_stream;
static pthread_t worker_thread;
static bool worker_started;
static _Atomic bool running;
static _Atomic uint32_t beats;
static uint32_t active_ticket;
static uint32_t last_beat;
static int still, starts;
static float rec_buf[FRAME];
static float play_buf[FRAME];

static const char *allowed(bool ask) {
    (void)ask;
    // Desktop PipeWire / PulseAudio requires no root or OS-level permission prompt.
    return NULL;
}

static void *audio_worker(void *unused) {
    (void)unused;
    while (atomic_load(&running)) {
        int err = 0;
        if (pa.simple_read(rec_stream, rec_buf, sizeof rec_buf, &err) < 0) break;
        if (!atomic_load(&running)) break;
        atomic_fetch_add_explicit(&beats, 1, memory_order_relaxed);
        engine_record(active_ticket, rec_buf, FRAME);

        engine_play(active_ticket, play_buf, FRAME);
        if (pa.simple_write(play_stream, play_buf, sizeof play_buf, &err) < 0) break;
    }
    return NULL;
}

static pa_simple *open_stream(int dir, const char *device_id) {
    VbPaSampleSpec ss = {PA_SAMPLE_FLOAT32LE_VAL, RATE, 1};
    VbPaBufferAttr attr = {
        (uint32_t)-1,
        (uint32_t)(2 * FRAME * sizeof(float)),
        (uint32_t)-1,
        (uint32_t)-1,
        (uint32_t)(FRAME * sizeof(float)),
    };
    const char *dev = (device_id && *device_id) ? device_id : NULL;
    int err = 0;
    return pa.simple_new(NULL, "Tight", dir, dev, dir == PA_STREAM_RECORD_VAL ? "Call microphone" : "Call speaker", &ss,
                         NULL, &attr, &err);
}

static void stop(void) {
    atomic_store(&running, false);
    if (worker_started) {
        pthread_join(worker_thread, NULL);
        worker_started = false;
    }
    if (rec_stream) {
        pa.simple_free(rec_stream);
        rec_stream = NULL;
    }
    if (play_stream) {
        pa.simple_free(play_stream);
        play_stream = NULL;
    }
    memset(rec_buf, 0, sizeof rec_buf);
    memset(play_buf, 0, sizeof play_buf);
}

static const char *start(uint32_t ticket, Choice *choice, const char **note) {
    (void)pipewire_socket_present();
    if (!load_pulse()) return NO_AUDIO;

    active_ticket = ticket;
    bool mic_fallback = false, spk_fallback = false;

    rec_stream = open_stream(PA_STREAM_RECORD_VAL, choice->microphone);
    if (!rec_stream && *choice->microphone) {
        *choice->microphone = 0;
        mic_fallback = true;
        rec_stream = open_stream(PA_STREAM_RECORD_VAL, NULL);
    }
    if (!rec_stream) return NO_MICROPHONE;

    play_stream = open_stream(PA_STREAM_PLAYBACK_VAL, choice->speaker);
    if (!play_stream && *choice->speaker) {
        *choice->speaker = 0;
        spk_fallback = true;
        play_stream = open_stream(PA_STREAM_PLAYBACK_VAL, NULL);
    }
    if (!play_stream) {
        stop();
        return NO_SPEAKER;
    }

    if (mic_fallback && spk_fallback) *note = CHOICE_REFUSED;
    else if (mic_fallback) *note = MICROPHONE_GONE;
    else if (spk_fallback) *note = SPEAKER_GONE;

    last_beat = atomic_load(&beats);
    still = starts = 0;
    atomic_store(&running, true);
    if (pthread_create(&worker_thread, NULL, audio_worker, NULL)) {
        stop();
        return NOT_STARTED;
    }
    worker_started = true;
    return NULL;
}

static Health check(const Choice *choice, const char **why) {
    (void)choice;
    uint32_t beat = atomic_load(&beats);
    if (beat != last_beat) {
        last_beat = beat;
        still = starts = 0;
        return ALL_WELL;
    }
    if (++still > STILL_FOR) {
        *why = NO_ANSWER;
        if (starts++ < STARTS_MOST) return START_AGAIN;
        starts = 0;
        return GIVE_UP;
    }
    return ALL_WELL;
}

#if defined(VB_HAVE_PULSE_HEADERS)
typedef struct {
    uint8_t *text;
    size_t room;
    size_t used;
    char default_source[ID_ROOM];
    char default_sink[ID_ROOM];
    bool server_done;
    bool sources_done;
    bool sinks_done;
} EnumState;

static void copy_cstr(char dst[ID_ROOM], const char *src) {
    if (!src) {
        dst[0] = 0;
        return;
    }
    size_t n = strlen(src);
    if (n >= ID_ROOM) n = ID_ROOM - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static void on_server_info(pa_context *c, const pa_server_info *info, void *userdata) {
    (void)c;
    EnumState *st = userdata;
    if (info) {
        copy_cstr(st->default_source, info->default_source_name);
        copy_cstr(st->default_sink, info->default_sink_name);
    }
    st->server_done = true;
}

static void on_source_info(pa_context *c, const pa_source_info *info, int eol, void *userdata) {
    (void)c;
    EnumState *st = userdata;
    if (eol > 0) {
        st->sources_done = true;
        return;
    }
    if (!info || !info->name || strpbrk(info->name, "\t\r\n")) return;
    // Skip monitor sources created for output sinks.
    if (info->monitor_of_sink != PA_INVALID_INDEX) return;
    unsigned marks = IS_MICROPHONE | (strcmp(info->name, st->default_source) == 0 ? DEFAULT_MICROPHONE : 0);
    const char *desc = (info->description && *info->description) ? info->description : info->name;
    st->used = engine_line(st->text, st->room, st->used, marks, info->name, desc);
}

static void on_sink_info(pa_context *c, const pa_sink_info *info, int eol, void *userdata) {
    (void)c;
    EnumState *st = userdata;
    if (eol > 0) {
        st->sinks_done = true;
        return;
    }
    if (!info || !info->name || strpbrk(info->name, "\t\r\n")) return;
    unsigned marks = IS_SPEAKER | (strcmp(info->name, st->default_sink) == 0 ? DEFAULT_SPEAKER : 0);
    const char *desc = (info->description && *info->description) ? info->description : info->name;
    st->used = engine_line(st->text, st->room, st->used, marks, info->name, desc);
}

static void wait_op(pa_mainloop *ml, pa_operation *op) {
    if (!op) return;
    for (int i = 0; i < 200 && pa.operation_get_state(op) == PA_OPERATION_RUNNING; i++) {
        int ret = 0;
        if (pa.mainloop_iterate(ml, 0, &ret) < 0) break;
        usleep(5000);
    }
    pa.operation_unref(op);
}

static size_t devices(uint8_t *text, size_t room) {
    if (!load_pulse() || !pa.mainloop_new || !pa.context_new || !pa.context_connect) return 0;
    pa_mainloop *ml = pa.mainloop_new();
    if (!ml) return 0;
    pa_context *ctx = pa.context_new(pa.mainloop_get_api(ml), "Tight");
    if (!ctx) {
        pa.mainloop_free(ml);
        return 0;
    }
    if (pa.context_connect(ctx, NULL, PA_CONTEXT_NOFAIL, NULL) < 0) {
        pa.context_unref(ctx);
        pa.mainloop_free(ml);
        return 0;
    }
    for (int i = 0; i < 200; i++) {
        pa_context_state_t s = pa.context_get_state(ctx);
        if (s == PA_CONTEXT_READY) break;
        if (!PA_CONTEXT_IS_GOOD(s)) {
            pa.context_unref(ctx);
            pa.mainloop_free(ml);
            return 0;
        }
        int ret = 0;
        if (pa.mainloop_iterate(ml, 0, &ret) < 0) break;
        usleep(5000);
    }
    EnumState st = {.text = text, .room = room};
    if (pa.context_get_state(ctx) == PA_CONTEXT_READY) {
        wait_op(ml, pa.context_get_server_info(ctx, on_server_info, &st));
        wait_op(ml, pa.context_get_source_info_list(ctx, on_source_info, &st));
        wait_op(ml, pa.context_get_sink_info_list(ctx, on_sink_info, &st));
    }
    pa.context_disconnect(ctx);
    pa.context_unref(ctx);
    pa.mainloop_free(ml);
    return st.used;
}
#else
static size_t devices(uint8_t *text, size_t room) {
    (void)text, (void)room;
    return 0;
}
#endif

const Device real_device = {allowed, start, stop, check, devices};
