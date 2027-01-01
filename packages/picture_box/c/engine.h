// Between the parts of the picture box.
#pragma once
#include "picture_box.h"
#include <stdatomic.h>
#include <stdbool.h>
#ifdef __APPLE__
#include <CoreVideo/CoreVideo.h>
#include <pthread.h>
#endif

enum {
    SLOTS = 4,
    LEAST_SIDE = 16,
    MOST_WIDE = 1920,
    MOST_HIGH = 1088,
    BYTES_MOST = 1 << 20,
    SLICES_MOST = 128,
    PPS_MOST = 4,
    PARAMETERS_MOST = 256,
    STARTS_A_SECOND = 4,
};

// Only tests change these: no hardware, and as many sessions as anybody likes.
extern bool engine_software, engine_hurried;

// When the last few sessions were started, so that nobody outside can make us start them without end.
typedef struct {
    int64_t at[STARTS_A_SECOND];
    int next;
} Starts;
bool engine_may_start(Starts *starts);

// Handles are numbers and never addresses, so that a late callback or a closed handle finds nothing instead of freed memory.
// The lowest bits are the slot.
uint32_t engine_ticket(int slot);
static inline int engine_slot(uint32_t ticket) { return (int)(ticket % SLOTS); }

// One piece of the stream, without its start code.
typedef struct {
    const uint8_t *at;
    size_t len;
} Piece;

typedef struct {
    uint32_t id, w, h, frame_num_bits;
} Sps;

// One message, which is at most one picture. Points into the bytes that were parsed.
typedef struct {
    bool key, referenced;
    uint32_t frame_num;
    Sps sps;
    int parameters, slices;
    Piece parameter[1 + PPS_MOST], slice[SLICES_MOST];
} Message;

// False when it is not acceptable. `now` is what the last keyframe said, or zeros. No slices: nothing to show in it.
bool parse_message(const uint8_t *bytes, size_t len, const Sps *now, Message *out);

// Pure C11 limited-range NV12 <-> RGBA converter (BT.709 when bt601 is false, BT.601 when true).
bool convert_c_rgba_to_nv12(const uint8_t *rgba, uint32_t w, uint32_t h,
                            uint8_t *y, size_t y_stride, uint8_t *uv, size_t uv_stride, bool bt601);
bool convert_c_nv12_to_rgba(const uint8_t *y, size_t y_stride, const uint8_t *uv, size_t uv_stride,
                            uint32_t w, uint32_t h, uint8_t *rgba, bool bt601);

#ifdef __APPLE__
// A dictionary with one entry, and the one that says 420v: light in full, colour at half the size. The caller releases them.
CFDictionaryRef engine_one(CFStringRef key, CFTypeRef value);
CFDictionaryRef engine_video_form(void);

// RGBA to what the encoder likes, and back. The pixel buffer is 420v.
bool convert_in(const uint8_t *pixels, uint32_t w, uint32_t h, CVPixelBufferRef into);
bool convert_out(CVPixelBufferRef from, uint8_t *pixels);

// Where the camera comes in: the buffer is of the size of the encoder and is only retained, not copied.
bool engine_encode(int32_t handle, CVPixelBufferRef picture, uint64_t at_ms, bool key);
#endif
