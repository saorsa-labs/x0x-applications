// Reads what strangers send. Nothing reaches the system's decoder before all of this has said yes.
#include "engine.h"
#include <string.h>

enum { SLICE = 1, KEY_SLICE = 5, SEI = 6, SPS = 7, PPS = 8, DELIMITER = 9, BASELINE = 66, SLICE_HEAD = 64 };

typedef struct {
    const uint8_t *at;
    size_t bits, next;
    bool over;
} Reader;

static uint32_t bits(Reader *r, unsigned n) {
    uint32_t value = 0;
    if (n > r->bits - r->next) {
        r->over = true;
        r->next = r->bits;
        return 0;
    }
    for (; n; n--, r->next++) value = value << 1 | (r->at[r->next / 8] >> (7 - r->next % 8) & 1);
    return value;
}

// Exp-Golomb. More than 31 zeros is no number that H.264 knows.
static uint32_t number(Reader *r) {
    unsigned zeros = 0;
    while (!r->over && !bits(r, 1)) zeros++;
    if (r->over || zeros > 31) {
        r->over = true;
        return 0;
    }
    return ((uint32_t)1 << zeros) - 1 + bits(r, zeros);
}

// Without the byte that names the piece, and without the 3 that H.264 puts after two zeros.
static Reader reader(Piece p, uint8_t *room, size_t most) {
    size_t n = 0, zeros = 0;
    for (size_t i = 1; i < p.len && n < most; i++) {
        if (zeros >= 2 && p.at[i] == 3) {
            zeros = 0;
            continue;
        }
        zeros = p.at[i] ? 0 : zeros + 1;
        room[n++] = p.at[i];
    }
    return (Reader){room, n * 8, 0, false};
}

static bool parse_sps(Piece p, Sps *out) {
    uint8_t room[PARAMETERS_MOST];
    Reader r = reader(p, room, sizeof room);
    // Baseline is always 4:2:0 with 8 bits. The profiles that can be anything else are refused with their number.
    if (bits(&r, 8) != BASELINE) return false;
    bits(&r, 16);
    out->id = number(&r);
    uint32_t frame_num_bits = number(&r), order = number(&r);
    if (r.over || out->id > 31 || frame_num_bits > 12 || order > 2) return false;
    out->frame_num_bits = frame_num_bits + 4;
    if (order == 0 && number(&r) > 12) return false;
    if (order == 1) {
        bits(&r, 1);
        number(&r);
        number(&r);
        uint32_t cycle = number(&r);
        if (cycle > 255) return false;
        while (cycle--) number(&r);
    }
    if (number(&r) > 16) return false;
    bits(&r, 1);
    uint32_t across = number(&r), down = number(&r);
    if (r.over || across >= MOST_WIDE / 16 || down >= MOST_HIGH / 16) return false;
    // Whole frames only, no fields.
    if (!bits(&r, 1)) return false;
    bits(&r, 1);
    uint32_t w = (across + 1) * 16, h = (down + 1) * 16;
    if (bits(&r, 1)) {
        uint32_t crop[4];
        for (int i = 0; i < 4; i++) {
            crop[i] = number(&r);
            if (crop[i] >= MOST_WIDE) return false;
        }
        uint32_t less_w = 2 * (crop[0] + crop[1]), less_h = 2 * (crop[2] + crop[3]);
        if (less_w >= w || less_h >= h) return false;
        w -= less_w;
        h -= less_h;
    }
    // Whether more follows about colours. The system reads that.
    bits(&r, 1);
    out->w = w;
    out->h = h;
    return !r.over && w >= LEAST_SIDE && h >= LEAST_SIDE;
}

static bool parse_pps(Piece p, uint32_t sps) {
    uint8_t room[PARAMETERS_MOST];
    Reader r = reader(p, room, sizeof room);
    if (number(&r) > 255 || number(&r) != sps) return false;
    // Baseline has no arithmetic coding, and constrained baseline no groups of slices.
    if (bits(&r, 1)) return false;
    bits(&r, 1);
    return number(&r) == 0 && !r.over;
}

// The slices of one picture, in order, and only one picture.
static bool parse_slice(Piece p, const Sps *sps, bool first, uint32_t *before, Message *out) {
    uint8_t room[SLICE_HEAD];
    Reader r = reader(p, room, sizeof room);
    uint32_t at = number(&r), kind = number(&r), pps = number(&r);
    // 0 and 5 are built from the picture before, 2 and 7 from nothing.
    if (r.over || kind > 7 || pps > 255 || !(kind % 5 == 2 || (kind % 5 == 0 && !out->key))) return false;
    if (first ? at != 0 : at <= *before) return false;
    *before = at;
    bool referenced = p.at[0] >> 5 & 3;
    if (out->key && !referenced) return false;
    // Nobody can read further without an SPS, and nobody has to: this picture will not be decoded.
    uint32_t frame_num = sps->w ? bits(&r, sps->frame_num_bits) : 0;
    if (r.over || (out->key && frame_num)) return false;
    if (!first) return frame_num == out->frame_num && referenced == out->referenced;
    out->frame_num = frame_num;
    out->referenced = referenced;
    return true;
}

// `from` is behind a start code. Returns what is behind the next one, or `len`.
static size_t cut(const uint8_t *bytes, size_t len, size_t from, Piece *out) {
    size_t end = len, next = len;
    for (size_t i = from; i + 2 < len; i++) {
        if (bytes[i + 2] > 1) i += 2;
        else if (!bytes[i] && !bytes[i + 1] && bytes[i + 2] == 1) {
            end = i;
            next = i + 3;
            break;
        }
    }
    // The first zero of a longer start code, and zeros after the last piece. No piece ends with one.
    while (end > from && !bytes[end - 1]) end--;
    *out = (Piece){bytes + from, end - from};
    return next;
}

bool parse_message(const uint8_t *bytes, size_t len, const Sps *now, Message *out) {
    memset(out, 0, sizeof *out);
    if (len < 4 || len > BYTES_MOST) return false;
    size_t at = 0;
    while (at < len && !bytes[at]) at++;
    if (at < 2 || at == len || bytes[at++] != 1) return false;

    uint32_t before = 0;
    int others = 0;
    while (at < len) {
        Piece p;
        at = cut(bytes, len, at, &p);
        if (!p.len || p.at[0] & 128) return false;
        int kind = p.at[0] & 31;
        if (kind == SEI || kind == DELIMITER) {
            if (++others > SLICES_MOST) return false;
        } else if (kind == SPS || kind == PPS) {
            // First the one SPS, then what builds on it, then the picture.
            if (out->slices || p.len > PARAMETERS_MOST || !(p.at[0] >> 5)) return false;
            if (kind == SPS ? out->parameters != 0 : !out->parameters || out->parameters > PPS_MOST) return false;
            if (kind == SPS ? !parse_sps(p, &out->sps) : !parse_pps(p, out->sps.id)) return false;
            out->parameter[out->parameters++] = p;
        } else if (kind == SLICE || kind == KEY_SLICE) {
            bool first = !out->slices, key = kind == KEY_SLICE;
            if (out->slices == SLICES_MOST || (!first && key != out->key)) return false;
            out->key = key;
            if (!parse_slice(p, key && out->parameters ? &out->sps : now, first, &before, out)) return false;
            out->slice[out->slices++] = p;
        } else return false;
    }
    // Parameters come with a keyframe, whole, or not at all.
    return !out->parameters || (out->key && out->parameters > 1);
}
