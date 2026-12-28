// A made-up moving picture for tests and demos, the same on every system.
#include "picture_box.h"
#include <stdbool.h>

// The number stands in the top quarter, in two rows of eight squares, white for 1. The last four check the others.
enum { ACROSS = 8, BITS = 16, NUMBERS = 4096 };

static uint32_t with_check(uint32_t n) { return n << 4 | ((n ^ n >> 4 ^ n >> 8 ^ 10) & 15); }

static bool fits(uint32_t w, uint32_t h, size_t len) { return w >= 16 && h >= 16 && len / 4 / w == h && len == (size_t)w * h * 4; }

void picture_box_pattern(uint32_t w, uint32_t h, uint64_t n, uint8_t *pixels, size_t len) {
    if (!fits(w, h, len)) return;
    uint32_t bits = with_check((uint32_t)(n % NUMBERS)), side = (w < h ? w : h) / 5;
    uint32_t block_x = (uint32_t)(n * 7 % (w - side)), block_y = h / 4 + (uint32_t)(n * 3 % (h - h / 4 - side));
    uint32_t drift = (uint32_t)(n * 2 % 512);
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            uint8_t *p = pixels + ((size_t)y * w + x) * 4;
            uint32_t row = y * 8 / h, a = (x * 256 / w + drift) % 512, b = (y * 256 / h + drift) % 512;
            p[0] = (uint8_t)(a < 256 ? a : 511 - a);
            p[1] = (uint8_t)(b < 256 ? b : 511 - b);
            p[2] = 128;
            if (row < 2) p[0] = p[1] = p[2] = bits >> (BITS - 1 - (row * ACROSS + x * ACROSS / w)) & 1 ? 235 : 20;
            else if (x - block_x < side && y - block_y < side) p[0] = 240, p[1] = 200, p[2] = 30;
            p[3] = 255;
        }
    }
}

int32_t picture_box_pattern_number(uint32_t w, uint32_t h, const uint8_t *pixels, size_t len) {
    if (!fits(w, h, len)) return -1;
    uint32_t bits = 0;
    for (uint32_t i = 0; i < BITS; i++) {
        uint32_t x = (i % ACROSS * 2 + 1) * w / ACROSS / 2, y = (i / ACROSS * 2 + 1) * h / 16;
        uint32_t light = pixels[((size_t)y * w + x) * 4 + 1];
        if (light > 90 && light < 165) return -1;
        bits = bits << 1 | (light > 127);
    }
    return with_check(bits >> 4) == bits ? (int32_t)(bits >> 4) : -1;
}
