/* Pure ISO C11 cross-platform policy logic for `packages/x0x_wasm_host`:
 * - Deterministic RFC 4122 version-5-style UUID derivation from canonical
 *   64-lowercase-hex `ant_id` via RFC 3174 SHA-1 with fixed domain separation.
 * - Fail-closed navigation policy checker (`http://<52-char-b32>.localhost:<port>`).
 * - Fail-closed media capture permission policy checker.
 *
 * Compiled on ALL platforms (macOS, Linux, Windows) so `wasm_host_mac.c` and
 * all 4-OS unit tests exercise the exact same policy implementation.
 */
#include "wasm_host_abi.h"

#include <string.h>

/* ========================================================================= */
/* RFC 3174 SHA-1 (self-contained, zero external dependencies)               */
/* ========================================================================= */

typedef struct {
    uint32_t state[5];
    uint64_t bit_count;
    uint8_t buffer[64];
    size_t buf_len;
} x0x_sha1_ctx;

static uint32_t rol32(uint32_t v, unsigned int bits)
{
    return (v << bits) | (v >> (32u - bits));
}

static void sha1_transform(uint32_t state[5], const uint8_t block[64])
{
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
        w[i] = ((uint32_t)block[i * 4] << 24)
             | ((uint32_t)block[i * 4 + 1] << 16)
             | ((uint32_t)block[i * 4 + 2] << 8)
             | ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 80; ++i) {
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1u);
    }

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];

    for (int i = 0; i < 80; ++i) {
        uint32_t f = 0u;
        uint32_t k = 0u;
        if (i < 20) {
            f = (b & c) | ((~b) & d);
            k = 0x5A827999u;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1u;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDCu;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6u;
        }
        uint32_t temp = rol32(a, 5u) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol32(b, 30u);
        b = a;
        a = temp;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
}

static void sha1_init(x0x_sha1_ctx *ctx)
{
    ctx->state[0] = 0x67452301u;
    ctx->state[1] = 0xEFCDAB89u;
    ctx->state[2] = 0x98BADCFEu;
    ctx->state[3] = 0x10325476u;
    ctx->state[4] = 0xC3D2E1F0u;
    ctx->bit_count = 0u;
    ctx->buf_len = 0u;
}

static void sha1_update(x0x_sha1_ctx *ctx, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; ++i) {
        ctx->buffer[ctx->buf_len++] = data[i];
        ctx->bit_count += 8u;
        if (ctx->buf_len == 64u) {
            sha1_transform(ctx->state, ctx->buffer);
            ctx->buf_len = 0u;
        }
    }
}

