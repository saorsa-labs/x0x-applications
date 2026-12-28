// Tests of the engine with made-up sound. This program is built without device_mac.c: what it calls the real device
// is the thread below, so it cannot reach a microphone or a speaker.
#include "../engine.h"
#include <libproc.h>
#include <mach/mach.h>
#include <malloc/malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(yes) ((yes) ? (void)0 : (fprintf(stderr, "line %d: %s\n", __LINE__, #yes), exit(1)))

static double seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static uint64_t dice(uint64_t *seed) {
    *seed ^= *seed << 13, *seed ^= *seed >> 7, *seed ^= *seed << 17;
    return *seed;
}

static double loudness(const float *s, size_t n) {
    double sum = 0;
    for (size_t i = 0; i < n; i++) sum += s[i] * s[i];
    return sqrt(sum / (double)n);
}

// Rises from 200 to 2000 Hz and back each second, so that a shifted copy is not alike.
static float sweep(size_t i) {
    static double phase;
    if (!i) phase = 0;
    phase += 2 * M_PI * (1100 - 900 * cos(2 * M_PI * (double)i / RATE)) / RATE;
    return 0.4f * (float)sin(phase);
}

static bool why_is(const char *part) {
    char text[256] = {0};
    voice_box_why((uint8_t *)text, sizeof text - 1);
    return *part ? strstr(text, part) != NULL : !*text;
}

static bool open_pretend(void) { return voice_box_open(NULL, 0, NULL, 0, 1); }

// The stand-in for the real device.

static const char *_Atomic permission, *_Atomic refuses;
static _Atomic(const char *) asks_note;
static _Atomic uint32_t ticket;
static _Atomic int turns, running, begun, health, check_takes_ms, stop_takes_ms;
static _Atomic bool asked_person;
static pthread_t audio;

static void *audio_thread(void *unused) {
    (void)unused;
    uint64_t seed = 7;
    static float in[4096], out[4096];
    for (int i = 0; i < 4096; i++) in[i] = 0.3f;
    while (atomic_load(&running)) {
        size_t n = 1 + dice(&seed) % 4096;
        engine_record(atomic_load(&ticket), in, n);
        engine_play(atomic_load(&ticket), out, n);
        atomic_fetch_add(&turns, 1);
        usleep(500);
    }
    return NULL;
}

static const char *fake_allowed(bool ask) {
    if (ask) atomic_store(&asked_person, true);
    return atomic_load(&permission);
}

static const char *fake_start(uint32_t t, Choice *choice, const char **note) {
    const char *no = atomic_load(&refuses);
    if (no) return no;
    if (*choice->microphone && atomic_load(&asks_note)) *choice->microphone = 0, *note = atomic_load(&asks_note);
    atomic_store(&ticket, t);
    atomic_fetch_add(&begun, 1);
    atomic_store(&running, 1);
    CHECK(!pthread_create(&audio, NULL, audio_thread, NULL));
    return NULL;
}

static void fake_stop(void) {
    usleep((useconds_t)atomic_load(&stop_takes_ms) * 1000);
    if (atomic_exchange(&running, 0)) pthread_join(audio, NULL);
}

static Health fake_check(const Choice *choice, const char **why) {
    (void)choice;
    usleep((useconds_t)atomic_load(&check_takes_ms) * 1000);
    *why = "It gave up.";
    return (Health)atomic_exchange(&health, ALL_WELL);
}

static size_t fake_devices(uint8_t *text, size_t room) { return engine_line(text, room, 0, 1, "a", "b"); }

const Device real_device = {fake_allowed, fake_start, fake_stop, fake_check, fake_devices};

static bool open_fake(const char *microphone) {
    return voice_box_open((const uint8_t *)microphone, strlen(microphone), NULL, 0, 0);
}

// The tests.

