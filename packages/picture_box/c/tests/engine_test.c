// Tests of the picture box with made-up pictures. Nothing here can reach a camera or a screen.
#include "../engine.h"
#include <libproc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CHECK(yes) ((yes) ? (void)0 : (fprintf(stderr, "line %d: %s\n", __LINE__, #yes), exit(1)))

enum { ROOM = 1 << 20, PLAY = 8 };

static double seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static uint64_t dice(uint64_t *seed) {
    *seed ^= *seed << 13, *seed ^= *seed >> 7, *seed ^= *seed << 17;
    return *seed;
}

static uint8_t *made(uint32_t w, uint32_t h, uint64_t n) {
    uint8_t *p = malloc((size_t)w * h * 4);
    picture_box_pattern(w, h, n, p, (size_t)w * h * 4);
    return p;
}

// Exactly as long as it is, so that the sanitizer sees one byte too far.
typedef struct {
    uint8_t *bytes;
    size_t len;
    bool key;
    uint64_t at_ms;
} Wire;

static bool next(int32_t e, Wire *out) {
    PictureBoxEncoded about;
    for (double until = seconds() + 2; !picture_box_next_encoded(e, &about); usleep(100))
        if (seconds() > until) return false;
    *out = (Wire){malloc(about.len), about.len, about.key, about.at_ms};
    CHECK(picture_box_take_encoded(e, out->bytes, out->len));
    return true;
}

static Wire encode(int32_t e, uint32_t w, uint32_t h, uint64_t n, uint64_t at_ms, bool key) {
    uint8_t *p = made(w, h, n);
    Wire wire = {0};
    CHECK(picture_box_encode(e, p, (size_t)w * h * 4, at_ms, key));
    CHECK(next(e, &wire) && wire.at_ms == at_ms);
    free(p);
    return wire;
}

// The number of the picture that waits there, or -1.
static int32_t look(int32_t d, uint32_t w, uint32_t h) {
    PictureBoxSize size;
    if (!picture_box_next_picture(d, &size)) return -1;
    CHECK(size.w == w && size.h == h);
    size_t len = (size_t)w * h * 4;
    uint8_t *p = malloc(len);
    CHECK(!picture_box_take_picture(d, p, len - 4) && picture_box_take_picture(d, p, len));
    CHECK(!picture_box_next_picture(d, &size) && !picture_box_take_picture(d, p, len));
    for (size_t i = 3; i < len; i += 4) CHECK(p[i] == 255);
    int32_t n = picture_box_pattern_number(w, h, p, len);
    free(p);
    return n;
}

static int32_t give(int32_t d, Wire w) { return picture_box_decode(d, w.bytes, w.len); }

static int32_t open_encoder(uint32_t w, uint32_t h, uint32_t kbit) {
    int32_t e = picture_box_open_encoder(w, h, 30, kbit);
    CHECK(e > 0);
    return e;
}

static int32_t open_decoder(void) {
    int32_t d = picture_box_open_decoder();
    CHECK(d > 0);
    return d;
}

// Only what was agreed, in the order that was agreed, always with four bytes before it.
static void check_wire(Wire w) {
    int kinds[SLICES_MOST + 3], n = 0;
    CHECK(w.len > 5 && w.len <= 900000 && !memcmp(w.bytes, (uint8_t[]){0, 0, 0, 1}, 4));
    for (size_t i = 0; i + 4 < w.len; i++) {
        if (w.bytes[i] || w.bytes[i + 1] || w.bytes[i + 2] != 1) continue;
        CHECK(i && !w.bytes[i - 1] && n < SLICES_MOST + 3);
        kinds[n++] = w.bytes[i + 3] & 31;
    }
    if (w.key) CHECK(n >= 3 && kinds[0] == 7 && kinds[1] == 8 && w.bytes[5] == 66 && w.bytes[6] & 0x40);
    for (int i = w.key ? 2 : 0; i < n; i++) CHECK(kinds[i] == (w.key ? 5 : 1));
}

static double unlike(uint32_t w, uint32_t h, uint64_t n, int32_t d) {
    size_t len = (size_t)w * h * 4;
    uint8_t *a = made(w, h, n), *b = malloc(len);
    CHECK(picture_box_take_picture(d, b, len));
    CHECK(picture_box_pattern_number(w, h, b, len) == (int32_t)n);
    double sum = 0;
    for (size_t i = 0; i < len; i++) sum += abs(a[i] - b[i]);
    free(a);
    free(b);
    return sum / (double)len * 4 / 3;
}

static void there_and_back(uint32_t w, uint32_t h, uint32_t kbit) {
    int32_t e = open_encoder(w, h, kbit), d = open_decoder();
    double worst = 0;
    for (uint64_t i = 0; i < 40; i++) {
        Wire wire = encode(e, w, h, i, 5000 + i * 33, i == 17);
        check_wire(wire);
        CHECK(wire.key == (i == 0 || i == 17));
        PictureBoxEncoded none;
        CHECK(!picture_box_next_encoded(e, &none));
        CHECK(give(d, wire) == PICTURE_BOX_PICTURE);
        worst = fmax(worst, unlike(w, h, i, d));
        free(wire.bytes);
    }
    printf("%u x %u%s: 40 pictures recognised, on average at most %.1f of 255 off\n", w, h, engine_software ? " without hardware" : "", worst);
    CHECK(worst < 8);
    picture_box_close_encoder(e);
    picture_box_close_decoder(d);
}

