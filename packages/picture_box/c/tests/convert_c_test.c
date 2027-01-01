// Standalone pure C11 test for convert_c.c round-trip fidelity (zero Apple/external dependencies).
#include "../engine.h"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "line %d: %s\n", __LINE__, #cond); return 1; } } while (0)
#define CHECK_GOTO(cond, label) do { if (!(cond)) { fprintf(stderr, "line %d: %s\n", __LINE__, #cond); goto label; } } while (0)

static int abs_diff(int a, int b) {
    return a > b ? a - b : b - a;
}

static int check_matrix(bool bt601, const char *name) {
    enum { W = 64, H = 64 };
    const size_t n_rgba = (size_t)W * H * 4;
    const size_t y_stride = W + 8;   // exercise non-tight stride
    const size_t uv_stride = W + 16;
    int rc = 1;
    uint8_t *src = malloc(n_rgba);
    uint8_t *dst = malloc(n_rgba);
    uint8_t *y = calloc(y_stride * H, 1);
    uint8_t *uv = calloc(uv_stride * (H / 2), 1);
    CHECK_GOTO(src && dst && y && uv, cleanup);

    // 2x2 uniform colour blocks covering primaries, secondaries, greys, and skin/mid tones.
    int max_err = 0;
    for (uint32_t by = 0; by < H; by += 2) {
        for (uint32_t bx = 0; bx < W; bx += 2) {
            uint8_t r = (uint8_t)((bx * 8) & 255);
            uint8_t g = (uint8_t)((by * 8) & 255);
            uint8_t b = (uint8_t)(((bx + by) * 4) & 255);
            for (uint32_t dy = 0; dy < 2; dy++) {
                for (uint32_t dx = 0; dx < 2; dx++) {
                    uint8_t *p = src + ((size_t)(by + dy) * W + (bx + dx)) * 4;
                    p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
                }
            }
        }
    }

    CHECK_GOTO(convert_c_rgba_to_nv12(src, W, H, y, y_stride, uv, uv_stride, bt601), cleanup);
    CHECK_GOTO(convert_c_nv12_to_rgba(y, y_stride, uv, uv_stride, W, H, dst, bt601), cleanup);

    for (size_t i = 0; i < (size_t)W * H; i++) {
        for (int c = 0; c < 3; c++) {
            int err = abs_diff(src[i * 4 + c], dst[i * 4 + c]);
            if (err > max_err) max_err = err;
        }
        CHECK_GOTO(dst[i * 4 + 3] == 255, cleanup);
    }

    // Check explicit endpoints: black, white, pure R/G/B.
    const uint8_t solids[5][3] = {
        {0, 0, 0},
        {255, 255, 255},
        {255, 0, 0},
        {0, 255, 0},
        {0, 0, 255},
    };
    uint8_t s_rgba[2 * 2 * 4], d_rgba[2 * 2 * 4], s_y[4], s_uv[2];
    for (int k = 0; k < 5; k++) {
        for (int p = 0; p < 4; p++) {
            s_rgba[p * 4 + 0] = solids[k][0];
            s_rgba[p * 4 + 1] = solids[k][1];
            s_rgba[p * 4 + 2] = solids[k][2];
            s_rgba[p * 4 + 3] = 123;
        }
        CHECK_GOTO(convert_c_rgba_to_nv12(s_rgba, 2, 2, s_y, 2, s_uv, 2, bt601), cleanup);
        CHECK_GOTO(convert_c_nv12_to_rgba(s_y, 2, s_uv, 2, 2, 2, d_rgba, bt601), cleanup);
        for (int c = 0; c < 3; c++) {
            int err = abs_diff(s_rgba[c], d_rgba[c]);
            if (err > max_err) max_err = err;
        }
        CHECK_GOTO(d_rgba[3] == 255, cleanup);
    }

    printf("%s max round-trip error: %d\n", name, max_err);
    CHECK_GOTO(max_err <= 2, cleanup);
    rc = 0;

cleanup:
    free(src);
    free(dst);
    free(y);
    free(uv);
    return rc;
}

int main(void) {
    uint8_t dummy[16] = {0};
    // Invalid dimensions/nulls must fail cleanly.
    CHECK(!convert_c_rgba_to_nv12(NULL, 2, 2, dummy, 2, dummy, 2, false));
    CHECK(!convert_c_rgba_to_nv12(dummy, 3, 2, dummy, 3, dummy, 3, false));
    CHECK(!convert_c_nv12_to_rgba(dummy, 2, dummy, 2, 2, 3, dummy, false));
    CHECK(!convert_c_nv12_to_rgba(dummy, 1, dummy, 2, 2, 2, dummy, false));

    if (check_matrix(false, "BT.709")) return 1;
    if (check_matrix(true, "BT.601")) return 1;
    printf("convert_c_test passed\n");
    return 0;
}