static void tone(void) {
    enum { LONG = RATE * 4 };
    static float in[LONG + 4096], out[LONG + 4096];
    for (size_t i = 0; i < LONG + 4096; i++) in[i] = sweep(i);
    size_t sizes[] = {512, 480, 1, 441, 4096, 0};
    for (size_t round = 0; round < sizeof sizes / sizeof *sizes; round++) {
        CHECK(open_pretend());
        uint64_t seed = 99;
        size_t at = 0;
        int packets = 0, longest = 0, bytes = 0;
        uint32_t most = 0;
        // Callbacks of uneven size need the head start that a jitter buffer gives.
        for (int i = 0; !sizes[round] && i < 3; i++) voice_box_silence();
        while (at < LONG) {
            size_t n = sizes[round] ? sizes[round] : 1 + dice(&seed) % 1500;
            voice_box_pretend_turn(in + at, n, out + at, n);
            at += n;
            uint8_t packet[PACKET_MOST];
            int32_t len;
            while ((len = voice_box_take(packet, sizeof packet)) > 0) {
                packets++, bytes += len;
                if (len > longest) longest = len;
                uint32_t ms = voice_box_give(packet, (size_t)len);
                if (ms > most) most = ms;
            }
            CHECK(len == 0);
        }
        float levels[2];
        voice_box_levels(levels, 2);
        CHECK(levels[0] > 0.7f && levels[0] < 1 && levels[1] > 0.7f && levels[1] < 1);
        voice_box_close();
        double best = 0;
        int delay = 0;
        for (int lag = 0; lag < 9600; lag++) {
            double xy = 0, xx = 0, yy = 0;
            for (int i = RATE; i < RATE * 2; i++) xy += in[i] * out[i + lag], xx += in[i] * in[i], yy += out[i + lag] * out[i + lag];
            double alike = xy / sqrt(xx * yy + 1e-12);
            if (alike > best) best = alike, delay = lag;
        }
        printf("tone: callback %4zu%s likeness %.4f delay %.1f ms, %d packets, mean %d, longest %d bytes, most waiting %u ms\n",
               sizes[round], sizes[round] ? "" : " (any)", best, delay / 48.0, packets, bytes / packets, longest, most);
        CHECK(best > 0.95 && delay < 48 * 130 && packets >= 199);
    }
}

static int32_t frame(const float *in, uint8_t packet[PACKET_MOST]) {
    static float out[FRAME];
    voice_box_pretend_turn(in, FRAME, out, FRAME);
    return voice_box_take(packet, PACKET_MOST);
}

static void mute(void) {
    static float loud[FRAME], quiet[FRAME], out[FRAME];
    uint8_t fresh[20][PACKET_MOST], packet[PACKET_MOST];
    int32_t lens[20];
    CHECK(open_pretend());
    for (int i = 0; i < 20; i++) CHECK((lens[i] = frame(quiet, fresh[i])) > 0);
    voice_box_close();

    CHECK(open_pretend());
    for (size_t i = 0; i < 100; i++) {
        for (size_t k = 0; k < FRAME; k++) loud[k] = sweep(i * FRAME + k);
        CHECK(frame(loud, packet) > 0);
    }
    // Recorded, not yet sent.
    voice_box_pretend_turn(loud, FRAME, out, FRAME);
    voice_box_pretend_turn(loud, 700, out, 700);
    voice_box_mute(1);
    CHECK(voice_box_take(packet, sizeof packet) == 0);
    float levels[2];
    for (int i = 0; i < 20; i++) {
        // Every byte is what a box sends that never heard anything.
        CHECK(frame(loud, packet) == lens[i] && !memcmp(packet, fresh[i], (size_t)lens[i]));
        voice_box_levels(levels, 2);
        CHECK(levels[0] == 0);
    }
    // Being muted outlives choosing another microphone.
    CHECK(open_pretend());
    for (int i = 0; i < 20; i++) CHECK(frame(loud, packet) == lens[i] && !memcmp(packet, fresh[i], (size_t)lens[i]));
    voice_box_pretend_turn(loud, 900, out, 900);
    voice_box_mute(0);
    CHECK(voice_box_take(packet, sizeof packet) == 0);
    for (int i = 0; i < 2; i++) CHECK(frame(loud, packet) == lens[i] && !memcmp(packet, fresh[i], (size_t)lens[i]));
    for (int i = 0; i < 3; i++) CHECK(frame(loud, packet) > 0);
    // On and off again while the device fills one long slice: all of that slice is too old.
    static float slice[4096], played[4096];
    for (size_t i = 0; i < 4096; i++) slice[i] = sweep(i);
    voice_box_mute(1);
    voice_box_mute(0);
    voice_box_pretend_turn(slice, 4096, played, 4096);
    for (int i = 0; i < 4; i++) CHECK(voice_box_take(packet, sizeof packet) == lens[i] && !memcmp(packet, fresh[i], (size_t)lens[i]));
    for (int i = 0; i < 3; i++) CHECK(frame(loud, packet) > 0);
    voice_box_levels(levels, 2);
    CHECK(levels[0] > 0.5f);
    voice_box_close();
    printf("mute: 40 packets, each the same bytes as from a box that never heard a sound\n");
}

