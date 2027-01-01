// Pure C11 limited-range NV12 <-> RGBA converter matching convert.c (video range Y: 16..235, Cb/Cr: 16..240).
#include "engine.h"

// Fixed-point scale 2^16 = 65536; rounding bias = 1 << 15 = 32768.
// Parity note: right-shifting signed int32_t by FP_SHIFT relies on arithmetic
// (sign-extending) shift, which is implementation-defined in C11 (6.5.7p5) and
// guaranteed by Clang, GCC, MSVC (two's-complement targets), and C23.
enum { FP_SHIFT = 16, FP_HALF = 1 << 15 };

static inline uint8_t clamp_u8(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) return (uint8_t)lo;
    if (v > hi) return (uint8_t)hi;
    return (uint8_t)v;
}

typedef struct {
    int32_t yr, yg, yb;
    int32_t cbr, cbg, cbb;
    int32_t crr, crg, crb;
} ToYuv;

typedef struct {
    int32_t y_scale;
    int32_t r_cr;
    int32_t g_cb, g_cr;
    int32_t b_cb;
} ToRgb;

// Coefficients are round(matrix * range_scale * 65536).
// Limited range: Y scale = 219/255, Cb/Cr scale = 224/255.
// BT.709-2: Kr = 0.2126, Kg = 0.7152, Kb = 0.0722.
static const ToYuv TO_709 = {
    11966, 40254, 4064,
    -6596, -22189, 28784,
    28784, -26145, -2639,
};

// BT.601-4: Kr = 0.299, Kg = 0.587, Kb = 0.114.
static const ToYuv TO_601 = {
    16829, 33039, 6416,
    -9714, -19070, 28784,
    28784, -24103, -4681,
};

// Inverse limited range: y_scale = (255/219) * 65536, chroma scales include (255/224) * 65536.
static const ToRgb FROM_709 = {
    76309,
    117489,
    -13975, -34925,
    138438,
};

static const ToRgb FROM_601 = {
    76309,
    104597,
    -25675, -53279,
    132201,
};

bool convert_c_rgba_to_nv12(const uint8_t *rgba, uint32_t w, uint32_t h,
                            uint8_t *y, size_t y_stride, uint8_t *uv, size_t uv_stride, bool bt601) {
    if (!rgba || !y || !uv || !w || !h || (w & 1) || (h & 1)) return false;
    if (y_stride < w || uv_stride < w) return false;
    const ToYuv *m = bt601 ? &TO_601 : &TO_709;
    size_t rgba_stride = (size_t)w * 4;

    for (uint32_t row = 0; row < h; row += 2) {
        const uint8_t *r0 = rgba + (size_t)row * rgba_stride;
        const uint8_t *r1 = r0 + rgba_stride;
        uint8_t *y0 = y + (size_t)row * y_stride;
        uint8_t *y1 = y0 + y_stride;
        uint8_t *uv_row = uv + (size_t)(row / 2) * uv_stride;

        for (uint32_t col = 0; col < w; col += 2) {
            const uint8_t *p00 = r0 + (size_t)col * 4;
            const uint8_t *p01 = p00 + 4;
            const uint8_t *p10 = r1 + (size_t)col * 4;
            const uint8_t *p11 = p10 + 4;

            y0[col] = clamp_u8(16 + ((m->yr * p00[0] + m->yg * p00[1] + m->yb * p00[2] + FP_HALF) >> FP_SHIFT), 16, 235);
            y0[col + 1] = clamp_u8(16 + ((m->yr * p01[0] + m->yg * p01[1] + m->yb * p01[2] + FP_HALF) >> FP_SHIFT), 16, 235);
            y1[col] = clamp_u8(16 + ((m->yr * p10[0] + m->yg * p10[1] + m->yb * p10[2] + FP_HALF) >> FP_SHIFT), 16, 235);
            y1[col + 1] = clamp_u8(16 + ((m->yr * p11[0] + m->yg * p11[1] + m->yb * p11[2] + FP_HALF) >> FP_SHIFT), 16, 235);

            // Average RGB over the 2x2 block before chroma projection (matches linear 4:2:0 box filtering).
            int32_t r_avg = (p00[0] + p01[0] + p10[0] + p11[0] + 2) >> 2;
            int32_t g_avg = (p00[1] + p01[1] + p10[1] + p11[1] + 2) >> 2;
            int32_t b_avg = (p00[2] + p01[2] + p10[2] + p11[2] + 2) >> 2;

            uv_row[col] = clamp_u8(128 + ((m->cbr * r_avg + m->cbg * g_avg + m->cbb * b_avg + FP_HALF) >> FP_SHIFT), 16, 240);
            uv_row[col + 1] = clamp_u8(128 + ((m->crr * r_avg + m->crg * g_avg + m->crb * b_avg + FP_HALF) >> FP_SHIFT), 16, 240);
        }
    }
    return true;
}

bool convert_c_nv12_to_rgba(const uint8_t *y, size_t y_stride, const uint8_t *uv, size_t uv_stride,
                            uint32_t w, uint32_t h, uint8_t *rgba, bool bt601) {
    if (!y || !uv || !rgba || !w || !h || (w & 1) || (h & 1)) return false;
    if (y_stride < w || uv_stride < w) return false;
    const ToRgb *m = bt601 ? &FROM_601 : &FROM_709;
    size_t rgba_stride = (size_t)w * 4;

    for (uint32_t row = 0; row < h; row++) {
        const uint8_t *y_row = y + (size_t)row * y_stride;
        const uint8_t *uv_row = uv + (size_t)(row / 2) * uv_stride;
        uint8_t *dst = rgba + (size_t)row * rgba_stride;

        for (uint32_t col = 0; col < w; col++) {
            uint32_t uv_col = col & ~(uint32_t)1;
            int32_t yv = (int32_t)y_row[col] - 16;
            int32_t cb = (int32_t)uv_row[uv_col] - 128;
            int32_t cr = (int32_t)uv_row[uv_col + 1] - 128;

            int32_t base = m->y_scale * yv + FP_HALF;
            uint8_t *p = dst + (size_t)col * 4;
            p[0] = clamp_u8((base + m->r_cr * cr) >> FP_SHIFT, 0, 255);
            p[1] = clamp_u8((base + m->g_cb * cb + m->g_cr * cr) >> FP_SHIFT, 0, 255);
            p[2] = clamp_u8((base + m->b_cb * cb) >> FP_SHIFT, 0, 255);
            p[3] = 255;
        }
    }
    return true;
}
