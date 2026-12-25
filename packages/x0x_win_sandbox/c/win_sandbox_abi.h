/* Shared C11 ABI between Blood (`x0x_win_sandbox.WinSandboxFfi`), the Windows
 * AppContainer/LPAC shim (`win_sandbox_win.c`), and the non-Windows stub
 * (`win_sandbox_stub.c`).
 */
#ifndef X0X_WIN_SANDBOX_ABI_H
#define X0X_WIN_SANDBOX_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Sandbox containment modes */
#define X0X_WIN_MODE_UNSUPPORTED   0u
#define X0X_WIN_MODE_LPAC          1u
#define X0X_WIN_MODE_APPCONTAINER  2u

/* Read stream selectors */
#define X0X_WIN_STREAM_STDOUT      1u
#define X0X_WIN_STREAM_STDERR      2u

/* Read / Wait status codes */
#define X0X_WIN_READ_WOULD_BLOCK   0
#define X0X_WIN_READ_DATA          1
#define X0X_WIN_READ_EOF           2

#define X0X_WIN_WAIT_RUNNING       0
#define X0X_WIN_WAIT_EXITED        1

/* Negative error codes */
#define X0X_WIN_ERR_UNSUPPORTED     (-1)
#define X0X_WIN_ERR_INVALID_ARG     (-2)
#define X0X_WIN_ERR_UNSAFE_PATH     (-3)
#define X0X_WIN_ERR_REPARSE_POINT   (-4)
#define X0X_WIN_ERR_PROFILE_FAILED  (-5)
#define X0X_WIN_ERR_LOOPBACK_EXEMPT (-6)
#define X0X_WIN_ERR_ACL_FAILED      (-7)
#define X0X_WIN_ERR_JOB_FAILED      (-8)
#define X0X_WIN_ERR_SPAWN_FAILED    (-9)
#define X0X_WIN_ERR_TOKEN_VERIFY    (-10)
#define X0X_WIN_ERR_PROBE_FAILED    (-11)
#define X0X_WIN_ERR_HANDLE_INVALID  (-12)
#define X0X_WIN_ERR_TABLE_FULL      (-13)
#define X0X_WIN_ERR_IO              (-14)
#define X0X_WIN_ERR_HARDLINK        (-15)

uint32_t x0x_win_sandbox_is_supported(void);

int32_t x0x_win_sandbox_get_system_root(
    uint8_t *out_ptr, size_t out_len,
    uint64_t *written_ptr, size_t written_len);

int32_t x0x_win_sandbox_probe(
    const uint8_t *probe_parent_ptr, size_t probe_parent_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len);

int32_t x0x_win_sandbox_spawn(
    uint32_t mode,
    const uint8_t *profile_ptr, size_t profile_len,
    const uint8_t *app_dir_ptr, size_t app_dir_len,
    const uint8_t *data_dir_ptr, size_t data_dir_len,
    const uint8_t *exe_rel_ptr, size_t exe_rel_len,
    const uint8_t *args_packed_ptr, size_t args_packed_len,
    uint64_t *out_handle_ptr, size_t out_handle_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len);

int32_t x0x_win_sandbox_read(
    uint64_t handle,
    uint32_t stream,
    uint8_t *out_ptr, size_t out_len,
    uint64_t *written_ptr, size_t written_len);

int32_t x0x_win_sandbox_try_wait(
    uint64_t handle,
    uint32_t *out_exit_code_ptr, size_t out_exit_code_len);

int32_t x0x_win_sandbox_wait(
    uint64_t handle,
    uint32_t timeout_ms,
    uint32_t *out_exit_code_ptr, size_t out_exit_code_len);

int32_t x0x_win_sandbox_abort(uint64_t handle, uint32_t exit_code);

uint32_t x0x_win_sandbox_pid(uint64_t handle);

int32_t x0x_win_sandbox_close(uint64_t handle);

int32_t x0x_win_sandbox_delete_profile(
    const uint8_t *profile_ptr, size_t profile_len);

#ifdef __cplusplus
}
#endif

#endif /* X0X_WIN_SANDBOX_ABI_H */