static void lost_and_found(void) {
    int32_t e = open_encoder(640, 360, 1000), d = open_decoder(), late = open_decoder();
    Wire w[30];
    for (uint64_t i = 0; i < 30; i++) w[i] = encode(e, 640, 360, i, i * 33, i == 10 || i == 20);
    // From the middle.
    for (int i = 5; i < 12; i++) CHECK(give(late, w[i]) == (i < 10 ? PICTURE_BOX_NEEDS_KEY : PICTURE_BOX_PICTURE));
    CHECK(look(late, 640, 360) == 11);
    // One lost, one doubled, and one damaged: nothing wrong is ever shown.
    for (int i = 0; i < 10; i++)
        if (i != 4) CHECK(give(d, w[i]) == (i < 4 ? PICTURE_BOX_PICTURE : PICTURE_BOX_NEEDS_KEY));
    CHECK(look(d, 640, 360) == 3 && look(d, 640, 360) == -1);
    CHECK(give(d, w[10]) == PICTURE_BOX_PICTURE && give(d, w[11]) == PICTURE_BOX_PICTURE);
    CHECK(give(d, w[11]) == PICTURE_BOX_NEEDS_KEY && give(d, w[12]) == PICTURE_BOX_NEEDS_KEY);
    CHECK(give(d, w[20]) == PICTURE_BOX_PICTURE && picture_box_decode(d, w[21].bytes + 1, w[21].len - 1) == PICTURE_BOX_PICTURE);
    CHECK(picture_box_decode(d, w[22].bytes + 3, w[22].len - 3) == PICTURE_BOX_BAD);
    CHECK(give(d, w[23]) == PICTURE_BOX_NEEDS_KEY && look(d, 640, 360) == 21);
    // A keyframe without what comes before it is none.
    size_t at = 4;
    while (memcmp(w[20].bytes + at, (uint8_t[]){0, 0, 1, 0x25}, 4)) at++;
    CHECK(picture_box_decode(d, w[20].bytes + at - 1, w[20].len - at + 1) == PICTURE_BOX_NEEDS_KEY);
    CHECK(give(d, w[20]) == PICTURE_BOX_PICTURE && look(d, 640, 360) == 20);
    for (int i = 0; i < 30; i++) free(w[i].bytes);
    picture_box_close_encoder(e);
    picture_box_close_decoder(d);
    picture_box_close_decoder(late);
}

static void sizes(void) {
    static const uint32_t size[4][2] = {{640, 360}, {1280, 720}, {180, 320}, {1920, 1088}};
    int32_t d = open_decoder();
    Wire w[4][2];
    for (int s = 0; s < 4; s++) {
        int32_t e = open_encoder(size[s][0], size[s][1], 2000);
        for (uint64_t i = 0; i < 2; i++) w[s][i] = encode(e, size[s][0], size[s][1], (uint64_t)s * 10 + i, i * 33, false);
        picture_box_close_encoder(e);
    }
    for (int s = 0; s < 4; s++) {
        CHECK(give(d, w[s][0]) == PICTURE_BOX_PICTURE);
        if (s % 2) CHECK(look(d, size[s][0], size[s][1]) == s * 10);
        // What belongs to another size does not follow.
        CHECK(give(d, w[s][1]) == PICTURE_BOX_PICTURE && look(d, size[s][0], size[s][1]) == s * 10 + 1);
    }
    // Another size with every keyframe. Now and then a change is let through. Until then the size that there
    // is goes on being shown, and every picture is whole.
    int changes = 0, last = -1, held = 0;
    double from = seconds();
    for (int i = 0; seconds() - from < 3; i++) {
        int s = i % 2, what = give(d, w[s][0]);
        if (what == PICTURE_BOX_PICTURE) {
            CHECK(look(d, size[s][0], size[s][1]) == s * 10);
            changes += s != last;
            last = s;
        } else {
            CHECK(what == PICTURE_BOX_NEEDS_KEY && look(d, 0, 0) == -1);
            held++;
        }
        usleep(1000);
    }
    printf("a new size with every keyframe for 3 s: %d changes, %d refused\n", changes, held);
    CHECK(changes >= 8 && changes <= 17 && held > 500);
    usleep(1100000);
    CHECK(give(d, w[2][0]) == PICTURE_BOX_PICTURE && look(d, 180, 320) == 20);
    for (int s = 0; s < 4; s++) free(w[s][0].bytes), free(w[s][1].bytes);
    picture_box_close_decoder(d);
}

