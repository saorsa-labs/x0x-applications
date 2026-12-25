/* Non-Windows stub for `packages/x0x_win_sandbox`.
 * Reports unsupported cleanly with zero OS side effects so the package builds
 * and tests cleanly on macOS and Linux.
 */
#include "win_sandbox_abi.h"
#include <string.h>

static void write_diag(
    const char *msg,
    uint8_t *diag_ptr, uint64_t diag_len,
    uint64_t *written_ptr, uint64_t written_len)
{
    uint64_t n = 0;
    if (msg != NULL && diag_ptr != NULL && diag_len > 0) {
        size_t mlen = strlen(msg);
        n = (uint64_t)mlen;
        if (n > diag_len) {
            n = diag_len;
        }
        memcpy(diag_ptr, msg, (size_t)n);
    }
    if (written_ptr != NULL && written_len >= 1) {
        written_ptr[0] = n;
    }
}

uint32_t x0x_win_sandbox_is_supported(void)
{
    return 0u;
}

int32_t x0x_win_sandbox_get_system_root(
    uint8_t *out_ptr, uint64_t out_len,
    uint64_t *written_ptr, uint64_t written_len)
{
    (void)out_ptr;
    (void)out_len;
    if (written_ptr != NULL && written_len >= 1) {
        written_ptr[0] = 0;
    }
    return X0X_WIN_ERR_UNSUPPORTED;
}

int32_t x0x_win_sandbox_probe(
    const uint8_t *probe_parent_ptr, uint64_t probe_parent_len,
    uint8_t *diag_ptr, uint64_t diag_len,
    uint64_t *diag_written_ptr, uint64_t diag_written_len)
{
    (void)probe_parent_ptr;
    (void)probe_parent_len;
    write_diag(
        "Windows AppContainer/LPAC sandbox is only available on Windows",
        diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return (int32_t)X0X_WIN_MODE_UNSUPPORTED;
}

int32_t x0x_win_sandbox_spawn(
    uint32_t mode,
    const uint8_t *profile_ptr, uint64_t profile_len,
    const uint8_t *app_dir_ptr, uint64_t app_dir_len,
    const uint8_t *data_dir_ptr, uint64_t data_dir_len,
    const uint8_t *exe_rel_ptr, uint64_t exe_rel_len,
    const uint8_t *args_packed_ptr, uint64_t args_packed_len,
    uint64_t *out_handle_ptr, uint64_t out_handle_len,
    uint8_t *diag_ptr, uint64_t diag_len,
    uint64_t *diag_written_ptr, uint64_t diag_written_len)
{
    (void)mode;
    (void)profile_ptr;
    (void)profile_len;
    (void)app_dir_ptr;
    (void)app_dir_len;
    (void)data_dir_ptr;
    (void)data_dir_len;
    (void)exe_rel_ptr;
    (void)exe_rel_len;
    (void)args_packed_ptr;
    (void)args_packed_len;
    if (out_handle_ptr != NULL && out_handle_len >= 1) {
        out_handle_ptr[0] = 0u;
    }
    write_diag(
        "Windows AppContainer/LPAC sandbox is only available on Windows",
        diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return X0X_WIN_ERR_UNSUPPORTED;
}

int32_t x0x_win_sandbox_read(
    uint64_t handle,
    uint32_t stream,
    uint8_t *out_ptr, uint64_t out_len,
    uint64_t *written_ptr, uint64_t written_len)
{
    (void)handle;
    (void)stream;
    (void)out_ptr;
    (void)out_len;
    if (written_ptr != NULL && written_len >= 1) {
        written_ptr[0] = 0;
    }
    return X0X_WIN_ERR_UNSUPPORTED;
}

int32_t x0x_win_sandbox_try_wait(
    uint64_t handle,
    uint32_t *out_exit_code_ptr, uint64_t out_exit_code_len)
{
    (void)handle;
    if (out_exit_code_ptr != NULL && out_exit_code_len >= 1) {
        out_exit_code_ptr[0] = 0u;
    }
    return X0X_WIN_ERR_UNSUPPORTED;
}

int32_t x0x_win_sandbox_wait(
    uint64_t handle,
    uint32_t timeout_ms,
    uint32_t *out_exit_code_ptr, uint64_t out_exit_code_len)
{
    (void)handle;
    (void)timeout_ms;
    if (out_exit_code_ptr != NULL && out_exit_code_len >= 1) {
        out_exit_code_ptr[0] = 0u;
    }
    return X0X_WIN_ERR_UNSUPPORTED;
}

int32_t x0x_win_sandbox_abort(uint64_t handle, uint32_t exit_code)
{
    (void)handle;
    (void)exit_code;
    return X0X_WIN_ERR_UNSUPPORTED;
}

uint32_t x0x_win_sandbox_pid(uint64_t handle)
{
    (void)handle;
    return 0u;
}

int32_t x0x_win_sandbox_close(uint64_t handle)
{
    (void)handle;
    return X0X_WIN_ERR_UNSUPPORTED;
}

int32_t x0x_win_sandbox_delete_profile(
    const uint8_t *profile_ptr, uint64_t profile_len)
{
    (void)profile_ptr;
    (void)profile_len;
    return X0X_WIN_ERR_UNSUPPORTED;
}
