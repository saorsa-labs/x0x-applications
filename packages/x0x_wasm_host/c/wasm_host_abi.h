/* Shared C11 ABI between Blood (`x0x_wasm_host.WasmHostFfi`), the pure-C11
 * cross-platform policy helpers (`wasm_host_policy.c`), the runtime-probed
 * macOS WKWebView shim (`wasm_host_mac.c`), and the Linux/Windows stub
 * (`wasm_host_stub.c`).
 *
 * Build invariants (spec D9):
 * - Zero link-time dependency on WebKit.framework, AppKit.framework, WebView2,
 *   or WebKitGTK on any OS.
 * - macOS loads Foundation, AppKit, and WebKit at runtime via dlopen and talks
 *   to them strictly through the Objective-C runtime (libobjc).
 */
#ifndef X0X_WASM_HOST_ABI_H
#define X0X_WASM_HOST_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Runtime probe status codes */
#define X0X_WASM_PROBE_UNSUPPORTED 0
#define X0X_WASM_PROBE_SUPPORTED   1

/* Navigation policy decisions */
#define X0X_WASM_NAV_DENY_INVALID  0
#define X0X_WASM_NAV_ALLOW         1
#define X0X_WASM_NAV_DENY_SCHEME   2
#define X0X_WASM_NAV_DENY_ORIGIN   3
#define X0X_WASM_NAV_DENY_DOWNLOAD 4
#define X0X_WASM_NAV_DENY_POPUP    5

/* Media capture types (aligned with Apple WKMediaCaptureType) */
#define X0X_WASM_MEDIA_CAMERA                0u
#define X0X_WASM_MEDIA_MICROPHONE            1u
#define X0X_WASM_MEDIA_CAMERA_AND_MICROPHONE 2u

/* Media permission decisions (strictly binary: never Prompt) */
#define X0X_WASM_PERM_DENY  0
#define X0X_WASM_PERM_GRANT 1

/* Run flags bitmask */
#define X0X_WASM_FLAG_ALLOW_CAMERA     (1u << 0)
#define X0X_WASM_FLAG_ALLOW_MICROPHONE (1u << 1)
#define X0X_WASM_FLAG_SELF_TEST        (1u << 2)
#define X0X_WASM_FLAG_HEADLESS         (1u << 3)

/* Return codes */
#define X0X_WASM_OK                    0
#define X0X_WASM_ERR_UNSUPPORTED      (-1)
#define X0X_WASM_ERR_INVALID_ARG      (-2)
#define X0X_WASM_ERR_PROBE_FAILED     (-3)
#define X0X_WASM_ERR_STORE_FAILED     (-4)
#define X0X_WASM_ERR_LOAD_FAILED      (-5)
#define X0X_WASM_ERR_TIMEOUT          (-6)
#define X0X_WASM_ERR_SELF_TEST_FAILED (-7)
#define X0X_WASM_ERR_RENDERER_CRASHED (-8)
#define X0X_WASM_ERR_INTERNAL         (-9)

/* Deterministic domain-separation prefix for RFC 4122 v5-style store UUID:
 * SHA-1("x0x-app-store:wkwebview-store:v1:" || canonical_64_lower_hex_ant_id)
 */
#define X0X_WASM_UUID_DOMAIN_PREFIX "x0x-app-store:wkwebview-store:v1:"

uint32_t x0x_wasm_host_is_supported(void);

int32_t x0x_wasm_host_probe(
    uint32_t *out_major_ptr, size_t out_major_len,
    uint32_t *out_minor_ptr, size_t out_minor_len,
    uint32_t *out_patch_ptr, size_t out_patch_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len);

int32_t x0x_wasm_host_derive_store_uuid(
    const uint8_t *ant_id_ptr, size_t ant_id_len,
    uint8_t *uuid_bytes_ptr, size_t uuid_bytes_len,
    uint8_t *uuid_str_ptr, size_t uuid_str_len,
    uint64_t *str_written_ptr, size_t str_written_len);

int32_t x0x_wasm_host_check_navigation(
    const uint8_t *expected_label_ptr, size_t expected_label_len,
    uint16_t expected_port,
    const uint8_t *url_ptr, size_t url_len,
    uint32_t is_main_frame,
    uint32_t is_target_nil,
    uint32_t is_download,
    uint32_t allow_about_blank);

int32_t x0x_wasm_host_check_media_permission(
    const uint8_t *expected_label_ptr, size_t expected_label_len,
    uint16_t expected_port,
    const uint8_t *origin_proto_ptr, size_t origin_proto_len,
    const uint8_t *origin_host_ptr, size_t origin_host_len,
    int64_t origin_port,
    uint32_t capture_type,
    uint32_t allow_camera,
    uint32_t allow_microphone);

int32_t x0x_wasm_host_run(
    const uint8_t *origin_ptr, size_t origin_len,
    const uint8_t *label_ptr, size_t label_len,
    uint16_t port,
    const uint8_t *ant_id_ptr, size_t ant_id_len,
    uint32_t flags,
    uint32_t timeout_ms,
    uint8_t *report_ptr, size_t report_len,
    uint64_t *report_written_ptr, size_t report_written_len);

int32_t x0x_wasm_host_reset_store(
    const uint8_t *ant_id_ptr, size_t ant_id_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len);

int32_t x0x_wasm_host_wait_no_orphans(
    const uint8_t *udf_dir_ptr, size_t udf_dir_len,
    const uint8_t *store_uuid_ptr, size_t store_uuid_len,
    uint64_t expected_web_pid,
    uint32_t timeout_ms,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len);

#ifdef __cplusplus
}
#endif

#endif /* X0X_WASM_HOST_ABI_H */