static void handles(void) {
    int32_t e[SLOTS], d[SLOTS];
    PictureBoxEncoded about;
    PictureBoxSize size;
    uint8_t *p = made(64, 64, 1);
    for (int i = 0; i < SLOTS; i++) e[i] = open_encoder(64, 64, 100), d[i] = open_decoder();
    CHECK(picture_box_open_encoder(64, 64, 30, 100) == PICTURE_BOX_TOO_MANY && picture_box_open_decoder() == PICTURE_BOX_TOO_MANY);
    for (int i = 0; i < SLOTS; i++) picture_box_close_encoder(e[i]), picture_box_close_decoder(d[i]);
    int32_t e2 = open_encoder(64, 64, 100), d2 = open_decoder();
    int32_t none[] = {e[0], d[0], e[3], d[3], 0, -1, INT32_MIN, INT32_MAX, 1, 3};
    for (size_t i = 0; i < sizeof none / sizeof *none; i++) {
        CHECK(none[i] != e2 && none[i] != d2);
        CHECK(!picture_box_encode(none[i], p, 64 * 64 * 4, 1, 1) && !picture_box_next_encoded(none[i], &about));
        CHECK(!picture_box_take_encoded(none[i], p, 64) && !picture_box_set_rate(none[i], 100));
        CHECK(picture_box_decode(none[i], p, 64) == PICTURE_BOX_BAD && !picture_box_next_picture(none[i], &size));
        CHECK(!picture_box_take_picture(none[i], p, 64));
        picture_box_close_encoder(none[i]);
        picture_box_close_decoder(none[i]);
    }
    Wire w = encode(e2, 64, 64, 5, 1, false);
    CHECK(give(d2, w) == PICTURE_BOX_PICTURE);
    free(w.bytes);
    // Not later, not whole, and more than three at once.
    CHECK(!picture_box_encode(e2, p, 64 * 64 * 4, 1, 0) && !picture_box_encode(e2, p, 64 * 64 * 4 - 1, 9, 0));
    CHECK(!picture_box_encode(e2, p, 0, 9, 0) && !picture_box_encode(e2, p, 64 * 64 * 4, UINT64_MAX, 0));
    for (uint64_t i = 0; i < 6; i++) CHECK(picture_box_encode(e2, p, 64 * 64 * 4, 100 + i * 33, i == 5) == (i < 3));
    for (int i = 0; i < 3; i++) {
        CHECK(next(e2, &w) && !w.key);
        free(w.bytes);
    }
    // The keyframe that was asked for with a picture that was not taken.
    w = encode(e2, 64, 64, 6, 900, false);
    CHECK(w.key);
    free(w.bytes);
    // And one with a picture that was not whole.
    CHECK(!picture_box_encode(e2, p, 64, 910, 1));
    w = encode(e2, 64, 64, 7, 950, false);
    CHECK(w.key);
    free(w.bytes);
    CHECK(picture_box_set_rate(e2, 200) && !picture_box_set_rate(e2, 49) && !picture_box_set_rate(e2, 20001));
    uint32_t wrong[][4] = {{14, 64, 30, 100}, {64, 14, 30, 100}, {1922, 64, 30, 100}, {64, 1090, 30, 100}, {65, 64, 30, 100}, {64, 65, 30, 100},
                           {0, 0, 30, 100}, {UINT32_MAX, 64, 30, 100}, {64, 64, 0, 100}, {64, 64, 61, 100}, {64, 64, 30, 49}, {64, 64, 30, UINT32_MAX}};
    for (int i = 0; i < 12; i++)
        CHECK(picture_box_open_encoder(wrong[i][0], wrong[i][1], wrong[i][2], wrong[i][3]) == (i < 8 ? PICTURE_BOX_WRONG_SIZE : PICTURE_BOX_WRONG_RATE));
    picture_box_close_encoder(e2);
    picture_box_close_decoder(d2);
    free(p);
}

// What a camera would hand over: not our own buffer, and in another form.
static void from_outside(void) {
    int32_t e = open_encoder(640, 360, 1000), d = open_decoder();
    CVPixelBufferRef b;
    CHECK(!CVPixelBufferCreate(NULL, 640, 360, kCVPixelFormatType_32BGRA, NULL, &b) && !CVPixelBufferLockBaseAddress(b, 0));
    uint8_t *p = made(640, 360, 77), *to = CVPixelBufferGetBaseAddress(b);
    for (size_t y = 0; y < 360; y++)
        for (size_t x = 0; x < 640; x++) {
            uint8_t *out = to + y * CVPixelBufferGetBytesPerRow(b) + x * 4, *in = p + (y * 640 + x) * 4;
            out[0] = in[2], out[1] = in[1], out[2] = in[0], out[3] = 255;
        }
    CVPixelBufferUnlockBaseAddress(b, 0);
    CHECK(engine_encode(e, b, 1, false));
    Wire w;
    CHECK(next(e, &w));
    check_wire(w);
    CHECK(give(d, w) == PICTURE_BOX_PICTURE && unlike(640, 360, 77, d) < 12);
    free(w.bytes);
    picture_box_close_encoder(e);
    CHECK(!engine_encode(e, b, 2, false));
    e = open_encoder(320, 180, 1000);
    CHECK(!engine_encode(e, b, 1, false));
    picture_box_close_encoder(e);
    picture_box_close_decoder(d);
    CVPixelBufferRelease(b);
    free(p);
}

// Grey with so much of noise in it, up to 255, which is the worst there is.
static void noise(uint8_t *p, size_t len, uint8_t amount, uint64_t *seed) {
    for (size_t i = 0; i + 8 <= len; i += 8) {
        uint64_t r = dice(seed);
        for (size_t k = 0; k < 8; k++) p[i + k] = (uint8_t)(128 - amount / 2 + (r >> 8 * k & 255) * amount / 255);
    }
}