static void losses(void) {
    static float in[FRAME], out[FRAME], zero[FRAME];
    uint8_t packet[PACKET_MOST];
    int32_t len = 0;
    CHECK(open_pretend());
    // Nothing to conceal with yet.
    CHECK(voice_box_lost() == 20);
    voice_box_pretend_turn(zero, FRAME, out, FRAME);
    CHECK(!memcmp(out, zero, sizeof out));
    while (voice_box_take(packet, sizeof packet) > 0) {}
    for (size_t i = 0; i < 50; i++) {
        for (size_t k = 0; k < FRAME; k++) in[k] = sweep(i * FRAME + k);
        voice_box_pretend_turn(in, FRAME, out, FRAME);
        CHECK((len = voice_box_take(packet, sizeof packet)) > 0);
        voice_box_give(packet, (size_t)len);
    }
    voice_box_pretend_turn(in, 0, out, FRAME);
    double before = loudness(out, FRAME);
    printf("lost: before %.3f, then", before);
    for (int i = 0; i < 8; i++) {
        if (i % 2) voice_box_lost();
        else voice_box_give((const uint8_t *)"\xff\xff\xff", 3);
        voice_box_pretend_turn(in, 0, out, FRAME);
        double now = loudness(out, FRAME);
        printf(" %.3f", now);
        CHECK(i < 5 ? now < before && now > 0 : now == 0);
        before = now;
    }
    voice_box_give(packet, (size_t)len);
    voice_box_pretend_turn(in, 0, out, FRAME);
    CHECK(loudness(out, FRAME) > 0.1 && fabsf(out[0]) < 0.01f);
    voice_box_silence();
    voice_box_pretend_turn(in, 0, out, FRAME);
    CHECK(loudness(out, FRAME) == 0);
    // One byte is what others send while nobody speaks. It is no loss, so the decoder itself lets it fade to a faint hiss.
    voice_box_silence();
    voice_box_pretend_turn(in, 0, out, FRAME);
    for (int i = 0; i < 3; i++) voice_box_give(packet, (size_t)len);
    for (int i = 0; i < 3; i++) voice_box_pretend_turn(in, 0, out, FRAME);
    uint8_t one = packet[0] & 0xfc;
    double hiss = 0;
    printf("\none byte:");
    for (int i = 0; i < 100; i++) {
        voice_box_give(&one, 1);
        voice_box_pretend_turn(in, 0, out, FRAME);
        hiss = loudness(out, FRAME);
        if (i % 20 == 0) printf(" %.4f", hiss);
    }
    CHECK(hiss > 0 && hiss < 0.001);
    // The speaker never holds more than 200 ms.
    for (int i = 0; i < 50; i++) CHECK(voice_box_silence() <= 200);
    voice_box_close();
    CHECK(voice_box_give(packet, (size_t)len) == 0);
    printf("\n");
}

