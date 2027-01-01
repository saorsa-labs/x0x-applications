#if defined(_WIN32)
#include <windows.h>
#else
#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include <pthread.h>
#include <time.h>
#endif
#include "engine.h"
#include <math.h>
#include <stdatomic.h>
#include <string.h>

enum {
    RING = 16384,
    MS = RATE / 1000,
    MOST_WAITING = 200 * MS,
    LOST_IN_A_ROW = 5,
    FRAMES_HUSHED = 2,
};
static const int64_t PATIENCE_NS = 2000000000;

const char STILL_ASKING[] = "The system is still asking whether this app may use the microphone.";
const char NOT_ALLOWED[] = "The system does not let this app use the microphone.";
static const char NOBODY_ASKED[] = "Nothing asked for sound for 2 seconds, so the microphone was closed.";
static const char CLOSED_EARLY[] = "It was closed before it was open.";
static const char NO_OPUS[] = "The system's sound converter could not be started.";
static const char NO_KEEPER[] = "The guard of the microphone could not be started.";

// One thread puts, one other takes. Both counters only grow, and wrap.
typedef struct {
    _Atomic uint32_t put, taken;
    float at[RING];
} Ring;

#if defined(_WIN32)
typedef struct {
    SRWLOCK raw;
} VbMutex;
typedef struct {
    CONDITION_VARIABLE raw;
} VbCond;
#define VB_MUTEX_INIT {SRWLOCK_INIT}
#define VB_COND_INIT {CONDITION_VARIABLE_INIT}
static void vb_lock(VbMutex *m) { AcquireSRWLockExclusive(&m->raw); }
static void vb_unlock(VbMutex *m) { ReleaseSRWLockExclusive(&m->raw); }
static void vb_cond_wait(VbCond *c, VbMutex *m) { SleepConditionVariableSRW(&c->raw, &m->raw, INFINITE, 0); }
static void vb_cond_signal(VbCond *c) { WakeConditionVariable(&c->raw); }
static void *keep(void *unused);
static DWORD WINAPI vb_keeper_trampoline(LPVOID arg) {
    (void)keep(arg);
    return 0;
}
static bool vb_spawn_keeper(void) {
    HANDLE h = CreateThread(NULL, 0, vb_keeper_trampoline, NULL, 0, NULL);
    if (!h) return false;
    CloseHandle(h);
    return true;
}
#else
typedef pthread_mutex_t VbMutex;
typedef pthread_cond_t VbCond;
#define VB_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
#define VB_COND_INIT PTHREAD_COND_INITIALIZER
static void vb_lock(VbMutex *m) { pthread_mutex_lock(m); }
static void vb_unlock(VbMutex *m) { pthread_mutex_unlock(m); }
static void vb_cond_wait(VbCond *c, VbMutex *m) { pthread_cond_wait(c, m); }
static void vb_cond_signal(VbCond *c) { pthread_cond_signal(c); }
static void *keep(void *unused);
static bool vb_spawn_keeper(void) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, keep, NULL)) return false;
    pthread_detach(thread);
    return true;
}
#endif

static struct {
    // The door is for opening and closing, the desk for all that take and give touch.
    // Whoever needs both takes the door first. The audio callback takes neither.
    VbMutex door, desk;
    VbCond opened;
    bool kept;
    const Device *device;
    Choice choice;
    uint32_t tickets;

    _Atomic uint32_t attempt, session, gate, inside, muted, changed, gone;
    _Atomic int64_t asked;
    _Atomic(const char *) why;
    _Atomic float mine, theirs;
    Ring microphone, speaker;

    int toc, lost, hushed;
    float gain;
} box = {.door = VB_MUTEX_INIT, .desk = VB_MUTEX_INIT, .opened = VB_COND_INIT, .why = ""};

#if defined(_WIN32)
static INIT_ONCE vb_freq_once = INIT_ONCE_STATIC_INIT;
static LARGE_INTEGER vb_freq;
static BOOL CALLBACK vb_init_freq(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once, (void)param, (void)ctx;
    QueryPerformanceFrequency(&vb_freq);
    return TRUE;
}
#endif