static void rate(uint32_t w, uint32_t h, uint8_t amount, uint32_t kbit, int secs, uint32_t then_kbit) {
    int32_t e = open_encoder(w, h, kbit);
    size_t len = (size_t)w * h * 4, all = 0, late = 0, largest = 0;
    uint8_t *p = malloc(len);
    uint64_t seed = 3;
    int held = 0, dropped = 0, n = secs * 30;
    for (int i = 0; i < n; i++) {
        if (i == n / 2 && then_kbit) CHECK(picture_box_set_rate(e, then_kbit));
        noise(p, len, amount, &seed);
        Wire wire;
        if (!picture_box_encode(e, p, len, (uint64_t)i * 1000 / 30, 0)) held++;
        else if (!next(e, &wire)) dropped++;
        else {
            if (wire.len > largest) largest = wire.len;
            all += wire.len;
            if (i >= n / 2 + 30) late += wire.len;
            free(wire.bytes);
        }
    }
    uint32_t last = then_kbit ? then_kbit : kbit;
    double got = (double)all * 8 / 1000 / secs, then = (double)late * 8 / 1000 / (secs / 2.0 - 1);
    printf("noise of %u at %u x %u%s for %u and then %u kbit/s: %.0f in all, %.0f at last; the largest %zu bytes, %d of %d held back, %d dropped\n", amount,
           w, h, engine_software ? " without hardware" : "", kbit, last, got, then, largest, held, n, dropped);
    // Never more than half as much again, but for what comes in the first second and the picture that was too much.
    CHECK(all <= (size_t)(kbit > last ? kbit : last) * 125 * 3 / 2 * (size_t)(secs + 1) + largest && largest <= 900000);
    CHECK(amount == 255 || (then < last * (engine_software ? 1.6 : 1.1) && !dropped));
    free(p);
    picture_box_close_encoder(e);
}

// 25 s of pictures that jump to something else each second.
static void keys_by_the_clock(void) {
    int32_t e = open_encoder(320, 180, 300);
    int64_t before = -1;
    for (uint64_t i = 0; i < 250; i++) {
        uint8_t *p = made(320, 180, i / 10 * 997 + i);
        CHECK(picture_box_encode(e, p, 320 * 180 * 4, i * 100, 0));
        free(p);
        Wire w;
        CHECK(next(e, &w));
        if (w.key) {
            CHECK(before < 0 || (int64_t)w.at_ms - before >= 10000);
            before = (int64_t)w.at_ms;
        }
        free(w.bytes);
    }
    CHECK(before == 20000);
    picture_box_close_encoder(e);
}

// Built with a limit of 3000 bytes. What is too large never comes out, and neither does what builds on it.
static void too_large(void) {
    size_t len = 640 * 360 * 4;
    uint8_t *p = malloc(len);
    uint64_t seed = 5;
    int32_t e = open_encoder(640, 360, 8000), d = open_decoder();
    PictureBoxEncoded about;
    for (uint64_t i = 0; i < 6; i++) {
        noise(p, len, 255, &seed);
        CHECK(picture_box_encode(e, p, len, i * 33, 0));
        usleep(60000);
        CHECK(!picture_box_next_encoded(e, &about));
    }
    memset(p, 90, len);
    Wire w;
    CHECK(picture_box_encode(e, p, len, 1000, 0) && next(e, &w) && w.key && w.len <= 3000);
    CHECK(give(d, w) == PICTURE_BOX_PICTURE);
    free(w.bytes);
    // In the middle: the one that is too large is gone, so the next is a keyframe.
    noise(p, len, 255, &seed);
    CHECK(picture_box_encode(e, p, len, 1033, 0));
    usleep(60000);
    memset(p, 90, len);
    CHECK(picture_box_encode(e, p, len, 1066, 0) && next(e, &w) && w.key && w.at_ms == 1066 && give(d, w) == PICTURE_BOX_PICTURE);
    free(w.bytes);
    picture_box_close_encoder(e);
    picture_box_close_decoder(d);
    free(p);
}

// The parser alone, with streams written bit by bit.

typedef struct {
    uint8_t at[400];
    size_t bits;
} Writer;

static void bits(Writer *w, uint32_t value, unsigned n) {
    while (n--) w->at[w->bits / 8] |= (uint8_t)((value >> n & 1) << (7 - w->bits % 8)), w->bits++;
}

static void number(Writer *w, uint32_t value) {
    unsigned n = 0;
    while ((uint64_t)(value + 1ull) >> (n + 1)) n++;
    bits(w, 0, n);
    bits(w, (uint32_t)(value + 1ull), n + 1);
}

typedef struct {
    uint8_t at[4000];
    size_t len;
} Bytes;

static void piece(Bytes *b, uint8_t name, const uint8_t *body, size_t len, int start) {
    size_t zeros = 0;
    for (int i = 0; i < start - 1; i++) b->at[b->len++] = 0;
    b->at[b->len++] = 1;
    b->at[b->len++] = name;
    for (size_t i = 0; i < len; i++) {
        if (zeros >= 2 && body[i] <= 3) b->at[b->len++] = 3, zeros = 0;
        b->at[b->len++] = body[i];
        zeros = body[i] ? 0 : zeros + 1;
    }
}

typedef struct {
    uint32_t profile, id, frame_num, order, across, down, whole, cut[4];
} Shape;

static void add_sps(Bytes *b, Shape s) {
    Writer w = {0};
    bits(&w, s.profile, 8);
    bits(&w, 0xc01f, 16);
    number(&w, s.id);
    if (s.profile >= 100) number(&w, 1), number(&w, 0), number(&w, 0), bits(&w, 0, 2);
    number(&w, s.frame_num);
    number(&w, s.order);
    if (s.order == 0) number(&w, 4);
    if (s.order == 1) {
        bits(&w, 1, 1);
        number(&w, 65535), number(&w, 0x7fffffff), number(&w, 4);
        for (int i = 0; i < 4; i++) number(&w, 3);
    }
    number(&w, 1);
    bits(&w, 0, 1);
    number(&w, s.across - 1);
    number(&w, s.down - 1);
    bits(&w, s.whole, 1);
    bits(&w, 1, 1);
    bits(&w, s.cut[0] || s.cut[1] || s.cut[2] || s.cut[3], 1);
    if (s.cut[0] || s.cut[1] || s.cut[2] || s.cut[3])
        for (int i = 0; i < 4; i++) number(&w, s.cut[i]);
    bits(&w, 1, 2);
    piece(b, 0x27, w.at, (w.bits + 7) / 8, 4);
}