static void late(void) {
    static float in[4096], out[4096];
    uint8_t packet[PACKET_MOST];
    CHECK(open_pretend());
    for (int i = 0; i < 100; i++) voice_box_pretend_turn(in, 4096, out, 4096);
    int packets = 0;
    while (voice_box_take(packet, sizeof packet) > 0) packets++;
    CHECK(packets == 2);
    voice_box_close();
    // Hiss is the hardest to pack.
    CHECK(open_pretend());
    uint64_t seed = 5;
    int32_t longest = 0;
    for (int i = 0; i < 500; i++) {
        for (int k = 0; k < FRAME; k++) in[k] = (float)(dice(&seed) % 20001) / 1e4f - 1;
        if (i == 100) in[3] = NAN, in[4] = INFINITY;
        int32_t len = frame(in, packet);
        CHECK(len > 0);
        if (len > longest) longest = len;
    }
    voice_box_close();
    printf("late: 2 packets after a long stall; hiss at full loudness needs at most %d bytes\n", longest);
}

static void fuzz(long rounds) {
    static float in[FRAME], out[FRAME];
    CHECK(open_pretend());
    uint64_t seed = 0x9e3779b97f4a7c15;
    long heard = 0;
    double loudest = 0;
    for (long i = 0; i < rounds; i++) {
        size_t len = (size_t)i % 1201;
        // Its own block of just this size, so that reading past the end is seen.
        uint8_t *packet = malloc(len ? len : 1);
        for (size_t k = 0; k < len; k++) packet[k] = (uint8_t)(dice(&seed) >> 24);
        // Half of them say that they are 20 ms long, and so get as far as the decoder.
        if (len && i % 2) packet[0] = (uint8_t)((packet[0] & 7 & ~3) | (int[]){1, 5, 9, 13, 15, 19, 23, 27, 31}[dice(&seed) % 9] << 3);
        voice_box_give(packet, len);
        free(packet);
        voice_box_pretend_turn(in, 0, out, FRAME);
        for (int k = 0; k < FRAME; k++) CHECK(out[k] >= -1 && out[k] <= 1);
        double now = loudness(out, FRAME);
        if (now > 0) heard++;
        if (now > loudest) loudest = now;
        if (i % 1000 == 0) CHECK(voice_box_take((uint8_t[PACKET_MOST]){0}, PACKET_MOST) == 0);
    }
    // And it still plays what is good.
    uint8_t packet[PACKET_MOST];
    for (size_t i = 0; i < 20; i++) {
        for (size_t k = 0; k < FRAME; k++) in[k] = sweep(i * FRAME + k);
        int32_t len = frame(in, packet);
        CHECK(len > 0);
        voice_box_give(packet, (size_t)len);
        voice_box_pretend_turn(in, 0, out, FRAME);
    }
    CHECK(loudness(out, FRAME) > 0.2);
    voice_box_close();
    printf("fuzz: %ld packets, %ld made a sound, loudest %.2f\n", rounds, heard, loudest);
}

static void dead_mans_switch(void) {
    uint8_t packet[PACKET_MOST];
    CHECK(open_fake(""));
    for (int i = 0; i < 25; i++) voice_box_take(packet, sizeof packet), usleep(100000);
    CHECK(atomic_load(&running));
    voice_box_take(packet, sizeof packet);
    double from = seconds();
    while (atomic_load(&running) && seconds() - from < 5) usleep(10000);
    double took = seconds() - from;
    CHECK(took > 1.9 && took < 2.4);
    usleep(50000);
    int before = atomic_load(&turns);
    usleep(50000);
    CHECK(atomic_load(&turns) == before && why_is("2 seconds") && voice_box_take(packet, sizeof packet) == -1);
    // When even the keeper is stuck, the late one itself does not go on.
    CHECK(open_fake("") && why_is(""));
    atomic_store(&check_takes_ms, 2600);
    usleep(2300000);
    CHECK(atomic_load(&running));
    CHECK(voice_box_take(packet, sizeof packet) == -1 && !atomic_load(&running) && why_is("2 seconds"));
    atomic_store(&check_takes_ms, 0);
    printf("switch: closed %.2f s after the last take, and at once for a take that came after 2.3 s\n", took);
}

static void *open_later(void *result) {
    *(int *)result = open_fake("");
    return NULL;
}