// Goes on while the computer sleeps, so that nothing outlives a sleep.
static int64_t now_ns(void) {
#if defined(_WIN32)
    InitOnceExecuteOnce(&vb_freq_once, vb_init_freq, NULL, NULL);
    LARGE_INTEGER count;
    QueryPerformanceCounter(&count);
    int64_t f = (int64_t)vb_freq.QuadPart;
    if (f <= 0) return 0;
    int64_t c = (int64_t)count.QuadPart;
    int64_t sec = c / f;
    int64_t rem = c % f;
    return sec * 1000000000 + (rem * 1000000000) / f;
#else
    struct timespec t;
#if defined(__linux__) && defined(CLOCK_BOOTTIME)
    clock_gettime(CLOCK_BOOTTIME, &t);
#elif defined(__APPLE__) && defined(CLOCK_MONOTONIC_RAW)
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
#else
    clock_gettime(CLOCK_MONOTONIC, &t);
#endif
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
#endif
}

static void rest(long us) {
#if defined(_WIN32)
    DWORD ms = (DWORD)((us + 999) / 1000);
    Sleep(ms ? ms : 1);
#else
    nanosleep(&(struct timespec){0, us * 1000}, NULL);
#endif
}

static uint32_t least(size_t a, size_t b) { return (uint32_t)(a < b ? a : b); }

static uint32_t waiting(Ring *r) { return atomic_load_explicit(&r->put, memory_order_acquire) - atomic_load_explicit(&r->taken, memory_order_acquire); }

// NULL puts zeros. What does not fit is dropped.
static void put(Ring *r, const float *from, size_t n) {
    uint32_t at = atomic_load_explicit(&r->put, memory_order_relaxed);
    uint32_t count = least(n, RING - (at - atomic_load_explicit(&r->taken, memory_order_acquire)));
    uint32_t start = at % RING, first = least(count, RING - start);
    if (from) {
        memcpy(r->at + start, from, first * sizeof(float));
        memcpy(r->at, from + first, (count - first) * sizeof(float));
    } else {
        memset(r->at + start, 0, first * sizeof(float));
        memset(r->at, 0, (count - first) * sizeof(float));
    }
    atomic_store_explicit(&r->put, at + count, memory_order_release);
}

// NULL throws away.
static uint32_t get(Ring *r, float *to, size_t n) {
    uint32_t at = atomic_load_explicit(&r->taken, memory_order_relaxed);
    uint32_t count = least(n, atomic_load_explicit(&r->put, memory_order_acquire) - at);
    uint32_t start = at % RING, first = least(count, RING - start);
    if (to) {
        memcpy(to, r->at + start, first * sizeof(float));
        memcpy(to + first, r->at, (count - first) * sizeof(float));
    }
    atomic_store_explicit(&r->taken, at + count, memory_order_release);
    return count;
}

static void wipe(Ring *r) {
    memset(r->at, 0, sizeof r->at);
    atomic_store(&r->put, 0);
    atomic_store(&r->taken, 0);
}

// Up at once, down within about a tenth of a second.
static void show_level(_Atomic float *level, const float *samples, size_t n) {
    if (!n) return;
    float sum = 0;
    for (size_t i = 0; i < n; i++) sum += samples[i] * samples[i];
    float loud = sqrtf(sum / (float)n), fall = 1 - (float)n / (100 * MS);
    float before = atomic_load_explicit(level, memory_order_relaxed) * (fall > 0 ? fall : 0);
    atomic_store_explicit(level, loud > before ? loud : before, memory_order_relaxed);
}

static float tame(float x) { return x > 1 ? 1 : x < -1 ? -1 : x == x ? x : 0; }

// The audio callback.

bool engine_enter(uint32_t ticket) {
    atomic_fetch_add(&box.inside, 1);
    if (ticket && atomic_load(&box.gate) == ticket) return true;
    atomic_fetch_sub(&box.inside, 1);
    return false;
}

void engine_leave(void) { atomic_fetch_sub(&box.inside, 1); }

void engine_record(uint32_t ticket, const float *samples, size_t n) {
    if (!engine_enter(ticket)) return;
    // What comes first after a change was recorded, at least in part, before it.
    bool stale = atomic_exchange(&box.changed, 0);
    put(&box.microphone, stale || atomic_load(&box.muted) ? NULL : samples, n);
    engine_leave();
}

void engine_play(uint32_t ticket, float *samples, size_t n) {
    uint32_t got = 0;
    bool in = engine_enter(ticket);
    if (in) got = get(&box.speaker, samples, n);
    if (got < n) memset(samples + got, 0, (n - got) * sizeof(float));
    if (!in) return;
    show_level(&box.theirs, samples, n);
    engine_leave();
}