static void add_pps(Bytes *b, uint32_t sps, uint32_t arithmetic, uint32_t groups) {
    Writer w = {0};
    number(&w, 0), number(&w, sps), bits(&w, arithmetic, 1), bits(&w, 0, 1), number(&w, groups), bits(&w, 0xff, 8);
    piece(b, 0x28, w.at, (w.bits + 7) / 8, 3);
}

static void add_slice(Bytes *b, uint8_t name, uint32_t first, uint32_t kind, uint32_t frame_num) {
    Writer w = {0};
    number(&w, first), number(&w, kind), number(&w, 0), bits(&w, frame_num, 4), bits(&w, 0xabc, 24);
    piece(b, name, w.at, (w.bits + 7) / 8, 3);
}

static const Shape plain_shape = {66, 0, 0, 2, 40, 23, 1, {0, 0, 0, 4}};

static Bytes keyframe(Shape s) {
    Bytes b = {.len = 0};
    add_sps(&b, s);
    add_pps(&b, s.id, 0, 0);
    add_slice(&b, 0x25, 0, 7, 0);
    return b;
}

static bool reads(const Bytes *b, Message *m) {
    static const Sps none;
    uint8_t *exact = malloc(b->len);
    memcpy(exact, b->at, b->len);
    bool yes = parse_message(exact, b->len, &none, m);
    free(exact);
    return yes;
}

static bool shape_is(Shape s, uint32_t w, uint32_t h) {
    Message m;
    Bytes b = keyframe(s);
    bool yes = reads(&b, &m);
    CHECK(!yes || (m.key && m.slices == 1 && m.parameters == 2));
    return w ? yes && m.sps.w == w && m.sps.h == h : !yes;
}

#define SHAPE(...) ({ Shape s = plain_shape; __VA_ARGS__; s; })