static void troubles(void) {
    uint8_t packet[PACKET_MOST], text[64];
    atomic_store(&permission, NOT_ALLOWED);
    atomic_store(&asked_person, false);
    CHECK(voice_box_devices(0, text, sizeof text) == 7 && !atomic_load(&asked_person) && why_is("does not let"));
    CHECK(!open_fake("") && atomic_load(&asked_person) && why_is("does not let") && !atomic_load(&running));

    // Hanging up while the system still asks: nothing opens, not even after a late yes.
    atomic_store(&permission, STILL_ASKING);
    pthread_t thread;
    int opened = 1, before = atomic_load(&begun);
    CHECK(!pthread_create(&thread, NULL, open_later, &opened));
    usleep(250000);
    voice_box_close();
    atomic_store(&permission, NULL);
    pthread_join(thread, NULL);
    CHECK(!opened && atomic_load(&begun) == before && why_is("before it was open"));

    atomic_store(&refuses, "There is no microphone.");
    CHECK(!open_fake("") && why_is("no microphone") && voice_box_take(packet, sizeof packet) == -1);
    atomic_store(&refuses, NULL);

    // The chosen microphone goes away: said, and it goes on.
    CHECK(open_fake("headset") && why_is(""));
    atomic_store(&asks_note, "The chosen microphone is not there.");
    atomic_store(&health, START_AGAIN);
    for (int i = 0; i < 5; i++) usleep(100000), CHECK(voice_box_take(packet, sizeof packet) >= 0);
    CHECK(atomic_load(&running) && atomic_load(&begun) == before + 2 && why_is("is not there") && voice_box_gone() == 1);
    atomic_store(&asks_note, NULL);

    // Chosen anew, nothing is gone. A callback of an older device finds the door shut.
    CHECK(open_fake("") && !voice_box_gone());
    uint32_t now = atomic_load(&ticket);
    CHECK(engine_enter(now) && !engine_enter(now - 1) && !engine_enter(0));
    engine_leave();
    // No device at all any more.
    atomic_store(&refuses, "There is no microphone.");
    atomic_store(&health, START_AGAIN);
    usleep(400000);
    CHECK(!atomic_load(&running) && voice_box_take(packet, sizeof packet) == -1 && why_is("no microphone"));
    atomic_store(&refuses, NULL);

    // The reason is there as soon as the box says that it is closed, also when the device is slow to stop.
    CHECK(open_fake(""));
    atomic_store(&stop_takes_ms, 300);
    atomic_store(&health, GIVE_UP);
    while (voice_box_take(packet, sizeof packet) >= 0) usleep(1000);
    CHECK(atomic_load(&running) && why_is("gave up"));
    voice_box_close();
    CHECK(!atomic_load(&running));
    atomic_store(&stop_takes_ms, 0);

    CHECK(open_fake(""));
    engine_shut("The computer went to sleep.");
    CHECK(!atomic_load(&running) && why_is("sleep"));
    voice_box_close();
    voice_box_close();
    CHECK(why_is("sleep"));

    char line[64] = {0};
    size_t n = engine_line((uint8_t *)line, sizeof line, 0, 5, "id", "a\tb\nc");
    CHECK(!strcmp(line, "05\tid\ta b c\n") && n == 12);
    CHECK(engine_line((uint8_t *)line, 20, n, 5, "id", "long") == n);
    // An id of any length is taken, and fits nothing.
    static uint8_t endless[5000] = {'x'};
    CHECK(voice_box_open(endless, sizeof endless, endless, 255, 1));
    voice_box_close();
    printf("troubles: permission, no device, device gone, sleep, all said in words\n");
}

// Everybody at once.

static _Atomic int go_on;

static void *worker(void *unused) {
    (void)unused;
    uint8_t packet[PACKET_MOST];
    long packets = 0;
    while (atomic_load(&go_on)) {
        int32_t len = voice_box_take(packet, sizeof packet);
        if (len > 0) packets++, voice_box_give(packet, (size_t)len), voice_box_lost();
        else usleep(300);
    }
    return (void *)packets;
}