static void shut_gate(void) {
    atomic_store(&box.gate, 0);
    while (atomic_load(&box.inside)) rest(100);
}

// Opening and closing. All that end in _locked need the door.

static void clear_desk(void) {
    opus_close();
    wipe(&box.microphone);
    wipe(&box.speaker);
    atomic_store(&box.mine, 0);
    atomic_store(&box.theirs, 0);
    box.toc = -1;
    box.lost = LOST_IN_A_ROW;
    box.gain = 0;
    box.hushed = 0;
}

static void stop_locked(void) {
    shut_gate();
    box.device->stop();
    vb_lock(&box.desk);
    clear_desk();
    vb_unlock(&box.desk);
}

static void shut_locked(const char *why) {
    if (!atomic_load(&box.session)) return;
    // Before the session ends, so that whoever sees it closed can read why.
    if (why) atomic_store(&box.why, why);
    atomic_store(&box.session, 0);
    stop_locked();
}

static const char *start_device_locked(const char **note) {
    if (!++box.tickets) ++box.tickets;
    atomic_store(&box.gate, box.tickets);
    char microphone = *box.choice.microphone, speaker = *box.choice.speaker;
    const char *why = box.device->start(box.tickets, &box.choice, note);
    if (microphone && !*box.choice.microphone) atomic_fetch_or(&box.gone, IS_MICROPHONE);
    if (speaker && !*box.choice.speaker) atomic_fetch_or(&box.gone, IS_SPEAKER);
    return why;
}

// The dead man's switch. It has a thread of its own, so it works when nothing in Blood does.
static void *keep(void *unused) {
    (void)unused;
    vb_lock(&box.door);
    for (;;) {
        while (!atomic_load(&box.session)) vb_cond_wait(&box.opened, &box.door);
        vb_unlock(&box.door);
        rest(100000);
        vb_lock(&box.door);
        if (!atomic_load(&box.session)) continue;
        if (now_ns() - atomic_load(&box.asked) > PATIENCE_NS) {
            shut_locked(NOBODY_ASKED);
            continue;
        }
        const char *word = NULL;
        Health health = box.device->check(&box.choice, &word);
        if (health == START_AGAIN) {
            shut_gate();
            box.device->stop();
            const char *note = NULL;
            word = start_device_locked(&note);
            if (word) health = GIVE_UP;
            else if (note) atomic_store(&box.why, note);
        }
        if (health == GIVE_UP) shut_locked(word);
    }
}

static bool keeper_locked(void) {
    if (!box.kept && vb_spawn_keeper()) box.kept = true;
    return box.kept;
}

static const char *start_locked(const Device *device, const Choice *choice, const char **note) {
    if (!keeper_locked()) return NO_KEEPER;
    box.device = device;
    box.choice = *choice;
    atomic_store(&box.gone, 0);
    vb_lock(&box.desk);
    clear_desk();
    bool ready = opus_open();
    vb_unlock(&box.desk);
    const char *why = ready ? start_device_locked(note) : NO_OPUS;
    if (why) {
        stop_locked();
        return why;
    }
    atomic_store(&box.asked, now_ns());
    atomic_store(&box.session, box.tickets);
    vb_cond_signal(&box.opened);
    return NULL;
}

static void copy_id(char to[ID_ROOM], const uint8_t *from, size_t len) {
    // An id that is too long fits no device. A lone space does not either, and is not empty.
    if (len >= ID_ROOM) from = (const uint8_t *)" ", len = 1;
    if (len) memcpy(to, from, len);
}

static const Device pretend_device;

int32_t voice_box_open(const uint8_t *microphone, size_t microphone_len, const uint8_t *speaker, size_t speaker_len,
                       uint32_t pretend) {
    const Device *device = pretend ? &pretend_device : &real_device;
    uint32_t attempt = atomic_fetch_add(&box.attempt, 1) + 1;
    Choice choice = {0};
    copy_id(choice.microphone, microphone, microphone_len);
    copy_id(choice.speaker, speaker, speaker_len);

    // The person may take a while to answer the system. close() must work meanwhile, so the door stays free.
    const char *why, *note = "";
    while ((why = device->allowed(true)) == STILL_ASKING && atomic_load(&box.attempt) == attempt) rest(100000);

    vb_lock(&box.door);
    if (atomic_load(&box.attempt) != attempt) {
        if (!atomic_load(&box.session)) atomic_store(&box.why, CLOSED_EARLY);
        vb_unlock(&box.door);
        return 0;
    }
    shut_locked(NULL);
    if (!why) why = start_locked(device, &choice, &note);
    atomic_store(&box.why, why ? why : note);
    vb_unlock(&box.door);
    return !why;
}

