// Linux microphone and speaker via PipeWire (pipewire-pulse) / PulseAudio.
// Uses runtime dlopen with async pa_threaded_mainloop + pa_stream. All streaming ABI types
// and constants are declared locally so the real backend always compiles without libpulse-dev,
// works on Ubuntu 22.04 (PulseAudio) and 24.04 (PipeWire via pipewire-pulse) without root,
// and stop() never deadlocks under box.door.
#if !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "engine.h"
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>

#if defined(__has_include)
#if __has_include(<pulse/pulseaudio.h>)
#include <pulse/pulseaudio.h>
#define VB_HAVE_PULSE_HEADERS 1
#endif
#endif

#if !defined(VB_HAVE_PULSE_HEADERS)
// Minimal frozen PulseAudio async streaming ABI (stable since PulseAudio 0.9).
typedef struct pa_threaded_mainloop pa_threaded_mainloop;
typedef struct pa_mainloop pa_mainloop;
typedef struct pa_mainloop_api pa_mainloop_api;
typedef struct pa_context pa_context;
typedef struct pa_stream pa_stream;
typedef struct pa_channel_map pa_channel_map;
typedef struct pa_cvolume pa_cvolume;
typedef struct pa_spawn_api pa_spawn_api;

typedef void (*pa_context_notify_cb_t)(pa_context *c, void *userdata);
typedef void (*pa_stream_notify_cb_t)(pa_stream *p, void *userdata);
typedef void (*pa_stream_request_cb_t)(pa_stream *p, size_t nbytes, void *userdata);
typedef void (*pa_free_cb_t)(void *p);

typedef enum {
    PA_SAMPLE_FLOAT32LE = 5,
} pa_sample_format_t;

typedef struct {
    pa_sample_format_t format;
    uint32_t rate;
    uint8_t channels;
} pa_sample_spec;

typedef struct {
    uint32_t maxlength;
    uint32_t tlength;
    uint32_t prebuf;
    uint32_t minreq;
    uint32_t fragsize;
} pa_buffer_attr;

typedef enum {
    PA_CONTEXT_UNCONNECTED = 0,
    PA_CONTEXT_CONNECTING = 1,
    PA_CONTEXT_AUTHORIZING = 2,
    PA_CONTEXT_SETTING_NAME = 3,
    PA_CONTEXT_READY = 4,
    PA_CONTEXT_FAILED = 5,
    PA_CONTEXT_TERMINATED = 6,
} pa_context_state_t;

typedef enum {
    PA_STREAM_UNCONNECTED = 0,
    PA_STREAM_CREATING = 1,
    PA_STREAM_READY = 2,
    PA_STREAM_FAILED = 3,
    PA_STREAM_TERMINATED = 4,
} pa_stream_state_t;

typedef enum {
    PA_CONTEXT_NOFLAGS = 0x0000U,
    PA_CONTEXT_NOAUTOSPAWN = 0x0001U,
} pa_context_flags_t;

typedef enum {
    PA_STREAM_ADJUST_LATENCY = 0x2000U,
    PA_STREAM_AUTO_TIMING_UPDATE = 0x0008U,
} pa_stream_flags_t;

typedef enum {
    PA_SEEK_RELATIVE = 0,
} pa_seek_mode_t;

#define PA_CONTEXT_IS_GOOD(x) ((x) == PA_CONTEXT_CONNECTING || (x) == PA_CONTEXT_AUTHORIZING || (x) == PA_CONTEXT_SETTING_NAME || (x) == PA_CONTEXT_READY)
#define PA_STREAM_IS_GOOD(x) ((x) == PA_STREAM_CREATING || (x) == PA_STREAM_READY)
#endif

enum {
    STILL_FOR = 30,
    STARTS_MOST = 3,
    CONNECT_TIMEOUT_STEPS = 100, // 100 × 5 ms = 500 ms fail-fast on headless systems
};