static void *onlooker(void *unused) {
    (void)unused;
    float levels[2];
    uint8_t text[512];
    for (int i = 0; atomic_load(&go_on); i++) {
        voice_box_levels(levels, 2);
        voice_box_why(text, sizeof text);
        voice_box_devices(0, text, sizeof text);
        voice_box_silence();
        voice_box_mute(i / 20 % 2);
        usleep(1000);
    }
    return NULL;
}

static void *opener(void *unused) {
    (void)unused;
    uint64_t seed = 3;
    while (atomic_load(&go_on)) {
        open_fake("");
        usleep(dice(&seed) % 60000);
        if (dice(&seed) % 4 == 0) atomic_store(&health, START_AGAIN);
        if (dice(&seed) % 2) voice_box_close();
    }
    return NULL;
}

static void crowd(int lasts) {
    pthread_t all[5];
    void *(*what[5])(void *) = {worker, onlooker, opener, opener, worker};
    void *packets[5];
    int before = atomic_load(&begun);
    atomic_store(&go_on, 1);
    for (int i = 0; i < 5; i++) CHECK(!pthread_create(&all[i], NULL, what[i], NULL));
    sleep((unsigned)lasts);
    atomic_store(&go_on, 0);
    for (int i = 0; i < 5; i++) pthread_join(all[i], &packets[i]);
    voice_box_close();
    voice_box_mute(0);
    CHECK(!atomic_load(&running));
    printf("crowd: %d s, %d starts, %ld packets\n", lasts, atomic_load(&begun) - before, (long)packets[0] + (long)packets[4]);
}

typedef struct {
    size_t bytes;
    natural_t ports, threads;
    int files;
} Held;

static Held held(void) {
    Held h = {0};
    malloc_statistics_t m;
    malloc_zone_statistics(NULL, &m);
    h.bytes = m.size_in_use;
    mach_port_name_array_t names;
    mach_port_type_array_t types;
    mach_msg_type_number_t n, k;
    CHECK(!mach_port_names(mach_task_self(), &names, &n, &types, &k));
    h.ports = n;
    vm_deallocate(mach_task_self(), (vm_address_t)names, n * sizeof *names);
    vm_deallocate(mach_task_self(), (vm_address_t)types, k * sizeof *types);
    struct proc_taskinfo info;
    CHECK(proc_pidinfo(getpid(), PROC_PIDTASKINFO, 0, &info, sizeof info) > 0);
    h.threads = (natural_t)info.pti_threadnum;
    h.files = proc_pidinfo(getpid(), PROC_PIDLISTFDS, 0, NULL, 0) / (int)PROC_PIDLISTFD_SIZE;
    return h;
}

static void leaks(int rounds) {
    static float in[FRAME] = {0.1f}, out[FRAME];
    uint8_t packet[PACKET_MOST];
    Held before = {0};
    for (int i = 0; i < rounds + 200; i++) {
        if (i == 200) before = held();
        CHECK(open_pretend());
        voice_box_pretend_turn(in, FRAME, out, FRAME);
        int32_t len = voice_box_take(packet, sizeof packet);
        CHECK(len > 0);
        voice_box_give(packet, (size_t)len);
        voice_box_close();
        voice_box_close();
    }
    Held after = held();
    printf("leaks: %d times opened and closed: memory %+ld bytes, ports %+d, threads %+d, files %+d\n", rounds,
           (long)after.bytes - (long)before.bytes, (int)after.ports - (int)before.ports,
           (int)after.threads - (int)before.threads, after.files - before.files);
    CHECK(after.bytes < before.bytes + 100000 && after.ports < before.ports + 10 && after.threads <= before.threads &&
          after.files <= before.files);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *what = argc > 1 ? argv[1] : "";
    long n = argc > 2 ? atol(argv[2]) : 0;
    if (!strcmp(what, "sound")) tone(), mute(), losses(), late();
    else if (!strcmp(what, "fuzz")) fuzz(n);
    else if (!strcmp(what, "troubles")) dead_mans_switch(), troubles();
    else if (!strcmp(what, "crowd")) crowd((int)n);
    else if (!strcmp(what, "leaks")) leaks((int)n);
    else return 2;
    return 0;
}