static void parser(void) {
    CHECK(shape_is(plain_shape, 640, 360));
    CHECK(shape_is(SHAPE(s.across = 120, s.down = 68, s.cut[3] = 0), 1920, 1088));
    CHECK(shape_is(SHAPE(s.across = 1, s.down = 1, s.cut[3] = 0), 16, 16));
    CHECK(shape_is(SHAPE(s.order = 0), 640, 360) && shape_is(SHAPE(s.order = 1, s.frame_num = 12, s.id = 31), 640, 360));
    CHECK(shape_is(SHAPE(s.cut[0] = 4, s.cut[1] = 4), 624, 360));
    CHECK(shape_is(SHAPE(s.across = 121), 0, 0) && shape_is(SHAPE(s.down = 69), 0, 0));
    CHECK(shape_is(SHAPE(s.across = UINT32_MAX), 0, 0) && shape_is(SHAPE(s.down = 0x10000000), 0, 0));
    CHECK(shape_is(SHAPE(s.across = 1, s.down = 1, s.cut[3] = 1), 0, 0) && shape_is(SHAPE(s.cut[1] = 320), 0, 0));
    CHECK(shape_is(SHAPE(s.cut[0] = 0x80000000u), 0, 0) && shape_is(SHAPE(s.cut[0] = s.cut[1] = 1919), 0, 0));
    CHECK(shape_is(SHAPE(s.whole = 0), 0, 0) && shape_is(SHAPE(s.id = 32), 0, 0));
    CHECK(shape_is(SHAPE(s.frame_num = 13), 0, 0) && shape_is(SHAPE(s.order = 3), 0, 0));
    static const uint32_t profiles[] = {0, 77, 88, 100, 110, 122, 244, 44, 118};
    for (int i = 0; i < 9; i++) CHECK(shape_is(SHAPE(s.profile = profiles[i]), 0, 0));

    Message m;
    Bytes good = keyframe(plain_shape), b = good;
    // More slices of the same picture, and what may stand around it.
    piece(&b, 6, (uint8_t[]){1, 2, 3}, 3, 3), add_slice(&b, 0x25, 40, 7, 0), add_slice(&b, 0x25, 80, 2, 0), b.at[b.len++] = 0;
    CHECK(reads(&b, &m) && m.slices == 3 && m.parameters == 2 && m.slice[2].len == m.slice[1].len);
    // A second picture, slices out of order, mixed kinds, and slices of a kind that is not for us.
    b = good, add_slice(&b, 0x25, 0, 7, 0), CHECK(!reads(&b, &m));
    b = good, add_slice(&b, 0x25, 80, 7, 0), add_slice(&b, 0x25, 40, 7, 0), CHECK(!reads(&b, &m));
    b = good, add_slice(&b, 0x21, 40, 7, 0), CHECK(!reads(&b, &m));
    b = good, add_slice(&b, 0x25, 40, 5, 0), CHECK(!reads(&b, &m));
    b = good, add_slice(&b, 0x05, 40, 7, 0), CHECK(!reads(&b, &m));
    for (uint32_t kind = 0; kind < 12; kind++) {
        b.len = 0, add_slice(&b, 0x21, 0, kind, 0);
        CHECK(reads(&b, &m) == (kind == 0 || kind == 2 || kind == 5 || kind == 7) && (kind != 5 || (!m.key && m.referenced)));
    }
    // Every other kind of piece.
    for (uint8_t kind = 0; kind < 32; kind++) {
        if (kind == 1 || (kind >= 5 && kind <= 9)) continue;
        b = good, piece(&b, 0x20 | kind, (uint8_t[]){0x88, 0x84}, 2, 4), CHECK(!reads(&b, &m));
    }
    b = good, b.at[4] |= 0x80, CHECK(!reads(&b, &m));
    // Parameters: one SPS, up to four PPS, before the picture, of a sane length, and only with a keyframe.
    b.len = 0, add_sps(&b, plain_shape), CHECK(!reads(&b, &m));
    add_slice(&b, 0x25, 0, 7, 0), CHECK(!reads(&b, &m));
    b.len = 0, add_pps(&b, 0, 0, 0), add_slice(&b, 0x25, 0, 7, 0), CHECK(!reads(&b, &m));
    b = good, add_pps(&b, 0, 0, 0), CHECK(!reads(&b, &m));
    b.len = 0, add_sps(&b, plain_shape), add_sps(&b, plain_shape), add_pps(&b, 0, 0, 0), add_slice(&b, 0x25, 0, 7, 0), CHECK(!reads(&b, &m));
    b.len = 0, add_sps(&b, plain_shape), add_pps(&b, 0, 0, 0), add_slice(&b, 0x21, 0, 7, 0), CHECK(!reads(&b, &m));
    for (int n = 1; n < 7; n++) {
        b.len = 0, add_sps(&b, plain_shape);
        for (int i = 0; i < n; i++) add_pps(&b, 0, 0, 0);
        add_slice(&b, 0x25, 0, 7, 0);
        CHECK(reads(&b, &m) == (n <= 4));
    }
    uint32_t wrong[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (int i = 0; i < 3; i++) {
        b.len = 0, add_sps(&b, plain_shape), add_pps(&b, wrong[i][0], wrong[i][1], wrong[i][2]), add_slice(&b, 0x25, 0, 7, 0);
        CHECK(!reads(&b, &m));
    }
    uint8_t *large = calloc(1, BYTES_MOST + 1);
    memset(large, 0xff, 300);
    b.len = 0, add_sps(&b, plain_shape), piece(&b, 0x28, large, 256, 4), add_slice(&b, 0x25, 0, 7, 0), CHECK(!reads(&b, &m));
    // Nothing to show, and nothing at all.
    b.len = 0, piece(&b, 9, (uint8_t[]){0xf0}, 1, 4), CHECK(reads(&b, &m) && !m.slices);
    b.len = 0, CHECK(!reads(&b, &m));
    CHECK(!parse_message(NULL, 0, &m.sps, &m) && !parse_message((uint8_t[]){0, 0, 0, 0, 0}, 5, &m.sps, &m));
    b = good, memmove(b.at + 1, b.at, b.len++), b.at[0] = 9, CHECK(!reads(&b, &m));
    // Too long by one byte, and the longest.
    memset(large, 0xff, BYTES_MOST + 1);
    memcpy(large, good.at, good.len);
    CHECK(!parse_message(large, BYTES_MOST + 1, &m.sps, &m) && parse_message(large, BYTES_MOST, &m.sps, &m));
    free(large);
    // Cut off anywhere it is either refused or something shorter, never read past the end.
    for (size_t n = 0; n < good.len; n++) b = good, b.len = n, reads(&b, &m);
}

// Damaged copies of real streams.

static size_t damage(uint8_t *b, size_t len, const Wire *other, uint64_t *seed) {
    for (int times = 1 + (int)(dice(seed) % 4); times--;) {
        // Half of it where the names, sizes and numbers are.
        bool early = dice(seed) % 2 && len > 60;
        size_t at = early ? dice(seed) % 60 : dice(seed) % len;
        size_t n = 1 + dice(seed) % 40;
        switch (dice(seed) % 8) {
        case 0: case 1: b[at] ^= (uint8_t)(1 << dice(seed) % 8); break;
        case 2: b[at] = (uint8_t)dice(seed); break;
        case 3: b[at] = dice(seed) % 2 ? 0 : 255; break;
        case 4:
            if (at + n < len) memmove(b + at, b + at + n, len - at - n), len -= n;
            break;
        case 5: memmove(b + at + n, b + at, len - at), len += n; break;
        case 6:
            n = n < other->len ? n : other->len;
            memmove(b + at + n, b + at, len - at);
            memcpy(b + at, other->bytes + dice(seed) % (other->len - n + 1), n);
            len += n;
            break;
        case 7:
            if (dice(seed) % 4 == 0) len = at + 1;
            else memmove(b + at + 4, b + at, len - at), memcpy(b + at, (uint8_t[]){0, 0, 1, (uint8_t)dice(seed)}, 4), len += 4;
            break;
        }
    }
    return len;
}

static void fuzz(long n, uint64_t seed) {
    static const uint32_t size[3][2] = {{320, 180}, {64, 64}, {640, 360}};
    Wire w[6][PLAY];
    for (int s = 0; s < 6; s++) {
        engine_software = s > 2;
        int32_t e = open_encoder(size[s % 3][0], size[s % 3][1], 400);
        for (uint64_t i = 0; i < PLAY; i++) w[s][i] = encode(e, size[s % 3][0], size[s % 3][1], i, i * 33, i == 5);
        picture_box_close_encoder(e);
    }
    engine_software = seed % 2;
    engine_hurried = true;
    seed = seed * 0x9e3779b97f4a7c15 + 1;
    int32_t d = open_decoder();
    long got[4] = {0}, parsed = 0, inside = 0;
    Sps sps[6];
    for (int s = 0; s < 6; s++) {
        Message m;
        CHECK(parse_message(w[s][0].bytes, w[s][0].len, &(Sps){0}, &m));
        sps[s] = m.sps;
    }
    uint8_t *b = malloc(ROOM);
    // The parser alone is so much faster that it gets more.
    for (long i = 0; i < n * 100; i++) {
        const Wire *from = &w[dice(&seed) % 6][dice(&seed) % PLAY];
        size_t len = from->len < 400 ? from->len : 400;
        memcpy(b, from->bytes, len);
        len = damage(b, len, &w[dice(&seed) % 6][0], &seed);
        uint8_t *exact = malloc(len);
        memcpy(exact, b, len);
        Message m;
        Sps now = {0, 64, 64, (uint32_t)(4 + dice(&seed) % 13)};
        if (parse_message(exact, len, &now, &m)) {
            parsed++;
            CHECK(m.slices <= SLICES_MOST && m.parameters <= 1 + PPS_MOST && m.parameters != 1);
            CHECK(!m.parameters || (m.sps.w >= 16 && m.sps.w <= 1920 && m.sps.h >= 16 && m.sps.h <= 1088));
            for (int k = 0; k < m.slices; k++) CHECK(m.slice[k].len && m.slice[k].at >= exact && m.slice[k].at + m.slice[k].len <= exact + len);
        }
        free(exact);
    }
    for (long i = 0; i < n;) {
        int s = (int)(dice(&seed) % 6);
        bool going = false;
        for (int k = 0; k < PLAY; k++, i++) {
            Wire now = w[s][k];
            bool harm = dice(&seed) % 3 == 0;
            memcpy(b, now.bytes, now.len);
            if (harm) now.len = damage(b, now.len, &w[dice(&seed) % 6][dice(&seed) % PLAY], &seed);
            now.bytes = malloc(now.len);
            memcpy(now.bytes, b, now.len);
            Message m;
            if (harm && parse_message(now.bytes, now.len, &sps[s], &m) && (m.key ? m.parameters > 1 : going && m.frame_num == (uint32_t)k % 5)) inside++;
            int32_t what = give(d, now);
            going = what == PICTURE_BOX_PICTURE;
            free(now.bytes);
            CHECK(what >= 0 && what <= 3);
            if (harm) got[what]++;
            else if (k == 0 || k == 5) CHECK(what == PICTURE_BOX_PICTURE);
            PictureBoxSize z;
            CHECK(picture_box_next_picture(d, &z) == (what == PICTURE_BOX_PICTURE));
            if (what != PICTURE_BOX_PICTURE) continue;
            CHECK(z.w >= 16 && z.w <= 1920 && z.h >= 16 && z.h <= 1088);
            int32_t seen = look(d, z.w, z.h);
            // After whatever came before, a whole keyframe is always shown as it is.
            if (!harm && (k == 0 || k == 5)) CHECK(seen == k);
        }
    }
    printf("fuzz: of %ld damaged pictures %ld bad, %ld need a key, %ld wait, %ld shown, and %ld of them were given to the system; the parser alone took %ld of %ld\n",
           got[0] + got[1] + got[2] + got[3], got[0], got[1], got[2], got[3], inside, parsed, n * 100);
    picture_box_close_decoder(d);
    free(b);
    for (int s = 0; s < 6; s++)
        for (int i = 0; i < PLAY; i++) free(w[s][i].bytes);
}

// Many at once, opened and closed all the time, with answers of the encoder still under way.
static _Atomic bool enough;
static _Atomic long crowd_seen, crowd_closed;

static void *one_of_many(void *which) {
    uint64_t seed = 77 + (uint64_t)(uintptr_t)which;
    uint32_t w = 64 + 32 * (uint32_t)(uintptr_t)which, h = 96;
    while (!atomic_load(&enough)) {
        int32_t e = open_encoder(w, h, 200), d = open_decoder();
        uint64_t many = dice(&seed) % 30, start = dice(&seed) % 4000;
        for (uint64_t i = 0; i < many; i++) {
            uint8_t *p = made(w, h, (start + i) % 4096);
            picture_box_encode(e, p, (size_t)w * h * 4, i * 33, dice(&seed) % 10 == 0);
            free(p);
            if (dice(&seed) % 3 == 0) usleep(2000);
            PictureBoxEncoded about;
            while (picture_box_next_encoded(e, &about)) {
                Wire wire;
                CHECK(next(e, &wire));
                if (give(d, wire) == PICTURE_BOX_PICTURE) CHECK(look(d, w, h) == (int32_t)((start + wire.at_ms / 33) % 4096)), atomic_fetch_add(&crowd_seen, 1);
                free(wire.bytes);
            }
        }
        picture_box_close_encoder(e);
        picture_box_close_decoder(d);
        atomic_fetch_add(&crowd_closed, 1);
    }
    return NULL;
}

static void crowd(int secs) {
    pthread_t t[SLOTS];
    for (uintptr_t i = 0; i < SLOTS; i++) CHECK(!pthread_create(&t[i], NULL, one_of_many, (void *)i));
    sleep((unsigned)secs);
    atomic_store(&enough, true);
    for (int i = 0; i < SLOTS; i++) pthread_join(t[i], NULL);
    printf("crowd: %ld pictures came back, over %ld times open and closed\n", crowd_seen, crowd_closed);
    CHECK(crowd_seen > 100 && crowd_closed > 10);
}

static double megabytes(void) {
    struct rusage_info_v4 r;
    CHECK(!proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)&r));
    return (double)r.ri_phys_footprint / 1e6;
}