static const char MICROPHONE_GONE[] = "The chosen microphone is not there. The system's own is used now.";
static const char SPEAKER_GONE[] = "The chosen speaker is not there. The system's own is used now.";
static const char CHOICE_REFUSED[] = "What you chose could not be used. The system's own is used now.";
static const char NO_AUDIO[] = "No audio server is available (PipeWire or PulseAudio).";
static const char NO_MICROPHONE[] = "There is no microphone.";
static const char NO_SPEAKER[] = "There is no speaker.";
static const char NOT_STARTED[] = "The microphone and the speaker could not be started.";
static const char NO_ANSWER[] = "The microphone stopped answering, so it was closed.";

static const char *allowed(bool ask) {
    (void)ask;
    return NULL;
}

static struct {
    bool ready;
    void *handle;
    pa_threaded_mainloop *(*tloop_new)(void);
    void (*tloop_free)(pa_threaded_mainloop *m);
    int (*tloop_start)(pa_threaded_mainloop *m);
    void (*tloop_stop)(pa_threaded_mainloop *m);
    void (*tloop_lock)(pa_threaded_mainloop *m);
    void (*tloop_unlock)(pa_threaded_mainloop *m);
    void (*tloop_wait)(pa_threaded_mainloop *m);
    void (*tloop_signal)(pa_threaded_mainloop *m, int wait_for_accept);
    pa_mainloop_api *(*tloop_get_api)(pa_threaded_mainloop *m);

    pa_context *(*ctx_new)(pa_mainloop_api *api, const char *name);
    void (*ctx_unref)(pa_context *c);
    int (*ctx_connect)(pa_context *c, const char *server, pa_context_flags_t flags, const pa_spawn_api *api);
    void (*ctx_disconnect)(pa_context *c);
    pa_context_state_t (*ctx_get_state)(const pa_context *c);
    void (*ctx_set_state_cb)(pa_context *c, pa_context_notify_cb_t cb, void *userdata);

    pa_stream *(*stream_new)(pa_context *c, const char *name, const pa_sample_spec *ss, const pa_channel_map *map);
    void (*stream_unref)(pa_stream *s);
    int (*stream_connect_record)(pa_stream *s, const char *dev, const pa_buffer_attr *attr, pa_stream_flags_t flags);
    int (*stream_connect_playback)(pa_stream *s, const char *dev, const pa_buffer_attr *attr, pa_stream_flags_t flags,
                                   const pa_cvolume *volume, pa_stream *sync_stream);
    int (*stream_disconnect)(pa_stream *s);
    pa_stream_state_t (*stream_get_state)(const pa_stream *s);
    void (*stream_set_state_cb)(pa_stream *s, pa_stream_notify_cb_t cb, void *userdata);
    void (*stream_set_read_cb)(pa_stream *s, pa_stream_request_cb_t cb, void *userdata);
    void (*stream_set_write_cb)(pa_stream *s, pa_stream_request_cb_t cb, void *userdata);
    int (*stream_peek)(pa_stream *s, const void **data, size_t *nbytes);
    int (*stream_drop)(pa_stream *s);
    int (*stream_begin_write)(pa_stream *s, void **data, size_t *nbytes);
    int (*stream_write)(pa_stream *s, const void *data, size_t nbytes, pa_free_cb_t free_cb, int64_t offset,
                        pa_seek_mode_t seek);

#if defined(VB_HAVE_PULSE_HEADERS)
    pa_mainloop *(*mloop_new)(void);
    void (*mloop_free)(pa_mainloop *m);
    pa_mainloop_api *(*mloop_get_api)(pa_mainloop *m);
    int (*mloop_iterate)(pa_mainloop *m, int block, int *retval);
    pa_operation *(*ctx_get_server_info)(pa_context *c, pa_server_info_cb_t cb, void *userdata);
    pa_operation *(*ctx_get_source_info_list)(pa_context *c, pa_source_info_cb_t cb, void *userdata);
    pa_operation *(*ctx_get_sink_info_list)(pa_context *c, pa_sink_info_cb_t cb, void *userdata);
    pa_operation_state_t (*op_get_state)(const pa_operation *o);
    void (*op_unref)(pa_operation *o);
#endif
} pa;