static void sha1_final(x0x_sha1_ctx *ctx, uint8_t out[20])
{
    uint64_t total_bits = ctx->bit_count;
    uint8_t pad = 0x80u;
    sha1_update(ctx, &pad, 1u);
    uint8_t zero = 0x00u;
    while (ctx->buf_len != 56u) {
        sha1_update(ctx, &zero, 1u);
    }
    uint8_t len_be[8];
    for (int i = 0; i < 8; ++i) {
        len_be[i] = (uint8_t)((total_bits >> (56 - i * 8)) & 0xFFu);
    }
    sha1_update(ctx, len_be, 8u);

    for (int i = 0; i < 5; ++i) {
        out[i * 4]     = (uint8_t)((ctx->state[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = (uint8_t)((ctx->state[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = (uint8_t)((ctx->state[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = (uint8_t)(ctx->state[i] & 0xFFu);
    }
}

/* ========================================================================= */
/* Validation and ASCII helpers                                              */
/* ========================================================================= */

static uint8_t ascii_lower(uint8_t c)
{
    if (c >= (uint8_t)'A' && c <= (uint8_t)'Z') {
        return (uint8_t)(c + 32u);
    }
    return c;
}

static int is_lower_hex_byte(uint8_t c)
{
    return (c >= (uint8_t)'0' && c <= (uint8_t)'9')
        || (c >= (uint8_t)'a' && c <= (uint8_t)'f');
}

static int is_base32_lower_byte(uint8_t c)
{
    return (c >= (uint8_t)'a' && c <= (uint8_t)'z')
        || (c >= (uint8_t)'2' && c <= (uint8_t)'7');
}

static int is_valid_expected_label(const uint8_t *label, size_t len)
{
    if (label == NULL || len != 52u) {
        return 0;
    }
    for (size_t i = 0; i < 52u; ++i) {
        if (!is_base32_lower_byte(label[i])) {
            return 0;
        }
    }
    /* RFC 4648 base32 of 256 bits has 4 trailing zero bits, so the 52nd
     * symbol must represent 0 ('a') or 16 ('q'). */
    if (label[51] != (uint8_t)'a' && label[51] != (uint8_t)'q') {
        return 0;
    }
    return 1;
}

static int eq_ascii_ci(const uint8_t *a, size_t a_len, const char *lit)
{
    size_t lit_len = strlen(lit);
    if (a_len != lit_len) {
        return 0;
    }
    for (size_t i = 0; i < lit_len; ++i) {
        if (ascii_lower(a[i]) != ascii_lower((uint8_t)lit[i])) {
            return 0;
        }
    }
    return 1;
}

static int host_matches_expected(
    const uint8_t *host, size_t host_len,
    const uint8_t *expected_label)
{
    /* Expected host is exactly `<52-char-label>.localhost` (62 bytes).
     * Rejects trailing dot, subdomains, suffixes like `.localhost.evil.com`,
     * bare `localhost`, `127.0.0.1`, `[::1]`, etc. */
    static const char kSuffix[] = ".localhost";
    if (host == NULL || host_len != 62u) {
        return 0;
    }
    for (size_t i = 0; i < 52u; ++i) {
        if (ascii_lower(host[i]) != expected_label[i]) {
            return 0;
        }
    }
    for (size_t i = 0; i < 10u; ++i) {
        if (ascii_lower(host[52u + i]) != (uint8_t)kSuffix[i]) {
            return 0;
        }
    }
    return 1;
}

static int parse_strict_port(const uint8_t *s, size_t len, uint16_t *out_port)
{
    if (s == NULL || len == 0u || len > 5u) {
        return 0;
    }
    if (s[0] == (uint8_t)'0') {
        return 0;
    }
    uint32_t acc = 0u;
    for (size_t i = 0; i < len; ++i) {
        if (s[i] < (uint8_t)'0' || s[i] > (uint8_t)'9') {
            return 0;
        }
        acc = acc * 10u + (uint32_t)(s[i] - (uint8_t)'0');
    }
    if (acc == 0u || acc > 65535u) {
        return 0;
    }
    *out_port = (uint16_t)acc;
    return 1;
}

/* ========================================================================= */
/* Public ABI: UUID derivation                                               */
/* ========================================================================= */

int32_t x0x_wasm_host_derive_store_uuid(
    const uint8_t *ant_id_ptr, size_t ant_id_len,
    uint8_t *uuid_bytes_ptr, size_t uuid_bytes_len,
    uint8_t *uuid_str_ptr, size_t uuid_str_len,
    uint64_t *str_written_ptr, size_t str_written_len)
{
    if (str_written_ptr != NULL && str_written_len >= 1u) {
        str_written_ptr[0] = 0u;
    }
    if (ant_id_ptr == NULL || ant_id_len != 64u) {
        return X0X_WASM_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < 64u; ++i) {
        if (!is_lower_hex_byte(ant_id_ptr[i])) {
            return X0X_WASM_ERR_INVALID_ARG;
        }
    }
    if (uuid_bytes_ptr != NULL && uuid_bytes_len < 16u) {
        return X0X_WASM_ERR_INVALID_ARG;
    }
    if (uuid_str_ptr != NULL && uuid_str_len < 36u) {
        return X0X_WASM_ERR_INVALID_ARG;
    }

    static const char kPrefix[] = X0X_WASM_UUID_DOMAIN_PREFIX;
    x0x_sha1_ctx ctx;
    sha1_init(&ctx);
    sha1_update(&ctx, (const uint8_t *)kPrefix, sizeof(kPrefix) - 1u);
    sha1_update(&ctx, ant_id_ptr, 64u);

    uint8_t digest[20];
    sha1_final(&ctx, digest);

    uint8_t uuid[16];
    memcpy(uuid, digest, 16u);
    /* RFC 4122 version 5 (SHA-1 name-based) & variant 1 (10xxxxxx) */
    uuid[6] = (uint8_t)((uuid[6] & 0x0Fu) | 0x50u);
    uuid[8] = (uint8_t)((uuid[8] & 0x3Fu) | 0x80u);

    if (uuid_bytes_ptr != NULL) {
        memcpy(uuid_bytes_ptr, uuid, 16u);
    }

    if (uuid_str_ptr != NULL) {
        static const char kHex[] = "0123456789abcdef";
        size_t pos = 0u;
        for (size_t i = 0; i < 16u; ++i) {
            if (i == 4u || i == 6u || i == 8u || i == 10u) {
                uuid_str_ptr[pos++] = (uint8_t)'-';
            }
            uuid_str_ptr[pos++] = (uint8_t)kHex[(uuid[i] >> 4) & 0x0Fu];
            uuid_str_ptr[pos++] = (uint8_t)kHex[uuid[i] & 0x0Fu];
        }
        if (str_written_ptr != NULL && str_written_len >= 1u) {
            str_written_ptr[0] = (uint64_t)pos;
        }
    }

    return X0X_WASM_OK;
}

/* ========================================================================= */
/* Public ABI: Navigation policy checker                                     */
/* ========================================================================= */

int32_t x0x_wasm_host_check_navigation(
    const uint8_t *expected_label_ptr, size_t expected_label_len,
    uint16_t expected_port,
    const uint8_t *url_ptr, size_t url_len,
    uint32_t is_main_frame,
    uint32_t is_target_nil,
    uint32_t is_download,
    uint32_t allow_about_blank)
{
    if (!is_valid_expected_label(expected_label_ptr, expected_label_len)
        || expected_port == 0u) {
        return X0X_WASM_NAV_DENY_INVALID;
    }
    if (is_download != 0u) {
        return X0X_WASM_NAV_DENY_DOWNLOAD;
    }
    if (is_target_nil != 0u) {
        return X0X_WASM_NAV_DENY_POPUP;
    }
    if (url_ptr == NULL || url_len == 0u || url_len > 8192u) {
        return X0X_WASM_NAV_DENY_INVALID;
    }
    for (size_t i = 0; i < url_len; ++i) {
        uint8_t b = url_ptr[i];
        if (b <= 0x20u || b >= 0x7Fu) {
            return X0X_WASM_NAV_DENY_INVALID;
        }
    }

    /* Allow exact `about:blank` during initial setup or for empty subframes.
     * All other `about:*` URLs (including `about:srcdoc`) are denied. */
    if (eq_ascii_ci(url_ptr, url_len, "about:blank")) {
        if ((is_main_frame != 0u && allow_about_blank != 0u) || is_main_frame == 0u) {
            return X0X_WASM_NAV_ALLOW;
        }
        return X0X_WASM_NAV_DENY_SCHEME;
    }

    /* Require exact `http://` scheme (case-insensitive for `http`). */
    if (url_len < 7u
        || ascii_lower(url_ptr[0]) != (uint8_t)'h'
        || ascii_lower(url_ptr[1]) != (uint8_t)'t'
        || ascii_lower(url_ptr[2]) != (uint8_t)'t'
        || ascii_lower(url_ptr[3]) != (uint8_t)'p'
        || url_ptr[4] != (uint8_t)':'
        || url_ptr[5] != (uint8_t)'/'
        || url_ptr[6] != (uint8_t)'/') {
        return X0X_WASM_NAV_DENY_SCHEME;
    }

    /* Extract authority up to first `/`, `?`, `#`, or end of URL. */
    size_t auth_start = 7u;
    size_t auth_end = auth_start;
    while (auth_end < url_len
           && url_ptr[auth_end] != (uint8_t)'/'
           && url_ptr[auth_end] != (uint8_t)'?'
           && url_ptr[auth_end] != (uint8_t)'#') {
        uint8_t c = url_ptr[auth_end];
        /* Reject userinfo (`@`) and backslash host confusion (`\`). */
        if (c == (uint8_t)'@' || c == (uint8_t)'\\') {
            return X0X_WASM_NAV_DENY_ORIGIN;
        }
        auth_end++;
    }
    if (auth_end == auth_start) {
        return X0X_WASM_NAV_DENY_ORIGIN;
    }

    /* Split authority into host and optional `:port`. Reject multiple `:`. */
    size_t colon_pos = auth_end;
    size_t colon_count = 0u;
    for (size_t i = auth_start; i < auth_end; ++i) {
        if (url_ptr[i] == (uint8_t)':') {
            colon_pos = i;
            colon_count++;
        }
    }
    if (colon_count > 1u) {
        return X0X_WASM_NAV_DENY_ORIGIN;
    }

    const uint8_t *host = url_ptr + auth_start;
    size_t host_len = (colon_count == 1u) ? (colon_pos - auth_start) : (auth_end - auth_start);
    uint16_t parsed_port = 80u;
    if (colon_count == 1u) {
        const uint8_t *port_ptr = url_ptr + colon_pos + 1u;
        size_t port_len = auth_end - (colon_pos + 1u);
        if (!parse_strict_port(port_ptr, port_len, &parsed_port)) {
            return X0X_WASM_NAV_DENY_ORIGIN;
        }
    }

    if (parsed_port != expected_port) {
        return X0X_WASM_NAV_DENY_ORIGIN;
    }
    if (!host_matches_expected(host, host_len, expected_label_ptr)) {
        return X0X_WASM_NAV_DENY_ORIGIN;
    }
    return X0X_WASM_NAV_ALLOW;
}

/* ========================================================================= */
/* Public ABI: Media capture permission checker                              */
/* ========================================================================= */

int32_t x0x_wasm_host_check_media_permission(
    const uint8_t *expected_label_ptr, size_t expected_label_len,
    uint16_t expected_port,
    const uint8_t *origin_proto_ptr, size_t origin_proto_len,
    const uint8_t *origin_host_ptr, size_t origin_host_len,
    int64_t origin_port,
    uint32_t capture_type,
    uint32_t allow_camera,
    uint32_t allow_microphone)
{
    if (!is_valid_expected_label(expected_label_ptr, expected_label_len)
        || expected_port == 0u) {
        return X0X_WASM_PERM_DENY;
    }
    if (origin_proto_ptr == NULL || !eq_ascii_ci(origin_proto_ptr, origin_proto_len, "http")) {
        return X0X_WASM_PERM_DENY;
    }
    if (!host_matches_expected(origin_host_ptr, origin_host_len, expected_label_ptr)) {
        return X0X_WASM_PERM_DENY;
    }
    int port_ok = (origin_port == (int64_t)expected_port)
               || (origin_port == 0 && expected_port == 80u);
    if (!port_ok) {
        return X0X_WASM_PERM_DENY;
    }

    if (capture_type == X0X_WASM_MEDIA_CAMERA) {
        return (allow_camera != 0u) ? X0X_WASM_PERM_GRANT : X0X_WASM_PERM_DENY;
    }
    if (capture_type == X0X_WASM_MEDIA_MICROPHONE) {
        return (allow_microphone != 0u) ? X0X_WASM_PERM_GRANT : X0X_WASM_PERM_DENY;
    }
    if (capture_type == X0X_WASM_MEDIA_CAMERA_AND_MICROPHONE) {
        return (allow_camera != 0u && allow_microphone != 0u)
            ? X0X_WASM_PERM_GRANT
            : X0X_WASM_PERM_DENY;
    }
    return X0X_WASM_PERM_DENY;
}