static int files(void) { return proc_pidinfo(getpid(), PROC_PIDLISTFDS, 0, NULL, 0) / (int)PROC_PIDLISTFD_SIZE; }

static void leaks(int n) {
    double before = 0;
    int open_before = 0;
    for (int i = 0; i < n + n / 5; i++) {
        if (i == n / 5) before = megabytes(), open_before = files();
        int32_t e = open_encoder(640, 360, 500), d = open_decoder();
        uint8_t *p = made(640, 360, 3);
        Wire w = encode(e, 640, 360, 3, 1, false);
        CHECK(give(d, w) == PICTURE_BOX_PICTURE);
        // Closed with a picture that nobody took, one still inside, and one that waits.
        if (i % 2) CHECK(look(d, 640, 360) == 3);
        CHECK(picture_box_encode(e, p, 640 * 360 * 4, 50, 0));
        if (i % 3) CHECK(picture_box_encode(e, p, 640 * 360 * 4, 90, 1));
        picture_box_close_encoder(e);
        picture_box_close_decoder(d);
        free(w.bytes);
        free(p);
    }
    double grown = megabytes() - before;
    printf("leaks: %d times open and closed, %.1f MB more, %d files more\n", n, grown, files() - open_before);
    CHECK(grown < 12 && files() <= open_before + 2);
}

