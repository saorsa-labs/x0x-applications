/* Non-macOS stub for `packages/x0x_wasm_host` (Linux and Windows in Slice 11c).
 * Reports unsupported cleanly with zero WebView link-time dependencies and
 * zero OS side effects. Pure policy functions live in `wasm_host_policy.c`.
 */
#include "wasm_host_abi.h"

#include <string.h>

static void write_msg(
    const char *msg,
    uint8_t *out_ptr, size_t out_len,
    uint64_t *written_ptr, size_t written_len)
{
    size_t n = 0u;
    if (msg != NULL && out_ptr != NULL && out_len > 0u) {
        n = strlen(msg);
        if (n > out_len) {
            n = out_len;
        }
        memcpy(out_ptr, msg, n);
    }
    if (written_ptr != NULL && written_len >= 1u) {
        written_ptr[0] = (uint64_t)n;
    }
}

uint32_t x0x_wasm_host_is_supported(void)
{
    return 0u;
}

int32_t x0x_wasm_host_probe(
    uint32_t *out_major_ptr, size_t out_major_len,
    uint32_t *out_minor_ptr, size_t out_minor_len,
    uint32_t *out_patch_ptr, size_t out_patch_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    if (out_major_ptr != NULL && out_major_len >= 1u) {
        out_major_ptr[0] = 0u;
    }
    if (out_minor_ptr != NULL && out_minor_len >= 1u) {
        out_minor_ptr[0] = 0u;
    }
    if (out_patch_ptr != NULL && out_patch_len >= 1u) {
        out_patch_ptr[0] = 0u;
    }
    write_msg(
        "macOS WKWebView host is unsupported on this OS (use system browser path)",
        diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return X0X_WASM_PROBE_UNSUPPORTED;
}

int32_t x0x_wasm_host_run(
    const uint8_t *origin_ptr, size_t origin_len,
    const uint8_t *label_ptr, size_t label_len,
    uint16_t port,
    const uint8_t *ant_id_ptr, size_t ant_id_len,
    uint32_t flags,
    uint32_t timeout_ms,
    uint8_t *report_ptr, size_t report_len,
    uint64_t *report_written_ptr, size_t report_written_len)
{
    (void)origin_ptr;
    (void)origin_len;
    (void)label_ptr;
    (void)label_len;
    (void)port;
    (void)ant_id_ptr;
    (void)ant_id_len;
    (void)flags;
    (void)timeout_ms;
    write_msg(
        "macOS WKWebView host is unsupported on this OS",
        report_ptr, report_len, report_written_ptr, report_written_len);
    return X0X_WASM_ERR_UNSUPPORTED;
}

int32_t x0x_wasm_host_reset_store(
    const uint8_t *ant_id_ptr, size_t ant_id_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    uint8_t uuid_bytes[16];
    uint8_t uuid_str[40];
    uint64_t uuid_str_len = 0u;
    if (x0x_wasm_host_derive_store_uuid(
            ant_id_ptr, ant_id_len,
            uuid_bytes, sizeof(uuid_bytes),
            uuid_str, sizeof(uuid_str),
            &uuid_str_len, 1u) != X0X_WASM_OK || uuid_str_len != 36u) {
        write_msg(
            "ant_id must be exactly 64 lowercase hex characters",
            diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }
    write_msg(
        "in-app WebView data store reset is not available on this OS; clear site data in your browser",
        diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return X0X_WASM_ERR_UNSUPPORTED;
}

int32_t x0x_wasm_host_wait_no_orphans(
    const uint8_t *udf_dir_ptr, size_t udf_dir_len,
    const uint8_t *store_uuid_ptr, size_t store_uuid_len,
    uint64_t expected_web_pid,
    uint32_t timeout_ms,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    (void)udf_dir_ptr;
    (void)udf_dir_len;
    (void)store_uuid_ptr;
    (void)store_uuid_len;
    (void)expected_web_pid;
    (void)timeout_ms;
    write_msg(
        "unsupported",
        diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return X0X_WASM_ERR_UNSUPPORTED;
}