void engine_shut(const char *why) {
    vb_lock(&box.door);
    shut_locked(why);
    vb_unlock(&box.door);
}

void voice_box_close(void) {
    atomic_fetch_add(&box.attempt, 1);
    engine_shut(NULL);
}

// From the microphone to a packet.

int32_t voice_box_take(uint8_t *packet, size_t room) {
    uint32_t session = atomic_load(&box.session);
    if (!session || room < PACKET_MOST) return -1;
    int64_t now = now_ns();
    // After a sleep this may be here before the keeper is.
    if (now - atomic_exchange(&box.asked, now) > PATIENCE_NS) {
        vb_lock(&box.door);
        if (atomic_load(&box.session) == session) shut_locked(NOBODY_ASKED);
        vb_unlock(&box.door);
        return -1;
    }
    float samples[FRAME];
    size_t len = 0;
    vb_lock(&box.desk);
    bool open = atomic_load(&box.session) == session;
    if (open) {
        // Whoever was away for long goes on with what is new, or every word stays late.
        if (waiting(&box.microphone) > MOST_WAITING) get(&box.microphone, NULL, waiting(&box.microphone) - 2 * FRAME);
        if (waiting(&box.microphone) >= FRAME) {
            get(&box.microphone, samples, FRAME);
            bool quiet = atomic_load(&box.muted) || box.hushed;
            if (box.hushed) box.hushed--;
            for (int i = 0; i < FRAME; i++) samples[i] = quiet ? 0 : tame(samples[i]);
            show_level(&box.mine, samples, FRAME);
            len = opus_encode(samples, packet);
        }
    }
    vb_unlock(&box.desk);
    return open ? (int32_t)len : -1;
}

void voice_box_mute(uint32_t on) {
    vb_lock(&box.desk);
    if (!!on != atomic_load(&box.muted)) {
        atomic_store(&box.changed, 1);
        atomic_store(&box.muted, !!on);
        // Before a mute: nothing already recorded gets out, not even the few ms that the encoder still holds.
        // After one: neither does what the device recorded just before the click.
        get(&box.microphone, NULL, RING);
        opus_forget_microphone();
        box.hushed = on ? 0 : FRAMES_HUSHED;
        atomic_store(&box.mine, 0);
    }
    vb_unlock(&box.desk);
}

// From a packet to the speaker.

// The first byte of an empty packet of the same kind that stands for 20 ms, or -1 when this packet is not 20 ms long.
static int empty_like(const uint8_t *packet, size_t len) {
    if (!len || len > PACKET_MOST) return -1;
    int kind = packet[0] >> 3, parts = packet[0] & 3;
    // Only the third kind has a count. Of the others, one byte is all that some send while nobody speaks.
    if (parts == 3 && len < 2) return -1;
    int count = parts == 0 ? 1 : parts < 3 ? 2 : packet[1] & 63;
    // Lengths are in units of 2.5 ms (RFC 6716, table 2).
    int unit = kind < 12 ? (int[]){4, 8, 16, 24}[kind & 3] : kind < 16 ? (int[]){4, 8}[kind & 1] : 1 << (kind & 3);
    if (unit * count != 8) return -1;
    int same = kind < 12 ? (kind & ~3) + 1 : kind < 16 ? kind | 1 : kind | 3;
    return same << 3 | (packet[0] & 4);
}

static void play_louder(float samples[FRAME], float to, int over) {
    float from = box.gain;
    for (int i = 0; i < FRAME; i++) samples[i] = tame(samples[i]) * (i < over ? from + (to - from) * (float)i / (float)over : to);
    box.gain = to;
}

static void conceal(float samples[FRAME]) {
    uint8_t empty = (uint8_t)box.toc;
    if (box.toc < 0 || box.lost >= LOST_IN_A_ROW || !opus_decode(&empty, 1, samples)) {
        memset(samples, 0, FRAME * sizeof(float));
        box.lost = LOST_IN_A_ROW;
        box.gain = 0;
        return;
    }
    box.lost++;
    play_louder(samples, 1 - (float)box.lost / LOST_IN_A_ROW, FRAME);
}