static int by_size(const void *a, const void *b) { return *(const double *)a < *(const double *)b ? -1 : 1; }

static void say(const char *what, double *t, int n) {
    qsort(t, (size_t)n, sizeof *t, by_size);
    printf("  %-34s median %5.2f ms, 95 of 100 within %5.2f ms, worst %5.2f ms\n", what, t[n / 2] * 1000, t[n * 95 / 100] * 1000, t[n - 1] * 1000);
}

// At the pace of a call, because a computer that has nothing else to do runs slower.
static void timing(uint32_t w, uint32_t h, uint32_t kbit) {
    enum { N = 120 };
    double call[N], ready[N], back[N], rgba[N];
    size_t len = (size_t)w * h * 4;
    int32_t e = open_encoder(w, h, kbit), d = open_decoder();
    uint8_t *out = malloc(len);
    double begun = seconds();
    for (int i = 0; i < N; i++) {
        uint8_t *p = made(w, h, (uint64_t)i);
        double wait = begun + i / 30.0 - seconds();
        if (wait > 0) usleep((useconds_t)(wait * 1e6));
        double a = seconds();
        CHECK(picture_box_encode(e, p, len, (uint64_t)i * 33, 0));
        double b = seconds();
        PictureBoxEncoded about;
        while (!picture_box_next_encoded(e, &about)) usleep(50);
        double c = seconds();
        Wire wire;
        CHECK(next(e, &wire));
        double f = seconds();
        CHECK(give(d, wire) == PICTURE_BOX_PICTURE);
        double g = seconds();
        CHECK(picture_box_take_picture(d, out, len));
        call[i] = b - a, ready[i] = c - a, back[i] = g - f, rgba[i] = seconds() - g;
        free(wire.bytes);
        free(p);
    }
    printf("%u x %u, 30 a second%s\n", w, h, engine_software ? ", without hardware" : "");
    say("encode, the call", call, N);
    say("encode, until it can be taken", ready, N);
    say("decode", back, N);
    say("the decoded picture as RGBA", rgba, N);
    free(out);
    picture_box_close_encoder(e);
    picture_box_close_decoder(d);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    const char *what = argc > 1 ? argv[1] : "";
    long n = argc > 2 ? atol(argv[2]) : 0;
    if (!strcmp(what, "pictures")) {
        CHECK(picture_box_can());
        parser(), handles(), from_outside(), lost_and_found(), sizes(), keys_by_the_clock();
        for (int i = 0; i < 2; i++, engine_software = true) there_and_back(640, 360, 800), there_and_back(1280, 720, 2000), there_and_back(1920, 1080, 4000);
        lost_and_found(), keys_by_the_clock();
    } else if (!strcmp(what, "rates")) {
        for (int i = 0; i < 2; i++, engine_software = true) {
            rate(1280, 720, 60, 1500, 8, 0), rate(640, 360, 60, 200, 8, 0), rate(640, 360, 60, 2000, 12, 500), rate(640, 360, 60, 300, 12, 1500);
            rate(1280, 720, 255, 1500, 8, 0), rate(1920, 1080, 255, 20000, 4, 0);
        }
    } else if (!strcmp(what, "large")) too_large();
    else if (!strcmp(what, "fuzz")) fuzz(n, argc > 3 ? strtoull(argv[3], NULL, 10) : 1);
    else if (!strcmp(what, "crowd")) crowd((int)n);
    else if (!strcmp(what, "leaks")) leaks((int)n);
    else if (!strcmp(what, "timing")) timing(1280, 720, 1500), engine_software = true, timing(1280, 720, 1500);
    else return 2;
    return 0;
}