#define LOAD_PA_SYM(field, sym_name)                                \
    do {                                                            \
        void *p__ = dlsym(pa.handle, sym_name);                     \
        if (!p__) ok = false;                                       \
        else memcpy(&pa.field, &p__, sizeof pa.field);              \
    } while (0)

static pthread_once_t pulse_once = PTHREAD_ONCE_INIT;

static void load_pulse_impl(void) {
    pa.handle = dlopen("libpulse.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!pa.handle) pa.handle = dlopen("libpulse.so", RTLD_LAZY | RTLD_LOCAL);
    if (!pa.handle) return;

    bool ok = true;
    LOAD_PA_SYM(tloop_new, "pa_threaded_mainloop_new");
    LOAD_PA_SYM(tloop_free, "pa_threaded_mainloop_free");
    LOAD_PA_SYM(tloop_start, "pa_threaded_mainloop_start");
    LOAD_PA_SYM(tloop_stop, "pa_threaded_mainloop_stop");
    LOAD_PA_SYM(tloop_lock, "pa_threaded_mainloop_lock");
    LOAD_PA_SYM(tloop_unlock, "pa_threaded_mainloop_unlock");
    LOAD_PA_SYM(tloop_wait, "pa_threaded_mainloop_wait");
    LOAD_PA_SYM(tloop_signal, "pa_threaded_mainloop_signal");
    LOAD_PA_SYM(tloop_get_api, "pa_threaded_mainloop_get_api");

    LOAD_PA_SYM(ctx_new, "pa_context_new");
    LOAD_PA_SYM(ctx_unref, "pa_context_unref");
    LOAD_PA_SYM(ctx_connect, "pa_context_connect");
    LOAD_PA_SYM(ctx_disconnect, "pa_context_disconnect");
    LOAD_PA_SYM(ctx_get_state, "pa_context_get_state");
    LOAD_PA_SYM(ctx_set_state_cb, "pa_context_set_state_callback");

    LOAD_PA_SYM(stream_new, "pa_stream_new");
    LOAD_PA_SYM(stream_unref, "pa_stream_unref");
    LOAD_PA_SYM(stream_connect_record, "pa_stream_connect_record");
    LOAD_PA_SYM(stream_connect_playback, "pa_stream_connect_playback");
    LOAD_PA_SYM(stream_disconnect, "pa_stream_disconnect");
    LOAD_PA_SYM(stream_get_state, "pa_stream_get_state");
    LOAD_PA_SYM(stream_set_state_cb, "pa_stream_set_state_callback");
    LOAD_PA_SYM(stream_set_read_cb, "pa_stream_set_read_callback");
    LOAD_PA_SYM(stream_set_write_cb, "pa_stream_set_write_callback");
    LOAD_PA_SYM(stream_peek, "pa_stream_peek");
    LOAD_PA_SYM(stream_drop, "pa_stream_drop");
    LOAD_PA_SYM(stream_begin_write, "pa_stream_begin_write");
    LOAD_PA_SYM(stream_write, "pa_stream_write");

#if defined(VB_HAVE_PULSE_HEADERS)
    LOAD_PA_SYM(mloop_new, "pa_mainloop_new");
    LOAD_PA_SYM(mloop_free, "pa_mainloop_free");
    LOAD_PA_SYM(mloop_get_api, "pa_mainloop_get_api");
    LOAD_PA_SYM(mloop_iterate, "pa_mainloop_iterate");
    LOAD_PA_SYM(ctx_get_server_info, "pa_context_get_server_info");
    LOAD_PA_SYM(ctx_get_source_info_list, "pa_context_get_source_info_list");
    LOAD_PA_SYM(ctx_get_sink_info_list, "pa_context_get_sink_info_list");
    LOAD_PA_SYM(op_get_state, "pa_operation_get_state");
    LOAD_PA_SYM(op_unref, "pa_operation_unref");
#endif

    if (!ok) {
        dlclose(pa.handle);
        memset(&pa, 0, sizeof pa);
        return;
    }
    pa.ready = true;
}

static bool load_pulse(void) {
    pthread_once(&pulse_once, load_pulse_impl);
    return pa.ready;
}

static pa_threaded_mainloop *g_ml;
static pa_context *g_ctx;
static pa_stream *g_rec;
static pa_stream *g_play;
static _Atomic uint32_t beats;
static uint32_t active_ticket;
static uint32_t last_beat;
static int still, starts;
static float silence_buf[FRAME * 2];

static void on_ctx_state(pa_context *c, void *userdata) {
    (void)c, (void)userdata;
    if (g_ml) pa.tloop_signal(g_ml, 0);
}

static void on_stream_state(pa_stream *s, void *userdata) {
    (void)s, (void)userdata;
    if (g_ml) pa.tloop_signal(g_ml, 0);
}

static void on_stream_read(pa_stream *s, size_t nbytes, void *userdata) {
    (void)nbytes, (void)userdata;
    for (;;) {
        const void *data = NULL;
        size_t len = 0;
        if (pa.stream_peek(s, &data, &len) < 0) return;
        if (!len) {
            if (data) pa.stream_drop(s);
            return;
        }
        size_t samples = len / sizeof(float);
        if (samples > 0) {
            atomic_fetch_add_explicit(&beats, 1, memory_order_relaxed);
            if (!data) {
                while (samples > 0) {
                    size_t chunk = samples < FRAME * 2 ? samples : FRAME * 2;
                    engine_record(active_ticket, silence_buf, chunk);
                    samples -= chunk;
                }
            } else {
                engine_record(active_ticket, (const float *)data, samples);
            }
        }
        pa.stream_drop(s);
    }
}

static void on_stream_write(pa_stream *s, size_t nbytes, void *userdata) {
    (void)userdata;
    while (nbytes >= sizeof(float)) {
        void *out = NULL;
        size_t chunk = nbytes;
        if (pa.stream_begin_write(s, &out, &chunk) < 0 || !out || chunk < sizeof(float)) return;
        size_t samples = chunk / sizeof(float);
        engine_play(active_ticket, (float *)out, samples);
        pa.stream_write(s, out, samples * sizeof(float), NULL, 0, PA_SEEK_RELATIVE);
        nbytes -= chunk < nbytes ? chunk : nbytes;
    }
}

static bool wait_stream_ready(pa_stream *s) {
    for (;;) {
        pa_stream_state_t st = pa.stream_get_state(s);
        if (st == PA_STREAM_READY) return true;
        if (!PA_STREAM_IS_GOOD(st)) return false;
        pa.tloop_wait(g_ml);
    }
}

static pa_stream *open_stream_locked(bool is_record, const char *dev) {
    pa_sample_spec ss = {PA_SAMPLE_FLOAT32LE, RATE, 1};
    pa_buffer_attr attr = {
        (uint32_t)-1,
        (uint32_t)(2 * FRAME * sizeof(float)),
        (uint32_t)-1,
        (uint32_t)-1,
        (uint32_t)(FRAME * sizeof(float)),
    };
    pa_stream *s = pa.stream_new(g_ctx, is_record ? "Call microphone" : "Call speaker", &ss, NULL);
    if (!s) return NULL;
    pa.stream_set_state_cb(s, on_stream_state, NULL);
    const char *target = (dev && *dev) ? dev : NULL;
    pa_stream_flags_t flags = (pa_stream_flags_t)(PA_STREAM_ADJUST_LATENCY | PA_STREAM_AUTO_TIMING_UPDATE);
    int rc;
    if (is_record) {
        pa.stream_set_read_cb(s, on_stream_read, NULL);
        rc = pa.stream_connect_record(s, target, &attr, flags);
    } else {
        pa.stream_set_write_cb(s, on_stream_write, NULL);
        rc = pa.stream_connect_playback(s, target, &attr, flags, NULL, NULL);
    }
    if (rc < 0 || !wait_stream_ready(s)) {
        pa.stream_set_read_cb(s, NULL, NULL);
        pa.stream_set_write_cb(s, NULL, NULL);
        pa.stream_disconnect(s);
        pa.stream_unref(s);
        return NULL;
    }
    return s;
}

static void stop(void) {
    if (!g_ml) return;
    pa.tloop_lock(g_ml);
    if (g_rec) {
        pa.stream_set_read_cb(g_rec, NULL, NULL);
        pa.stream_set_state_cb(g_rec, NULL, NULL);
        pa.stream_disconnect(g_rec);
        pa.stream_unref(g_rec);
        g_rec = NULL;
    }
    if (g_play) {
        pa.stream_set_write_cb(g_play, NULL, NULL);
        pa.stream_set_state_cb(g_play, NULL, NULL);
        pa.stream_disconnect(g_play);
        pa.stream_unref(g_play);
        g_play = NULL;
    }
    if (g_ctx) {
        pa.ctx_set_state_cb(g_ctx, NULL, NULL);
        pa.ctx_disconnect(g_ctx);
        pa.ctx_unref(g_ctx);
        g_ctx = NULL;
    }
    pa.tloop_signal(g_ml, 0);
    pa.tloop_unlock(g_ml);
    pa.tloop_stop(g_ml);
    pa.tloop_free(g_ml);
    g_ml = NULL;
}

static const char *start(uint32_t ticket, Choice *choice, const char **note) {
    if (!load_pulse()) return NO_AUDIO;

    g_ml = pa.tloop_new();
    if (!g_ml) return NOT_STARTED;

    pa.tloop_lock(g_ml);
    g_ctx = pa.ctx_new(pa.tloop_get_api(g_ml), "Tight");
    if (!g_ctx) {
        pa.tloop_unlock(g_ml);
        stop();
        return NOT_STARTED;
    }
    pa.ctx_set_state_cb(g_ctx, on_ctx_state, NULL);
    if (pa.ctx_connect(g_ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0) {
        pa.tloop_unlock(g_ml);
        stop();
        return NO_AUDIO;
    }
    if (pa.tloop_start(g_ml) < 0) {
        pa.tloop_unlock(g_ml);
        stop();
        return NOT_STARTED;
    }

    for (;;) {
        pa_context_state_t st = pa.ctx_get_state(g_ctx);
        if (st == PA_CONTEXT_READY) break;
        if (!PA_CONTEXT_IS_GOOD(st)) {
            pa.tloop_unlock(g_ml);
            stop();
            return NO_AUDIO;
        }
        pa.tloop_wait(g_ml);
    }

    active_ticket = ticket;
    bool mic_fallback = false, spk_fallback = false;

    g_rec = open_stream_locked(true, choice->microphone);
    if (!g_rec && *choice->microphone) {
        *choice->microphone = 0;
        mic_fallback = true;
        g_rec = open_stream_locked(true, NULL);
    }
    if (!g_rec) {
        pa.tloop_unlock(g_ml);
        stop();
        return NO_MICROPHONE;
    }

    g_play = open_stream_locked(false, choice->speaker);
    if (!g_play && *choice->speaker) {
        *choice->speaker = 0;
        spk_fallback = true;
        g_play = open_stream_locked(false, NULL);
    }
    if (!g_play) {
        pa.tloop_unlock(g_ml);
        stop();
        return NO_SPEAKER;
    }

    pa.tloop_unlock(g_ml);

    if (mic_fallback && spk_fallback) *note = CHOICE_REFUSED;
    else if (mic_fallback) *note = MICROPHONE_GONE;
    else if (spk_fallback) *note = SPEAKER_GONE;

    last_beat = atomic_load(&beats);
    still = starts = 0;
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
static void sleep_ms(long ms) {
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
}

typedef struct {
    uint8_t *text;
    size_t room;
    size_t used;
    char default_source[ID_ROOM];
    char default_sink[ID_ROOM];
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
}

static void on_source_info(pa_context *c, const pa_source_info *info, int eol, void *userdata) {
    (void)c;
    EnumState *st = userdata;
    if (eol > 0 || !info || !info->name || strpbrk(info->name, "\t\r\n")) return;
    if (info->monitor_of_sink != PA_INVALID_INDEX) return;
    unsigned marks = IS_MICROPHONE | (strcmp(info->name, st->default_source) == 0 ? DEFAULT_MICROPHONE : 0);
    const char *desc = (info->description && *info->description) ? info->description : info->name;
    st->used = engine_line(st->text, st->room, st->used, marks, info->name, desc);
}

static void on_sink_info(pa_context *c, const pa_sink_info *info, int eol, void *userdata) {
    (void)c;
    EnumState *st = userdata;
    if (eol > 0 || !info || !info->name || strpbrk(info->name, "\t\r\n")) return;
    unsigned marks = IS_SPEAKER | (strcmp(info->name, st->default_sink) == 0 ? DEFAULT_SPEAKER : 0);
    const char *desc = (info->description && *info->description) ? info->description : info->name;
    st->used = engine_line(st->text, st->room, st->used, marks, info->name, desc);
}

static void wait_op(pa_mainloop *ml, pa_operation *op) {
    if (!op) return;
    for (int i = 0; i < CONNECT_TIMEOUT_STEPS && pa.op_get_state(op) == PA_OPERATION_RUNNING; i++) {
        int ret = 0;
        if (pa.mloop_iterate(ml, 0, &ret) < 0) break;
        sleep_ms(5);
    }
    pa.op_unref(op);
}

static size_t devices(uint8_t *text, size_t room) {
    if (!load_pulse()) return 0;
    pa_mainloop *ml = pa.mloop_new();
    if (!ml) return 0;
    pa_context *ctx = pa.ctx_new(pa.mloop_get_api(ml), "Tight");
    if (!ctx) {
        pa.mloop_free(ml);
        return 0;
    }
    if (pa.ctx_connect(ctx, NULL, PA_CONTEXT_NOAUTOSPAWN, NULL) < 0) {
        pa.ctx_unref(ctx);
        pa.mloop_free(ml);
        return 0;
    }
    for (int i = 0; i < CONNECT_TIMEOUT_STEPS; i++) {
        pa_context_state_t s = pa.ctx_get_state(ctx);
        if (s == PA_CONTEXT_READY) break;
        if (!PA_CONTEXT_IS_GOOD(s)) {
            pa.ctx_unref(ctx);
            pa.mloop_free(ml);
            return 0;
        }
        int ret = 0;
        if (pa.mloop_iterate(ml, 0, &ret) < 0) break;
        sleep_ms(5);
    }
    EnumState st = {.text = text, .room = room};
    if (pa.ctx_get_state(ctx) == PA_CONTEXT_READY) {
        wait_op(ml, pa.ctx_get_server_info(ctx, on_server_info, &st));
        wait_op(ml, pa.ctx_get_source_info_list(ctx, on_source_info, &st));
        wait_op(ml, pa.ctx_get_sink_info_list(ctx, on_sink_info, &st));
    }
    pa.ctx_disconnect(ctx);
    pa.ctx_unref(ctx);
    pa.mloop_free(ml);
    return st.used;
}
#else
static size_t devices(uint8_t *text, size_t room) {
    (void)text, (void)room;
    return 0;
}
#endif

const Device real_device = {allowed, start, stop, check, devices};