static uint32_t play(const uint8_t *packet, size_t len, bool silence) {
    float samples[FRAME] = {0};
    uint32_t ms = 0;
    vb_lock(&box.desk);
    if (atomic_load(&box.session)) {
        int toc = empty_like(packet, len);
        if (toc >= 0 && opus_decode(packet, len, samples)) {
            box.toc = toc;
            box.lost = 0;
            play_louder(samples, 1, 5 * MS);
        } else {
            if (silence) box.lost = LOST_IN_A_ROW;
            conceal(samples);
        }
        if (waiting(&box.speaker) + FRAME <= MOST_WAITING) put(&box.speaker, samples, FRAME);
        ms = waiting(&box.speaker) / MS;
    }
    vb_unlock(&box.desk);
    return ms;
}

uint32_t voice_box_give(const uint8_t *packet, size_t len) { return play(packet, len, false); }
uint32_t voice_box_lost(void) { return play(NULL, 0, false); }
uint32_t voice_box_silence(void) { return play(NULL, 0, true); }

// What can be asked at any time.

// Ears hear steps of dB, so that is what moves a bar. 60 dB below full is nothing.
static float for_the_eye(float loud) {
    float share = loud > 0 ? 1 + log10f(loud) / 3 : 0;
    return share < 0 ? 0 : share > 1 ? 1 : share;
}

void voice_box_levels(float *levels, size_t len) {
    if (len > 0) levels[0] = for_the_eye(atomic_load(&box.mine));
    if (len > 1) levels[1] = for_the_eye(atomic_load(&box.theirs));
}

size_t voice_box_why(uint8_t *text, size_t room) {
    const char *why = atomic_load(&box.why);
    size_t len = strlen(why);
    if (len > room) return 0;
    memcpy(text, why, len);
    return len;
}

uint32_t voice_box_possible(void) { return 1; }
uint32_t voice_box_gone(void) { return atomic_load(&box.gone); }

size_t voice_box_devices(uint32_t pretend, uint8_t *text, size_t room) {
    const Device *device = pretend ? &pretend_device : &real_device;
    const char *why = device->allowed(false);
    if (why == NOT_ALLOWED) atomic_store(&box.why, why);
    return device->devices(text, room);
}

// A line that does not fit is left out. Tabs and line ends in a name would look like the ends of fields.
size_t engine_line(uint8_t *text, size_t room, size_t used, unsigned marks, const char *id, const char *name) {
    size_t id_len = strlen(id), name_len = strlen(name);
    if (room - used < id_len + name_len + 5) return used;
    uint8_t *to = text + used;
    *to++ = (uint8_t)('0' + marks / 10);
    *to++ = (uint8_t)('0' + marks % 10);
    *to++ = '\t';
    for (size_t i = 0; i < id_len; i++) *to++ = (uint8_t)id[i];
    *to++ = '\t';
    for (size_t i = 0; i < name_len; i++) *to++ = (uint8_t)name[i] < ' ' || name[i] == 127 ? ' ' : (uint8_t)name[i];
    *to++ = '\n';
    return (size_t)(to - text);
}

// The pretend device: whoever calls voice_box_pretend_turn is its audio thread.

static _Atomic uint32_t pretend_ticket;

static const char *pretend_allowed(bool ask) {
    (void)ask;
    return NULL;
}

static const char *pretend_start(uint32_t ticket, Choice *choice, const char **note) {
    (void)choice, (void)note;
    atomic_store(&pretend_ticket, ticket);
    return NULL;
}

static void pretend_stop(void) { atomic_store(&pretend_ticket, 0); }

static Health pretend_check(const Choice *choice, const char **why) {
    (void)choice, (void)why;
    return ALL_WELL;
}

static size_t pretend_devices(uint8_t *text, size_t room) {
    size_t used = engine_line(text, room, 0, IS_MICROPHONE | DEFAULT_MICROPHONE, "pretend-microphone", "Pretend microphone");
    return engine_line(text, room, used, IS_SPEAKER | DEFAULT_SPEAKER, "pretend-speaker", "Pretend speaker");
}

static const Device pretend_device = {pretend_allowed, pretend_start, pretend_stop, pretend_check, pretend_devices};

void voice_box_pretend_turn(const float *microphone, size_t recorded, float *speaker, size_t played) {
    uint32_t ticket = atomic_load(&pretend_ticket);
    engine_record(ticket, microphone, recorded);
    engine_play(ticket, speaker, played);
}
