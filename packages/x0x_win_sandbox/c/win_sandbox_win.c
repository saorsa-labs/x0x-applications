/* Windows AppContainer / LPAC sandbox shim (C11, zero inline assembly).
 *
 * Security invariants:
 * - Statically linked into the Blood binary; zero separate helper .exe.
 * - LPAC first (`PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY = OPT_OUT`);
 *   falls back ONLY to zero-capability plain AppContainer if LPAC fails its live canary
 *   AND plain AppContainer passes BOTH positive and negative canaries. Never unsandboxed.
 * - Deterministic per-app profiles (`x0x.app.<hex>`); ephemeral probe profiles
 *   (`x0x.probe.*`) are always deleted.
 * - Zero capabilities (`SECURITY_CAPABILITIES { AppContainerSid, NULL, 0, 0 }`).
 * - Pre-launch loopback exemption check via `NetworkIsolationGetAppContainerConfig`
 *   loaded strictly from System32 (`LOAD_LIBRARY_SEARCH_SYSTEM32`); refuses if exempt
 *   or if the query fails. Never adds an exemption.
 * - Handle-based protected DACLs via `SetSecurityInfo` on handles opened with
 *   `FILE_FLAG_OPEN_REPARSE_POINT`:
 *     * Install dir tree: Current user Full, SYSTEM Full, exact package SID RX ONLY.
 *     * Private data dir tree: Current user Full, SYSTEM Full, exact package SID
 *       RWX + DELETE + FILE_DELETE_CHILD, explicitly NO WRITE_DAC / WRITE_OWNER.
 * - Refuses symlinks, junctions, mount points, hard links (`nNumberOfLinks > 1` on
 *   regular files in managed install/data trees), and any reparse point on every managed
 *   component; checks `GetFinalPathNameByHandleW` stays under managed root; refuses
 *   UNC/device paths, forward slashes, ADS (`:`), trailing dots/spaces, reserved DOS
 *   names, and MAX_PATH overflows.
 * - Pre-creates `<data>\home\AppData\Local\Packages\<profile>\AC\Temp` inside the private
 *   data dir (long-path-safe via `\\?\` up to 512 WCHARs, reparse-checked against the data
 *   root and protected-DACL'd, failing closed if even the extended limit is exceeded) because
 *   Windows rewrites AppContainer/LPAC `LOCALAPPDATA` to `...\AC` and `TEMP`/`TMP` to `...\AC\Temp`.
 * - `CreateProcessW` with `EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED |
 *   CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW`, `bInheritHandles = TRUE` with
 *   `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` containing ONLY the 3 stdio handles (`NUL` stdin,
 *   anonymous stdout/stderr pipes; created non-inheritable and marked inheritable only
 *   across the locked `CreateProcessW` call), explicit sorted allowlist Unicode env block,
 *   and absolute `lpApplicationName`.
 * - Before `ResumeThread`: verifies suspended child token (`TokenIsAppContainer != 0`,
 *   exact `TokenAppContainerSid`, `TokenCapabilities.GroupCount == 0`), assigns to
 *   Job Object (`KILL_ON_JOB_CLOSE | DIE_ON_UNHANDLED_EXCEPTION | ACTIVE_PROCESS=1 |
 *   JOB_MEMORY=1GiB`, no breakaway, full CLI UI limits), verifies `IsProcessInJob`.
 *   Terminates and fails closed on any verification error.
 * - Preserves full 32-bit Windows `DWORD` exit codes.
 */

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "win_sandbox_abi.h"

#include <windows.h>
#include <aclapi.h>
#include <sddl.h>
#include <userenv.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Fallback Windows 10 SDK constants for portable C11 compilation under MSVC/clang-cl/MinGW */
#ifndef PROC_THREAD_ATTRIBUTE_HANDLE_LIST
#define PROC_THREAD_ATTRIBUTE_HANDLE_LIST 0x00020002u
#endif
#ifndef PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES
#define PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES 0x00020009u
#endif
#ifndef PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY
#define PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY 0x0002000Fu
#endif
#ifndef PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT
#define PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT 0x01u
#endif
#ifndef LOAD_LIBRARY_SEARCH_SYSTEM32
#define LOAD_LIBRARY_SEARCH_SYSTEM32 0x00000800u
#endif
#ifndef FILE_FLAG_OPEN_REPARSE_POINT
#define FILE_FLAG_OPEN_REPARSE_POINT 0x00200000u
#endif
#ifndef FILE_FLAG_BACKUP_SEMANTICS
#define FILE_FLAG_BACKUP_SEMANTICS 0x02000000u
#endif
#ifndef JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
#define JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 0x00002000u
#endif
#ifndef JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION
#define JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION 0x00000400u
#endif
#ifndef JOB_OBJECT_LIMIT_ACTIVE_PROCESS
#define JOB_OBJECT_LIMIT_ACTIVE_PROCESS 0x00000008u
#endif
#ifndef JOB_OBJECT_LIMIT_JOB_MEMORY
#define JOB_OBJECT_LIMIT_JOB_MEMORY 0x00000200u
#endif

/* All 8 CLI UI restrictions (no GUI needed for CLI apps). */
#define X0X_JOB_CLI_UI_LIMITS 0x000000FFu

/* Strictest job caps verified for Blood CLI toys: 1 active process, 1 GiB job commit cap. */
#define X0X_JOB_ACTIVE_PROCESS_LIMIT 1u
#define X0X_JOB_MEMORY_LIMIT_BYTES   ((SIZE_T)1024u * (SIZE_T)1024u * (SIZE_T)1024u)

/* Exact package SID access masks (provably free of WRITE_DAC / WRITE_OWNER). */
#define X0X_INSTALL_PKG_ACCESS \
    ((DWORD)(FILE_GENERIC_READ | FILE_GENERIC_EXECUTE) & \
     ~(DWORD)(WRITE_DAC | WRITE_OWNER | DELETE | FILE_WRITE_DATA | \
              FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | FILE_DELETE_CHILD))

#define X0X_DATA_PKG_ACCESS \
    ((DWORD)(FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | \
             DELETE | FILE_DELETE_CHILD) & \
     ~(DWORD)(WRITE_DAC | WRITE_OWNER))

_Static_assert((X0X_INSTALL_PKG_ACCESS & (WRITE_DAC | WRITE_OWNER | DELETE | FILE_WRITE_DATA | FILE_APPEND_DATA)) == 0u,
               "Install dir package SID must be strictly read/execute only");
_Static_assert((X0X_DATA_PKG_ACCESS & (WRITE_DAC | WRITE_OWNER)) == 0u,
               "Data dir package SID must never receive WRITE_DAC or WRITE_OWNER");

#define X0X_MAX_PATH_CHARS      259u
/* Win32 CreateDirectoryW without \\?\ enforces a 248-character limit (MAX_PATH - 12 including
 * NUL -> 247 WCHARs), leaving a dead band at 248-259 WCHARs if \\?\ is only added above 259. */
#define X0X_MAX_PLAIN_DIR_CHARS 247u
#define X0X_MAX_EXT_PATH_CHARS  512u
#define X0X_MAX_ROOT_DIR_CHARS  220u
#define X0X_MAX_PROBE_PARENT    150u
#define X0X_MAX_PROFILE_CHARS   64u
#define X0X_MAX_ARGS            256u
#define X0X_MAX_CMDLINE_CHARS   32000u
#define X0X_MAX_TREE_DEPTH      16u
#define X0X_MAX_TREE_NODES      4096u
#define X0X_CANARY_TIMEOUT_MS   8000u
#define X0X_MAX_CANARY_OUT      16384u

/* Dynamic signature for NetworkIsolationGetAppContainerConfig in firewallapi.dll */
typedef DWORD (WINAPI *PFN_NetworkIsolationGetAppContainerConfig)(
    DWORD *pdwNumPublicAppCs,
    PSID_AND_ATTRIBUTES *appContainerSids);

/* ---------------------------------------------------------------------------
 * Opaque ABA-safe child handle table
 * --------------------------------------------------------------------------- */
#define X0X_MAX_HANDLES 32u

typedef struct X0xWinSlot {
    bool     in_use;
    uint32_t generation;
    uint32_t mode;
    DWORD    pid;
    HANDLE   hProcess;
    HANDLE   hJob;
    HANDLE   hStdoutRead;
    HANDLE   hStderrRead;
    bool     exited;
    DWORD    exit_code;
} X0xWinSlot;

static SRWLOCK    g_table_lock = SRWLOCK_INIT;
static SRWLOCK    g_spawn_inherit_lock = SRWLOCK_INIT;
static X0xWinSlot g_slots[X0X_MAX_HANDLES];
static LONG       g_probe_seq = 0;

static uint64_t make_handle(uint32_t idx, uint32_t gen)
{
    return (((uint64_t)gen) << 32) | (uint64_t)(idx + 1u);
}

static X0xWinSlot *lookup_slot_locked(uint64_t handle)
{
    if (handle == 0u) {
        return NULL;
    }
    uint32_t low = (uint32_t)(handle & 0xFFFFFFFFu);
    uint32_t gen = (uint32_t)(handle >> 32);
    if (low == 0u || low > X0X_MAX_HANDLES || gen == 0u) {
        return NULL;
    }
    X0xWinSlot *s = &g_slots[low - 1u];
    if (!s->in_use || s->generation != gen) {
        return NULL;
    }
    return s;
}

static uint64_t register_child_handle(
    HANDLE hProcess,
    HANDLE hJob,
    HANDLE hStdoutRead,
    HANDLE hStderrRead,
    DWORD pid,
    uint32_t mode)
{
    uint64_t result = 0u;
    AcquireSRWLockExclusive(&g_table_lock);
    for (uint32_t i = 0u; i < X0X_MAX_HANDLES; ++i) {
        if (!g_slots[i].in_use) {
            uint32_t next_gen = g_slots[i].generation + 1u;
            if (next_gen == 0u) {
                next_gen = 1u;
            }
            g_slots[i].in_use = true;
            g_slots[i].generation = next_gen;
            g_slots[i].mode = mode;
            g_slots[i].pid = pid;
            g_slots[i].hProcess = hProcess;
            g_slots[i].hJob = hJob;
            g_slots[i].hStdoutRead = hStdoutRead;
            g_slots[i].hStderrRead = hStderrRead;
            g_slots[i].exited = false;
            g_slots[i].exit_code = 0u;
            result = make_handle(i, next_gen);
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_table_lock);
    return result;
}

/* ---------------------------------------------------------------------------
 * Diagnostic & UTF-8 / UTF-16 helpers
 * --------------------------------------------------------------------------- */
static void write_diag_str(
    const char *msg,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *written_ptr, size_t written_len)
{
    size_t n = 0u;
    if (msg != NULL && diag_ptr != NULL && diag_len > 0u) {
        size_t mlen = strlen(msg);
        n = mlen;
        if (n > diag_len) {
            n = diag_len;
        }
        memcpy(diag_ptr, msg, n);
    }
    if (written_ptr != NULL && written_len >= 1u) {
        written_ptr[0] = (uint64_t)n;
    }
}

static void write_diag_winerr(
    const char *prefix,
    DWORD err,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *written_ptr, size_t written_len)
{
    char buf[256];
    snprintf(buf, sizeof(buf), "%s (winerr=%lu)", prefix, (unsigned long)err);
    write_diag_str(buf, diag_ptr, diag_len, written_ptr, written_len);
}

static void write_diag_rc_or_winerr(
    const char *prefix,
    int32_t rc,
    DWORD err,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *written_ptr, size_t written_len)
{
    if (err != ERROR_SUCCESS) {
        write_diag_winerr(prefix, err, diag_ptr, diag_len, written_ptr, written_len);
    } else {
        char buf[256];
        snprintf(buf, sizeof(buf), "%s (rc=%d)", prefix, (int)rc);
        write_diag_str(buf, diag_ptr, diag_len, written_ptr, written_len);
    }
}

static void write_diag_hr(
    const char *prefix,
    HRESULT hr,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *written_ptr, size_t written_len)
{
    char buf[256];
    snprintf(buf, sizeof(buf), "%s (hr=0x%08lX)", prefix, (unsigned long)hr);
    write_diag_str(buf, diag_ptr, diag_len, written_ptr, written_len);
}

static bool utf8_to_wide_buf(
    const uint8_t *src, size_t src_len,
    WCHAR *dst, size_t dst_cap, size_t *out_wlen)
{
    if (dst == NULL || dst_cap == 0u) {
        return false;
    }
    if (src_len == 0u) {
        dst[0] = L'\0';
        if (out_wlen != NULL) {
            *out_wlen = 0u;
        }
        return true;
    }
    if (src == NULL || src_len > 65536u) {
        return false;
    }
    for (size_t i = 0u; i < src_len; ++i) {
        if (src[i] == 0u) {
            return false; /* Refuse embedded NUL */
        }
    }
    int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        (const char *)src, (int)src_len,
        NULL, 0);
    if (needed <= 0 || (size_t)needed >= dst_cap) {
        return false;
    }
    int got = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        (const char *)src, (int)src_len,
        dst, (int)(dst_cap - 1u));
    if (got != needed) {
        return false;
    }
    dst[got] = L'\0';
    if (out_wlen != NULL) {
        *out_wlen = (size_t)got;
    }
    return true;
}

static WCHAR *utf8_to_wide_alloc(const uint8_t *src, size_t src_len, size_t *out_wlen)
{
    if (src_len == 0u) {
        WCHAR *empty = (WCHAR *)calloc(1u, sizeof(WCHAR));
        if (out_wlen != NULL) {
            *out_wlen = 0u;
        }
        return empty;
    }
    if (src == NULL || src_len > 65536u) {
        return NULL;
    }
    for (size_t i = 0u; i < src_len; ++i) {
        if (src[i] == 0u) {
            return NULL;
        }
    }
    int needed = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        (const char *)src, (int)src_len,
        NULL, 0);
    if (needed <= 0) {
        return NULL;
    }
    WCHAR *buf = (WCHAR *)calloc((size_t)needed + 1u, sizeof(WCHAR));
    if (buf == NULL) {
        return NULL;
    }
    int got = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS,
        (const char *)src, (int)src_len,
        buf, needed);
    if (got != needed) {
        free(buf);
        return NULL;
    }
    buf[got] = L'\0';
    if (out_wlen != NULL) {
        *out_wlen = (size_t)got;
    }
    return buf;
}

static bool wide_to_utf8_slice(
    const WCHAR *src,
    uint8_t *dst, size_t dst_cap, uint64_t *out_len)
{
    if (src == NULL || dst == NULL || dst_cap == 0u) {
        return false;
    }
    size_t wlen = wcslen(src);
    if (wlen == 0u || wlen > (size_t)INT_MAX) {
        return false;
    }
    int needed = WideCharToMultiByte(CP_UTF8, 0, src, (int)wlen, NULL, 0, NULL, NULL);
    if (needed <= 0 || (size_t)needed > dst_cap) {
        return false;
    }
    int got = WideCharToMultiByte(CP_UTF8, 0, src, (int)wlen, (char *)dst, needed, NULL, NULL);
    if (got != needed) {
        return false;
    }
    if (out_len != NULL) {
        *out_len = (uint64_t)got;
    }
    return true;
}

/* ---------------------------------------------------------------------------
 * Strict Windows path, profile, and DOS reserved-name validation
 * --------------------------------------------------------------------------- */
static WCHAR ascii_lower_w(WCHAR c)
{
    if (c >= L'A' && c <= L'Z') {
        return (WCHAR)(c + (L'a' - L'A'));
    }
    return c;
}

static bool is_ascii_alpha_w(WCHAR c)
{
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

static bool wcs_ieq_n(const WCHAR *a, size_t a_len, const WCHAR *lit)
{
    size_t lit_len = wcslen(lit);
    if (a_len != lit_len) {
        return false;
    }
    for (size_t i = 0u; i < lit_len; ++i) {
        if (ascii_lower_w(a[i]) != ascii_lower_w(lit[i])) {
            return false;
        }
    }
    return true;
}

static bool is_reserved_dos_segment_w(const WCHAR *seg, size_t len)
{
    /* Inspect stem before first '.', trimming trailing spaces (e.g. "CON .txt") */
    size_t stem_len = len;
    for (size_t i = 0u; i < len; ++i) {
        if (seg[i] == L'.') {
            stem_len = i;
            break;
        }
    }
    while (stem_len > 0u && seg[stem_len - 1u] == L' ') {
        stem_len--;
    }
    if (stem_len == 0u) {
        return false;
    }
    if (wcs_ieq_n(seg, stem_len, L"con") ||
        wcs_ieq_n(seg, stem_len, L"prn") ||
        wcs_ieq_n(seg, stem_len, L"aux") ||
        wcs_ieq_n(seg, stem_len, L"nul") ||
        wcs_ieq_n(seg, stem_len, L"conin$") ||
        wcs_ieq_n(seg, stem_len, L"conout$")) {
        return true;
    }
    if (stem_len == 4u) {
        WCHAR d = seg[3];
        /* Win32 also reserves COM/LPT followed by the superscript digits
         * U+00B9 (SUPERSCRIPT ONE), U+00B2 (SUPERSCRIPT TWO), and U+00B3 (SUPERSCRIPT THREE). */
        if ((d >= L'1' && d <= L'9') ||
            d == (WCHAR)0x00B9u || d == (WCHAR)0x00B2u || d == (WCHAR)0x00B3u) {
            if ((ascii_lower_w(seg[0]) == L'c' && ascii_lower_w(seg[1]) == L'o' && ascii_lower_w(seg[2]) == L'm') ||
                (ascii_lower_w(seg[0]) == L'l' && ascii_lower_w(seg[1]) == L'p' && ascii_lower_w(seg[2]) == L't')) {
                return true;
            }
        }
    }
    return false;
}

static bool validate_win_abs_path_w(const WCHAR *path, size_t max_chars)
{
    if (path == NULL) {
        return false;
    }
    size_t len = wcslen(path);
    if (len < 4u || len > max_chars || len > X0X_MAX_PATH_CHARS) {
        return false;
    }
    /* Reject leading/trailing whitespace */
    if (path[0] == L' ' || path[0] == L'\t' || path[len - 1u] == L' ' || path[len - 1u] == L'\t') {
        return false;
    }
    /* Require drive-rooted path X:\... (refuses UNC \\, \\?\, \\.\, \??\, relative paths) */
    if (!is_ascii_alpha_w(path[0]) || path[1] != L':' || path[2] != L'\\') {
        return false;
    }
    if (path[len - 1u] == L'\\') {
        return false;
    }
    for (size_t i = 0u; i < len; ++i) {
        WCHAR c = path[i];
        if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
        if (c == L'/' || c == L'"' || c == L'\'' || c == L'<' || c == L'>' ||
            c == L'|' || c == L'?' || c == L'*') {
            return false;
        }
        if (i >= 2u && c == L':') {
            return false; /* Refuse Alternate Data Streams (ADS) */
        }
    }
    size_t start = 3u;
    for (size_t i = 3u; i <= len; ++i) {
        if (i == len || path[i] == L'\\') {
            size_t seg_len = i - start;
            if (seg_len == 0u) {
                return false; /* Empty segment (\\) */
            }
            const WCHAR *seg = path + start;
            if ((seg_len == 1u && seg[0] == L'.') ||
                (seg_len == 2u && seg[0] == L'.' && seg[1] == L'.')) {
                return false;
            }
            if (seg[seg_len - 1u] == L'.' || seg[seg_len - 1u] == L' ') {
                return false; /* Refuse trailing dot or space */
            }
            if (is_reserved_dos_segment_w(seg, seg_len)) {
                return false;
            }
            start = i + 1u;
        }
    }
    return true;
}

static bool validate_rel_path_to_win_w(const WCHAR *rel, WCHAR *out_win_rel, size_t out_cap)
{
    if (rel == NULL || out_win_rel == NULL || out_cap == 0u) {
        return false;
    }
    size_t len = wcslen(rel);
    if (len == 0u || len >= out_cap || len > X0X_MAX_PATH_CHARS) {
        return false;
    }
    if (rel[0] == L'/' || rel[0] == L'\\' || rel[0] == L'-' || rel[0] == L' ' || rel[len - 1u] == L' ') {
        return false;
    }
    if (rel[len - 1u] == L'/' || rel[len - 1u] == L'\\') {
        return false;
    }
    for (size_t i = 0u; i < len; ++i) {
        WCHAR c = rel[i];
        if (c < 0x20u || c == 0x7Fu) {
            return false;
        }
        if (c == L'\\' || c == L':' || c == L'"' || c == L'\'' ||
            c == L'<' || c == L'>' || c == L'|' || c == L'?' || c == L'*') {
            return false;
        }
        out_win_rel[i] = (c == L'/') ? L'\\' : c;
    }
    out_win_rel[len] = L'\0';

    size_t start = 0u;
    for (size_t i = 0u; i <= len; ++i) {
        if (i == len || out_win_rel[i] == L'\\') {
            size_t seg_len = i - start;
            if (seg_len == 0u) {
                return false;
            }
            const WCHAR *seg = out_win_rel + start;
            if ((seg_len == 1u && seg[0] == L'.') ||
                (seg_len == 2u && seg[0] == L'.' && seg[1] == L'.')) {
                return false;
            }
            if (seg[seg_len - 1u] == L'.' || seg[seg_len - 1u] == L' ') {
                return false;
            }
            if (is_reserved_dos_segment_w(seg, seg_len)) {
                return false;
            }
            start = i + 1u;
        }
    }
    return true;
}

static bool validate_profile_name_w(const WCHAR *name)
{
    if (name == NULL) {
        return false;
    }
    size_t len = wcslen(name);
    if (len < 4u || len > X0X_MAX_PROFILE_CHARS) {
        return false;
    }
    if (name[0] == L'.' || name[len - 1u] == L'.') {
        return false;
    }
    for (size_t i = 0u; i < len; ++i) {
        WCHAR c = name[i];
        bool ok = (c >= L'a' && c <= L'z') ||
                  (c >= L'A' && c <= L'Z') ||
                  (c >= L'0' && c <= L'9') ||
                  c == L'.' || c == L'-' || c == L'_';
        if (!ok) {
            return false;
        }
    }
    return true;
}

static bool join_win_paths_limit_w(
    const WCHAR *base,
    const WCHAR *child,
    size_t max_chars,
    WCHAR *out,
    size_t out_cap)
{
    size_t blen = wcslen(base);
    size_t clen = wcslen(child);
    if (blen + 1u + clen >= out_cap || blen + 1u + clen > max_chars) {
        return false;
    }
    memcpy(out, base, blen * sizeof(WCHAR));
    out[blen] = L'\\';
    memcpy(out + blen + 1u, child, (clen + 1u) * sizeof(WCHAR));
    return true;
}

static bool join_win_paths_w(const WCHAR *base, const WCHAR *child, WCHAR *out, size_t out_cap)
{
    return join_win_paths_limit_w(base, child, X0X_MAX_PATH_CHARS, out, out_cap);
}

/* Returns `dos_path` directly when shorter than Win32's 248-char directory limit
 * (`<= X0X_MAX_PLAIN_DIR_CHARS`, i.e. `< 248` WCHARs), or formats an extended-length Win32
 * path (`\\?\X:\...`) into `ext_buf` when in `[248, X0X_MAX_EXT_PATH_CHARS]`. This avoids
 * `CreateDirectoryW`'s 248-259 WCHAR dead band (`ERROR_FILENAME_EXCED_RANGE`) while keeping
 * shorter paths on the plain Win32 form. Input MUST already be a validated drive-rooted DOS
 * path (`X:\...`, no `/`, `.`, or `..`). */
static const WCHAR *select_win_api_path_w(
    const WCHAR *dos_path,
    WCHAR *ext_buf,
    size_t ext_cap)
{
    if (dos_path == NULL) {
        return NULL;
    }
    size_t len = wcslen(dos_path);
    if (len < 4u || len > X0X_MAX_EXT_PATH_CHARS) {
        return NULL;
    }
    if (len <= X0X_MAX_PLAIN_DIR_CHARS) {
        return dos_path;
    }
    if (!is_ascii_alpha_w(dos_path[0]) || dos_path[1] != L':' || dos_path[2] != L'\\') {
        return NULL;
    }
    if (len + 5u > ext_cap) {
        return NULL;
    }
    ext_buf[0] = L'\\';
    ext_buf[1] = L'\\';
    ext_buf[2] = L'?';
    ext_buf[3] = L'\\';
    memcpy(ext_buf + 4u, dos_path, (len + 1u) * sizeof(WCHAR));
    return ext_buf;
}

/* NTFS-style case-insensitive equality of the first `n` WCHARs of `a` and `b`.
 * CompareStringOrdinal(..., bIgnoreCase = TRUE) folds case with the OS uppercase table, matching
 * how NTFS resolves non-ASCII names (e.g. U+00C9 vs U+00E9 name the same directory). ASCII-only
 * folding would let two spellings of one NTFS directory evade the app/data overlap and final-path
 * containment checks. */
static bool wcs_ntfs_ieq_n(const WCHAR *a, const WCHAR *b, size_t n)
{
    if (n == 0u) {
        return true;
    }
    if (n > (size_t)INT_MAX) {
        return false;
    }
    return CompareStringOrdinal(a, (int)n, b, (int)n, TRUE) == CSTR_EQUAL;
}

static bool path_is_equal_or_under_ci_w(const WCHAR *child, const WCHAR *root)
{
    size_t rlen = wcslen(root);
    size_t clen = wcslen(child);
    if (clen < rlen) {
        return false;
    }
    if (!wcs_ntfs_ieq_n(child, root, rlen)) {
        return false;
    }
    return (clen == rlen) || (child[rlen] == L'\\');
}

/* ---------------------------------------------------------------------------
 * Reparse-point refusal & handle-based final path verification
 * --------------------------------------------------------------------------- */
static bool get_final_dos_path_limit_w(
    HANDLE h,
    WCHAR *out_path,
    size_t out_cap,
    size_t max_chars)
{
    WCHAR raw[X0X_MAX_EXT_PATH_CHARS + 16u];
    DWORD n = GetFinalPathNameByHandleW(h, raw, (DWORD)(sizeof(raw) / sizeof(raw[0])),
                                        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (n == 0u || n >= (DWORD)(sizeof(raw) / sizeof(raw[0]))) {
        return false;
    }
    /* Must begin with \\?\X:\ (refuse \\?\UNC\... or unexpected volume forms) */
    if (n < 7u || raw[0] != L'\\' || raw[1] != L'\\' || raw[2] != L'?' || raw[3] != L'\\') {
        return false;
    }
    const WCHAR *dos = raw + 4u;
    size_t dlen = wcslen(dos);
    if (dlen < 4u || dlen >= out_cap || dlen > max_chars || dlen > X0X_MAX_EXT_PATH_CHARS) {
        return false;
    }
    if (!is_ascii_alpha_w(dos[0]) || dos[1] != L':' || dos[2] != L'\\') {
        return false;
    }
    memcpy(out_path, dos, (dlen + 1u) * sizeof(WCHAR));
    return true;
}

/* Verifies that EVERY existing component along `path` (from `X:\<comp1>` to leaf)
 * is NOT a reparse point (refusing symlinks, junctions, and mount points). */
static int32_t check_components_no_reparse_limit_w(
    const WCHAR *path,
    bool require_all_exist,
    size_t max_chars)
{
    size_t len = wcslen(path);
    WCHAR prefix[X0X_MAX_EXT_PATH_CHARS + 2u];
    WCHAR ext_buf[X0X_MAX_EXT_PATH_CHARS + 8u];
    if (len < 4u || len > max_chars || len > X0X_MAX_EXT_PATH_CHARS) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    for (size_t i = 3u; i <= len; ++i) {
        if (i == len || path[i] == L'\\') {
            memcpy(prefix, path, i * sizeof(WCHAR));
            prefix[i] = L'\0';
            const WCHAR *api_prefix = select_win_api_path_w(prefix, ext_buf, sizeof(ext_buf) / sizeof(ext_buf[0]));
            if (api_prefix == NULL) {
                return X0X_WIN_ERR_UNSAFE_PATH;
            }
            HANDLE h = CreateFileW(
                api_prefix,
                FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                NULL,
                OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                NULL);
            if (h == INVALID_HANDLE_VALUE) {
                DWORD e = GetLastError();
                if (!require_all_exist && (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND)) {
                    /* Remaining components don't exist yet; stop here. */
                    return 0;
                }
                return X0X_WIN_ERR_UNSAFE_PATH;
            }
            BY_HANDLE_FILE_INFORMATION bhfi;
            BOOL ok = GetFileInformationByHandle(h, &bhfi);
            CloseHandle(h);
            if (!ok) {
                return X0X_WIN_ERR_IO;
            }
            if ((bhfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
                return X0X_WIN_ERR_REPARSE_POINT;
            }
            if (i < len && (bhfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
                return X0X_WIN_ERR_UNSAFE_PATH;
            }
        }
    }
    return 0;
}

static int32_t check_components_no_reparse_w(const WCHAR *path, bool require_all_exist)
{
    return check_components_no_reparse_limit_w(path, require_all_exist, X0X_MAX_PATH_CHARS);
}

static int32_t open_verified_handle_limit_w(
    const WCHAR *path,
    DWORD desired_access,
    bool expect_dir,
    bool refuse_hardlinks,
    const WCHAR *required_root_final, /* NULL to skip containment check */
    size_t max_final_chars,
    HANDLE *out_handle,
    WCHAR *out_final,
    size_t out_final_cap,
    DWORD *out_winerr)
{
    *out_handle = INVALID_HANDLE_VALUE;
    if (out_winerr != NULL) {
        *out_winerr = ERROR_SUCCESS;
    }
    WCHAR ext_buf[X0X_MAX_EXT_PATH_CHARS + 8u];
    const WCHAR *api_path = select_win_api_path_w(path, ext_buf, sizeof(ext_buf) / sizeof(ext_buf[0]));
    if (api_path == NULL) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    DWORD flags = FILE_FLAG_OPEN_REPARSE_POINT;
    if (expect_dir) {
        flags |= FILE_FLAG_BACKUP_SEMANTICS;
    }
    HANDLE h = CreateFileW(
        api_path,
        desired_access | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_EXISTING,
        flags,
        NULL);
    if (h == INVALID_HANDLE_VALUE) {
        if (out_winerr != NULL) {
            *out_winerr = GetLastError();
        }
        return X0X_WIN_ERR_IO;
    }
    BY_HANDLE_FILE_INFORMATION bhfi;
    if (!GetFileInformationByHandle(h, &bhfi)) {
        DWORD e = GetLastError();
        CloseHandle(h);
        if (out_winerr != NULL) {
            *out_winerr = e;
        }
        return X0X_WIN_ERR_IO;
    }
    if ((bhfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        CloseHandle(h);
        return X0X_WIN_ERR_REPARSE_POINT;
    }
    bool is_dir = (bhfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
    if (is_dir != expect_dir) {
        CloseHandle(h);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    if (!expect_dir && refuse_hardlinks && bhfi.nNumberOfLinks > 1u) {
        CloseHandle(h);
        return X0X_WIN_ERR_HARDLINK;
    }
    WCHAR final_buf[X0X_MAX_EXT_PATH_CHARS + 2u];
    if (!get_final_dos_path_limit_w(h, final_buf, sizeof(final_buf) / sizeof(final_buf[0]), max_final_chars)) {
        DWORD e = GetLastError();
        CloseHandle(h);
        if (out_winerr != NULL) {
            *out_winerr = e;
        }
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    if (required_root_final != NULL && !path_is_equal_or_under_ci_w(final_buf, required_root_final)) {
        CloseHandle(h);
        return X0X_WIN_ERR_REPARSE_POINT;
    }
    if (out_final != NULL && out_final_cap > 0u) {
        size_t flen = wcslen(final_buf);
        if (flen >= out_final_cap) {
            CloseHandle(h);
            return X0X_WIN_ERR_UNSAFE_PATH;
        }
        memcpy(out_final, final_buf, (flen + 1u) * sizeof(WCHAR));
    }
    *out_handle = h;
    return 0;
}

static int32_t open_verified_handle_w(
    const WCHAR *path,
    DWORD desired_access,
    bool expect_dir,
    bool refuse_hardlinks,
    const WCHAR *required_root_final, /* NULL to skip containment check */
    HANDLE *out_handle,
    WCHAR *out_final,
    size_t out_final_cap,
    DWORD *out_winerr)
{
    return open_verified_handle_limit_w(
        path, desired_access, expect_dir, refuse_hardlinks, required_root_final,
        X0X_MAX_PATH_CHARS, out_handle, out_final, out_final_cap, out_winerr);
}

static int32_t ensure_dir_no_reparse_limit_w(
    const WCHAR *path,
    const WCHAR *required_root_final,
    size_t max_chars,
    WCHAR *out_final,
    size_t out_final_cap)
{
    int32_t rc = check_components_no_reparse_limit_w(path, false, max_chars);
    if (rc != 0) {
        return rc;
    }
    WCHAR ext_buf[X0X_MAX_EXT_PATH_CHARS + 8u];
    const WCHAR *api_path = select_win_api_path_w(path, ext_buf, sizeof(ext_buf) / sizeof(ext_buf[0]));
    if (api_path == NULL) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    if (!CreateDirectoryW(api_path, NULL)) {
        DWORD e = GetLastError();
        if (e != ERROR_ALREADY_EXISTS) {
            return X0X_WIN_ERR_IO;
        }
    }
    HANDLE h = INVALID_HANDLE_VALUE;
    rc = open_verified_handle_limit_w(
        path, 0u, true, false, required_root_final, max_chars, &h, out_final, out_final_cap, NULL);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
    }
    return rc;
}

static int32_t ensure_dir_no_reparse_w(
    const WCHAR *path,
    const WCHAR *required_root_final,
    WCHAR *out_final,
    size_t out_final_cap)
{
    return ensure_dir_no_reparse_limit_w(path, required_root_final, X0X_MAX_PATH_CHARS, out_final, out_final_cap);
}

/* ---------------------------------------------------------------------------
 * SID & Handle-based protected DACL helpers (`SetSecurityInfo`)
 * --------------------------------------------------------------------------- */
static bool get_current_user_sid(PSID *out_sid, void **out_buf)
{
    *out_sid = NULL;
    *out_buf = NULL;
    HANDLE hToken = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return false;
    }
    DWORD needed = 0u;
    GetTokenInformation(hToken, TokenUser, NULL, 0u, &needed);
    if (needed == 0u || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        CloseHandle(hToken);
        return false;
    }
    void *buf = malloc((size_t)needed);
    if (buf == NULL) {
        CloseHandle(hToken);
        return false;
    }
    if (!GetTokenInformation(hToken, TokenUser, buf, needed, &needed)) {
        free(buf);
        CloseHandle(hToken);
        return false;
    }
    CloseHandle(hToken);
    TOKEN_USER *tu = (TOKEN_USER *)buf;
    if (tu->User.Sid == NULL || !IsValidSid(tu->User.Sid)) {
        free(buf);
        return false;
    }
    *out_sid = tu->User.Sid;
    *out_buf = buf;
    return true;
}

static bool get_local_system_sid(BYTE *sid_buf, DWORD *sid_len)
{
    *sid_len = SECURITY_MAX_SID_SIZE;
    return CreateWellKnownSid(WinLocalSystemSid, NULL, (PSID)sid_buf, sid_len) != FALSE;
}

static DWORD apply_protected_dacl_handle(
    HANDLE h,
    PSID user_sid,
    PSID system_sid,
    PSID pkg_sid, /* NULL for outside canary file (user + SYSTEM only) */
    DWORD pkg_access,
    bool is_dir)
{
    EXPLICIT_ACCESSW ea[3];
    memset(ea, 0, sizeof(ea));
    DWORD inh = is_dir ? (CONTAINER_INHERIT_ACE | OBJECT_INHERIT_ACE) : NO_INHERITANCE;

    ea[0].grfAccessPermissions = FILE_ALL_ACCESS;
    ea[0].grfAccessMode = SET_ACCESS;
    ea[0].grfInheritance = inh;
    ea[0].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[0].Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea[0].Trustee.ptstrName = (LPWSTR)user_sid;

    ea[1].grfAccessPermissions = FILE_ALL_ACCESS;
    ea[1].grfAccessMode = SET_ACCESS;
    ea[1].grfInheritance = inh;
    ea[1].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[1].Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ea[1].Trustee.ptstrName = (LPWSTR)system_sid;

    ULONG count = 2u;
    if (pkg_sid != NULL) {
        ea[2].grfAccessPermissions = pkg_access;
        ea[2].grfAccessMode = SET_ACCESS;
        ea[2].grfInheritance = inh;
        ea[2].Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea[2].Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
        ea[2].Trustee.ptstrName = (LPWSTR)pkg_sid;
        count = 3u;
    }

    PACL pDacl = NULL;
    DWORD err = SetEntriesInAclW(count, ea, NULL, &pDacl);
    if (err != ERROR_SUCCESS || pDacl == NULL) {
        if (pDacl != NULL) {
            LocalFree(pDacl);
        }
        return (err != ERROR_SUCCESS) ? err : ERROR_ACCESS_DENIED;
    }
    err = SetSecurityInfo(
        h,
        SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
        NULL,
        NULL,
        pDacl,
        NULL);
    LocalFree(pDacl);
    return err;
}

/* Read-only preflight walk: verifies every directory and file in the tree is free of
 * reparse points, stays inside `root_final`, and respects depth/node limits BEFORE any
 * DACL is modified on disk. Fails closed on any enumeration error != ERROR_NO_MORE_FILES. */
static int32_t validate_tree_no_reparse_w(
    const WCHAR *dir_path,
    const WCHAR *root_final,
    uint32_t depth,
    uint32_t *node_count,
    DWORD *out_winerr)
{
    if (depth > X0X_MAX_TREE_DEPTH || *node_count >= X0X_MAX_TREE_NODES) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    (*node_count)++;

    HANDLE hDir = INVALID_HANDLE_VALUE;
    int32_t rc = open_verified_handle_limit_w(
        dir_path, 0u, true, false, root_final, X0X_MAX_EXT_PATH_CHARS, &hDir, NULL, 0u, out_winerr);
    if (rc != 0) {
        return rc;
    }
    CloseHandle(hDir);

    WCHAR pattern[X0X_MAX_EXT_PATH_CHARS + 4u];
    WCHAR ext_pattern[X0X_MAX_EXT_PATH_CHARS + 8u];
    if (!join_win_paths_limit_w(dir_path, L"*", X0X_MAX_EXT_PATH_CHARS, pattern, sizeof(pattern) / sizeof(pattern[0]))) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    const WCHAR *api_pattern = select_win_api_path_w(pattern, ext_pattern, sizeof(ext_pattern) / sizeof(ext_pattern[0]));
    if (api_pattern == NULL) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    WIN32_FIND_DATAW fd;
    HANDLE hFind = FindFirstFileW(api_pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND) {
            return 0;
        }
        if (out_winerr != NULL) {
            *out_winerr = e;
        }
        return X0X_WIN_ERR_IO;
    }

    int32_t result = 0;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
            result = X0X_WIN_ERR_REPARSE_POINT;
            break;
        }
        WCHAR child[X0X_MAX_EXT_PATH_CHARS + 2u];
        if (!join_win_paths_limit_w(dir_path, fd.cFileName, X0X_MAX_EXT_PATH_CHARS, child, sizeof(child) / sizeof(child[0]))) {
            result = X0X_WIN_ERR_UNSAFE_PATH;
            break;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            result = validate_tree_no_reparse_w(
                child, root_final, depth + 1u, node_count, out_winerr);
            if (result != 0) {
                break;
            }
        } else {
            if (*node_count >= X0X_MAX_TREE_NODES) {
                result = X0X_WIN_ERR_UNSAFE_PATH;
                break;
            }
            (*node_count)++;
            HANDLE hFile = INVALID_HANDLE_VALUE;
            result = open_verified_handle_limit_w(
                child, 0u, false, true, root_final, X0X_MAX_EXT_PATH_CHARS, &hFile, NULL, 0u, out_winerr);
            if (result != 0) {
                break;
            }
            CloseHandle(hFile);
        }
    } while (FindNextFileW(hFind, &fd));

    if (result == 0) {
        DWORD e = GetLastError();
        if (e != ERROR_NO_MORE_FILES) {
            if (out_winerr != NULL) {
                *out_winerr = e;
            }
            result = X0X_WIN_ERR_IO;
        }
    }
    FindClose(hFind);
    return result;
}

static int32_t apply_tree_dacl_w(
    const WCHAR *dir_path,
    const WCHAR *root_final,
    PSID user_sid,
    PSID system_sid,
    PSID pkg_sid,
    DWORD pkg_access,
    uint32_t depth,
    uint32_t *node_count,
    DWORD *out_winerr)
{
    if (depth > X0X_MAX_TREE_DEPTH || *node_count >= X0X_MAX_TREE_NODES) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    (*node_count)++;

    HANDLE hDir = INVALID_HANDLE_VALUE;
    int32_t rc = open_verified_handle_limit_w(
        dir_path, READ_CONTROL | WRITE_DAC, true, false, root_final, X0X_MAX_EXT_PATH_CHARS, &hDir, NULL, 0u, out_winerr);
    if (rc != 0) {
        return rc;
    }
    DWORD dacl_err = apply_protected_dacl_handle(hDir, user_sid, system_sid, pkg_sid, pkg_access, true);
    CloseHandle(hDir);
    if (dacl_err != ERROR_SUCCESS) {
        if (out_winerr != NULL) {
            *out_winerr = dacl_err;
        }
        return X0X_WIN_ERR_ACL_FAILED;
    }

    WCHAR pattern[X0X_MAX_EXT_PATH_CHARS + 4u];
    WCHAR ext_pattern[X0X_MAX_EXT_PATH_CHARS + 8u];
    if (!join_win_paths_limit_w(dir_path, L"*", X0X_MAX_EXT_PATH_CHARS, pattern, sizeof(pattern) / sizeof(pattern[0]))) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    const WCHAR *api_pattern = select_win_api_path_w(pattern, ext_pattern, sizeof(ext_pattern) / sizeof(ext_pattern[0]));
    if (api_pattern == NULL) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    WIN32_FIND_DATAW fd;
    HANDLE hFind = FindFirstFileW(api_pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND) {
            return 0;
        }
        if (out_winerr != NULL) {
            *out_winerr = e;
        }
        return X0X_WIN_ERR_IO;
    }

    int32_t result = 0;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
            result = X0X_WIN_ERR_REPARSE_POINT;
            break;
        }
        WCHAR child[X0X_MAX_EXT_PATH_CHARS + 2u];
        if (!join_win_paths_limit_w(dir_path, fd.cFileName, X0X_MAX_EXT_PATH_CHARS, child, sizeof(child) / sizeof(child[0]))) {
            result = X0X_WIN_ERR_UNSAFE_PATH;
            break;
        }
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            result = apply_tree_dacl_w(
                child, root_final, user_sid, system_sid, pkg_sid, pkg_access,
                depth + 1u, node_count, out_winerr);
            if (result != 0) {
                break;
            }
        } else {
            if (*node_count >= X0X_MAX_TREE_NODES) {
                result = X0X_WIN_ERR_UNSAFE_PATH;
                break;
            }
            (*node_count)++;
            HANDLE hFile = INVALID_HANDLE_VALUE;
            result = open_verified_handle_limit_w(
                child, READ_CONTROL | WRITE_DAC, false, true, root_final, X0X_MAX_EXT_PATH_CHARS, &hFile, NULL, 0u, out_winerr);
            if (result != 0) {
                break;
            }
            DWORD f_err = apply_protected_dacl_handle(hFile, user_sid, system_sid, pkg_sid, pkg_access, false);
            CloseHandle(hFile);
            if (f_err != ERROR_SUCCESS) {
                if (out_winerr != NULL) {
                    *out_winerr = f_err;
                }
                result = X0X_WIN_ERR_ACL_FAILED;
                break;
            }
        }
    } while (FindNextFileW(hFind, &fd));

    if (result == 0) {
        DWORD e = GetLastError();
        if (e != ERROR_NO_MORE_FILES) {
            if (out_winerr != NULL) {
                *out_winerr = e;
            }
            result = X0X_WIN_ERR_IO;
        }
    }
    FindClose(hFind);
    return result;
}

/* ---------------------------------------------------------------------------
 * Pre-launch loopback exemption check (fail-closed)
 * --------------------------------------------------------------------------- */
static void free_exempt_sid_array(DWORD num_exempt, PSID_AND_ATTRIBUTES exempt_sids)
{
    if (exempt_sids == NULL) {
        return;
    }
    HANDLE heap = GetProcessHeap();
    for (DWORD i = 0u; i < num_exempt; ++i) {
        if (exempt_sids[i].Sid != NULL) {
            HeapFree(heap, 0, exempt_sids[i].Sid);
        }
    }
    HeapFree(heap, 0, exempt_sids);
}

static int32_t verify_not_loopback_exempt(
    PSID pkg_sid,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    HMODULE hFw = LoadLibraryExW(L"firewallapi.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (hFw == NULL) {
        write_diag_winerr("failed to load firewallapi.dll from System32", GetLastError(),
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_LOOPBACK_EXEMPT;
    }
    PFN_NetworkIsolationGetAppContainerConfig pfn =
        (PFN_NetworkIsolationGetAppContainerConfig)(void *)GetProcAddress(
            hFw, "NetworkIsolationGetAppContainerConfig");
    if (pfn == NULL) {
        DWORD e = GetLastError();
        FreeLibrary(hFw);
        write_diag_winerr("NetworkIsolationGetAppContainerConfig unavailable", e,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_LOOPBACK_EXEMPT;
    }

    DWORD num_exempt = 0u;
    PSID_AND_ATTRIBUTES exempt_sids = NULL;
    DWORD err = pfn(&num_exempt, &exempt_sids);
    if (err != ERROR_SUCCESS) {
        free_exempt_sid_array(num_exempt, exempt_sids);
        FreeLibrary(hFw);
        write_diag_winerr("NetworkIsolationGetAppContainerConfig failed", err,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_LOOPBACK_EXEMPT;
    }

    if (num_exempt > 0u && exempt_sids == NULL) {
        FreeLibrary(hFw);
        write_diag_str("NetworkIsolationGetAppContainerConfig returned count > 0 with NULL SID array",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_LOOPBACK_EXEMPT;
    }

    bool found = false;
    for (DWORD i = 0u; i < num_exempt; ++i) {
        if (exempt_sids[i].Sid != NULL &&
            IsValidSid(exempt_sids[i].Sid) && EqualSid(exempt_sids[i].Sid, pkg_sid)) {
            found = true;
            break;
        }
    }
    free_exempt_sid_array(num_exempt, exempt_sids);
    FreeLibrary(hFw);

    if (found) {
        write_diag_str("AppContainer SID is in the Windows loopback exemption list; refusing launch",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_LOOPBACK_EXEMPT;
    }
    return 0;
}

/* ---------------------------------------------------------------------------
 * SystemRoot, explicit Unicode environment block, and command-line builder
 * --------------------------------------------------------------------------- */
static bool query_system_root_w(WCHAR *out_buf, size_t out_cap)
{
    UINT n = GetSystemWindowsDirectoryW(out_buf, (UINT)out_cap);
    if (n == 0u || n >= (UINT)out_cap) {
        n = GetWindowsDirectoryW(out_buf, (UINT)out_cap);
    }
    if (n == 0u || n >= (UINT)out_cap) {
        return false;
    }
    /* Strip any trailing backslash (e.g. if ever returned) */
    while (n > 3u && out_buf[n - 1u] == L'\\') {
        out_buf[--n] = L'\0';
    }
    return validate_win_abs_path_w(out_buf, X0X_MAX_ROOT_DIR_CHARS);
}

static bool env_append(WCHAR *buf, size_t cap, size_t *pos, const WCHAR *key, const WCHAR *val)
{
    size_t klen = wcslen(key);
    size_t vlen = wcslen(val);
    if (*pos + klen + 1u + vlen + 2u >= cap) {
        return false;
    }
    memcpy(buf + *pos, key, klen * sizeof(WCHAR));
    *pos += klen;
    buf[(*pos)++] = L'=';
    memcpy(buf + *pos, val, vlen * sizeof(WCHAR));
    *pos += vlen;
    buf[(*pos)++] = L'\0';
    return true;
}

/* Builds sorted case-insensitive Unicode environment block (double-NUL terminated)
 * with strictly allowlisted entries and zero inherited host secrets.
 *
 * Intentional lockstep mirror: MUST stay identical in ordered keys and constant values
 * (`LANG`, `NO_COLOR`, `TERM`) to `packages/x0x_base/sandbox.blood:build_windows_child_env`
 * (pinned by a cross-platform test in `packages/x0x_win_sandbox/win_sandbox_tests.blood` so
 * `x0x_base` stays 100% FFI-free while C builds from kernel-verified final paths).
 *
 * Note: Windows automatically rewrites LOCALAPPDATA to
 * `<data>\home\AppData\Local\Packages\<profile>\AC` and TEMP/TMP to `...\AC\Temp`
 * inside AppContainer/LPAC child processes; `spawn_internal_w` pre-creates `...\AC\Temp`
 * inside the private data directory (long-path-safe via `\\?\` up to 512 WCHARs). */
static WCHAR *build_unicode_env_block(
    const WCHAR *sys_root,
    const WCHAR *home_dir,
    const WCHAR *local_appdata_dir,
    const WCHAR *tmp_dir)
{
    WCHAR sys32[X0X_MAX_PATH_CHARS + 2u];
    if (!join_win_paths_w(sys_root, L"System32", sys32, sizeof(sys32) / sizeof(sys32[0]))) {
        return NULL;
    }
    size_t cap = 4096u;
    WCHAR *block = (WCHAR *)calloc(cap, sizeof(WCHAR));
    if (block == NULL) {
        return NULL;
    }
    size_t pos = 0u;
    /* Exact alphabetical (case-insensitive) order required by CreateProcessW */
    bool ok =
        env_append(block, cap, &pos, L"HOME", home_dir) &&
        env_append(block, cap, &pos, L"LANG", L"C.UTF-8") &&
        env_append(block, cap, &pos, L"LOCALAPPDATA", local_appdata_dir) &&
        env_append(block, cap, &pos, L"NO_COLOR", L"1") &&
        env_append(block, cap, &pos, L"PATH", sys32) &&
        env_append(block, cap, &pos, L"SystemRoot", sys_root) &&
        env_append(block, cap, &pos, L"TEMP", tmp_dir) &&
        env_append(block, cap, &pos, L"TERM", L"dumb") &&
        env_append(block, cap, &pos, L"TMP", tmp_dir) &&
        env_append(block, cap, &pos, L"USERPROFILE", home_dir) &&
        env_append(block, cap, &pos, L"WINDIR", sys_root);
    if (!ok || pos + 1u >= cap) {
        free(block);
        return NULL;
    }
    block[pos++] = L'\0';
    return block;
}

static bool cmd_append_char(WCHAR *buf, size_t cap, size_t *pos, WCHAR c)
{
    if (*pos + 1u >= cap) {
        return false;
    }
    buf[(*pos)++] = c;
    return true;
}

static bool cmd_append_quoted_arg(WCHAR *buf, size_t cap, size_t *pos, const WCHAR *arg, bool force_quote)
{
    size_t len = wcslen(arg);
    bool need_quote = force_quote || (len == 0u);
    if (!need_quote) {
        for (size_t i = 0u; i < len; ++i) {
            if (arg[i] == L' ' || arg[i] == L'\t' || arg[i] == L'"') {
                need_quote = true;
                break;
            }
        }
    }
    if (!need_quote) {
        for (size_t i = 0u; i < len; ++i) {
            if (!cmd_append_char(buf, cap, pos, arg[i])) {
                return false;
            }
        }
        return true;
    }
    if (!cmd_append_char(buf, cap, pos, L'"')) {
        return false;
    }
    size_t backslashes = 0u;
    for (size_t i = 0u; i < len; ++i) {
        if (arg[i] == L'\\') {
            backslashes++;
        } else if (arg[i] == L'"') {
            for (size_t b = 0u; b < backslashes * 2u + 1u; ++b) {
                if (!cmd_append_char(buf, cap, pos, L'\\')) {
                    return false;
                }
            }
            backslashes = 0u;
            if (!cmd_append_char(buf, cap, pos, L'"')) {
                return false;
            }
        } else {
            for (size_t b = 0u; b < backslashes; ++b) {
                if (!cmd_append_char(buf, cap, pos, L'\\')) {
                    return false;
                }
            }
            backslashes = 0u;
            if (!cmd_append_char(buf, cap, pos, arg[i])) {
                return false;
            }
        }
    }
    for (size_t b = 0u; b < backslashes * 2u; ++b) {
        if (!cmd_append_char(buf, cap, pos, L'\\')) {
            return false;
        }
    }
    return cmd_append_char(buf, cap, pos, L'"');
}

static uint32_t read_le_u32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static WCHAR *build_cmdline_from_packed(
    const WCHAR *exe_path,
    const uint8_t *args_packed, size_t args_len)
{
    WCHAR *cmd = (WCHAR *)calloc(X0X_MAX_CMDLINE_CHARS + 1u, sizeof(WCHAR));
    if (cmd == NULL) {
        return NULL;
    }
    size_t pos = 0u;
    if (!cmd_append_quoted_arg(cmd, X0X_MAX_CMDLINE_CHARS, &pos, exe_path, true)) {
        free(cmd);
        return NULL;
    }
    if (args_len == 0u) {
        cmd[pos] = L'\0';
        return cmd;
    }
    if (args_packed == NULL || args_len < 4u) {
        free(cmd);
        return NULL;
    }
    uint32_t count = read_le_u32(args_packed);
    if (count > X0X_MAX_ARGS) {
        free(cmd);
        return NULL;
    }
    size_t off = 4u;
    for (uint32_t i = 0u; i < count; ++i) {
        if (off + 4u > args_len) {
            free(cmd);
            return NULL;
        }
        uint32_t alen = read_le_u32(args_packed + off);
        off += 4u;
        if (off + (size_t)alen > args_len) {
            free(cmd);
            return NULL;
        }
        WCHAR *warg = utf8_to_wide_alloc(args_packed + off, (size_t)alen, NULL);
        off += (size_t)alen;
        if (warg == NULL) {
            free(cmd);
            return NULL;
        }
        bool ok = cmd_append_char(cmd, X0X_MAX_CMDLINE_CHARS, &pos, L' ') &&
                  cmd_append_quoted_arg(cmd, X0X_MAX_CMDLINE_CHARS, &pos, warg, false);
        free(warg);
        if (!ok) {
            free(cmd);
            return NULL;
        }
    }
    if (off != args_len) {
        free(cmd);
        return NULL;
    }
    cmd[pos] = L'\0';
    return cmd;
}

/* ---------------------------------------------------------------------------
 * Suspended child token verification & Job Object creation
 * --------------------------------------------------------------------------- */
/* Verifies via Windows dual-pass AppContainer AccessCheck whether the child token matches
 * ALL APPLICATION PACKAGES (S-1-15-2-1). The DACL grants FILE_READ_DATA to BOTH the token
 * user SID (so the user pass always succeeds) AND S-1-15-2-1 (so the package pass succeeds
 * if and only if S-1-15-2-1 is enabled in the token):
 * - LPAC mode (WIN://NOALLAPPPKG active): AccessCheck MUST DENY.
 * - Plain AppContainer mode: AccessCheck MUST GRANT (making the descriptor self-proving). */
static int32_t verify_token_all_app_packages_policy(
    HANDLE hPrimaryToken,
    uint32_t mode,
    PSID user_sid,
    PSID system_sid,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    HANDLE hImpToken = NULL;
    if (!DuplicateTokenEx(
            hPrimaryToken,
            TOKEN_QUERY,
            NULL,
            SecurityIdentification,
            TokenImpersonation,
            &hImpToken)) {
        write_diag_winerr("DuplicateTokenEx for AppContainer AccessCheck failed", GetLastError(),
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }

    PSID any_pkg_sid = NULL;
    if (!ConvertStringSidToSidW(L"S-1-15-2-1", &any_pkg_sid) || any_pkg_sid == NULL) {
        DWORD e = GetLastError();
        CloseHandle(hImpToken);
        write_diag_winerr("ConvertStringSidToSidW(S-1-15-2-1) failed", e,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }

    EXPLICIT_ACCESSW ea[2];
    memset(ea, 0, sizeof(ea));
    ea[0].grfAccessPermissions = FILE_READ_DATA;
    ea[0].grfAccessMode = SET_ACCESS;
    ea[0].grfInheritance = NO_INHERITANCE;
    ea[0].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[0].Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea[0].Trustee.ptstrName = (LPWSTR)user_sid;

    ea[1].grfAccessPermissions = FILE_READ_DATA;
    ea[1].grfAccessMode = SET_ACCESS;
    ea[1].grfInheritance = NO_INHERITANCE;
    ea[1].Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea[1].Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
    ea[1].Trustee.ptstrName = (LPWSTR)any_pkg_sid;

    PACL pDacl = NULL;
    DWORD acl_err = SetEntriesInAclW(2u, ea, NULL, &pDacl);
    if (acl_err != ERROR_SUCCESS || pDacl == NULL) {
        if (pDacl != NULL) {
            LocalFree(pDacl);
        }
        LocalFree(any_pkg_sid);
        CloseHandle(hImpToken);
        write_diag_winerr("SetEntriesInAclW for AppContainer AccessCheck failed", acl_err,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }

    SECURITY_DESCRIPTOR sd;
    if (!InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorOwner(&sd, system_sid, FALSE) ||
        !SetSecurityDescriptorGroup(&sd, system_sid, FALSE) ||
        !SetSecurityDescriptorDacl(&sd, TRUE, pDacl, FALSE)) {
        DWORD e = GetLastError();
        LocalFree(pDacl);
        LocalFree(any_pkg_sid);
        CloseHandle(hImpToken);
        write_diag_winerr("InitializeSecurityDescriptor for AppContainer AccessCheck failed", e,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }

    GENERIC_MAPPING gm;
    gm.GenericRead = FILE_GENERIC_READ;
    gm.GenericWrite = FILE_GENERIC_WRITE;
    gm.GenericExecute = FILE_GENERIC_EXECUTE;
    gm.GenericAll = FILE_ALL_ACCESS;

    struct {
        PRIVILEGE_SET hdr;
        LUID_AND_ATTRIBUTES extra[7];
    } ps_buf;
    memset(&ps_buf, 0, sizeof(ps_buf));
    DWORD ps_len = (DWORD)sizeof(ps_buf);
    DWORD granted = 0u;
    BOOL access_status = FALSE;
    BOOL ok = AccessCheck(
        &sd,
        hImpToken,
        FILE_READ_DATA,
        &gm,
        &ps_buf.hdr,
        &ps_len,
        &granted,
        &access_status);
    DWORD ac_err = ok ? ERROR_SUCCESS : GetLastError();

    LocalFree(pDacl);
    LocalFree(any_pkg_sid);
    CloseHandle(hImpToken);

    if (!ok) {
        write_diag_winerr("AccessCheck for AppContainer/LPAC verification failed", ac_err,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }
    if (mode == X0X_WIN_MODE_LPAC) {
        if (access_status != FALSE) {
            write_diag_str("LPAC mode requested but child token still matches ALL APPLICATION PACKAGES (S-1-15-2-1)",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WIN_ERR_TOKEN_VERIFY;
        }
    } else {
        if (access_status == FALSE || (granted & FILE_READ_DATA) != FILE_READ_DATA) {
            write_diag_str("AppContainer self-check failed: plain AppContainer token was not granted S-1-15-2-1 read",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WIN_ERR_TOKEN_VERIFY;
        }
    }
    return 0;
}

static int32_t verify_suspended_child_token(
    HANDLE hProcess,
    uint32_t mode,
    PSID expected_pkg_sid,
    PSID user_sid,
    PSID system_sid,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    HANDLE hToken = NULL;
    DWORD desired = TOKEN_QUERY | TOKEN_DUPLICATE;
    if (!OpenProcessToken(hProcess, desired, &hToken)) {
        write_diag_winerr("OpenProcessToken on suspended child failed", GetLastError(),
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }

    /* 1. Must be an AppContainer token */
    DWORD is_ac = 0u;
    DWORD ret_len = 0u;
    if (!GetTokenInformation(hToken, TokenIsAppContainer, &is_ac, sizeof(is_ac), &ret_len) || is_ac == 0u) {
        CloseHandle(hToken);
        write_diag_str("child token is NOT an AppContainer token",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }

    /* 2. Exact AppContainer package SID match */
    DWORD ac_need = 0u;
    GetTokenInformation(hToken, TokenAppContainerSid, NULL, 0u, &ac_need);
    if (ac_need == 0u || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        CloseHandle(hToken);
        write_diag_str("failed to query child TokenAppContainerSid size",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }
    void *ac_buf = malloc((size_t)ac_need);
    if (ac_buf == NULL) {
        CloseHandle(hToken);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }
    bool sid_ok = false;
    if (GetTokenInformation(hToken, TokenAppContainerSid, ac_buf, ac_need, &ac_need)) {
        TOKEN_APPCONTAINER_INFORMATION *info = (TOKEN_APPCONTAINER_INFORMATION *)ac_buf;
        if (info->TokenAppContainer != NULL &&
            IsValidSid(info->TokenAppContainer) &&
            EqualSid(info->TokenAppContainer, expected_pkg_sid)) {
            sid_ok = true;
        }
    }
    free(ac_buf);
    if (!sid_ok) {
        CloseHandle(hToken);
        write_diag_str("child TokenAppContainerSid does not match expected package SID",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }

    /* 3. Zero capabilities */
    DWORD cap_need = 0u;
    GetTokenInformation(hToken, TokenCapabilities, NULL, 0u, &cap_need);
    if (cap_need == 0u || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        CloseHandle(hToken);
        write_diag_str("failed to query child TokenCapabilities size",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }
    void *cap_buf = malloc((size_t)cap_need);
    if (cap_buf == NULL) {
        CloseHandle(hToken);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }
    bool caps_zero = false;
    if (GetTokenInformation(hToken, TokenCapabilities, cap_buf, cap_need, &cap_need)) {
        TOKEN_GROUPS *groups = (TOKEN_GROUPS *)cap_buf;
        caps_zero = (groups->GroupCount == 0u);
    }
    free(cap_buf);

    if (!caps_zero) {
        CloseHandle(hToken);
        write_diag_str("child AppContainer token has non-zero capabilities",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_TOKEN_VERIFY;
    }

    /* 4. Prove via dual-pass SRM AccessCheck (user_sid + S-1-15-2-1) that S-1-15-2-1
     *    is DENIED in LPAC mode (WIN://NOALLAPPPKG active) and GRANTED in plain AppContainer. */
    {
        int32_t policy_rc = verify_token_all_app_packages_policy(
            hToken, mode, user_sid, system_sid, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        CloseHandle(hToken);
        return policy_rc;
    }
}

static HANDLE create_configured_job(
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    HANDLE hJob = CreateJobObjectW(NULL, NULL);
    if (hJob == NULL) {
        write_diag_winerr("CreateJobObjectW failed", GetLastError(),
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return NULL;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION ext;
    memset(&ext, 0, sizeof(ext));
    /* No JOB_OBJECT_LIMIT_BREAKAWAY_OK and no SILENT_BREAKAWAY_OK. */
    ext.BasicLimitInformation.LimitFlags =
        JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
        JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION |
        JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
        JOB_OBJECT_LIMIT_JOB_MEMORY;
    ext.BasicLimitInformation.ActiveProcessLimit = X0X_JOB_ACTIVE_PROCESS_LIMIT;
    ext.JobMemoryLimit = X0X_JOB_MEMORY_LIMIT_BYTES;
    if (!SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &ext, sizeof(ext))) {
        DWORD e = GetLastError();
        CloseHandle(hJob);
        write_diag_winerr("SetInformationJobObject(ExtendedLimit) failed", e,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return NULL;
    }

    JOBOBJECT_BASIC_UI_RESTRICTIONS ui;
    memset(&ui, 0, sizeof(ui));
    ui.UIRestrictionsClass = X0X_JOB_CLI_UI_LIMITS;
    if (!SetInformationJobObject(hJob, JobObjectBasicUIRestrictions, &ui, sizeof(ui))) {
        DWORD e = GetLastError();
        CloseHandle(hJob);
        write_diag_winerr("SetInformationJobObject(BasicUIRestrictions) failed", e,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return NULL;
    }
    return hJob;
}

/* ---------------------------------------------------------------------------
 * Core internal sandbox spawn (shared by public `spawn` and internal `probe`)
 * --------------------------------------------------------------------------- */
static int32_t spawn_internal_w(
    uint32_t mode,
    const WCHAR *profile_w,
    const WCHAR *app_dir_w,      /* NULL ONLY when grant_install_acl == false (canary) */
    const WCHAR *exe_abs_w,      /* Absolute validated path to target executable */
    const WCHAR *data_dir_w,
    const WCHAR *cmdline_in_w,   /* Non-const copy made before CreateProcessW */
    bool grant_install_acl,
    uint64_t *out_handle,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    *out_handle = 0u;
    if (mode != X0X_WIN_MODE_LPAC && mode != X0X_WIN_MODE_APPCONTAINER) {
        write_diag_str("invalid Windows sandbox mode (must be LPAC or AppContainer)",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_INVALID_ARG;
    }
    if (!validate_profile_name_w(profile_w)) {
        write_diag_str("invalid AppContainer profile name",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_INVALID_ARG;
    }
    if (!validate_win_abs_path_w(exe_abs_w, X0X_MAX_PATH_CHARS) ||
        !validate_win_abs_path_w(data_dir_w, X0X_MAX_ROOT_DIR_CHARS)) {
        write_diag_str("unsafe or over-long executable or data_dir path",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    WCHAR sys_root[X0X_MAX_PATH_CHARS + 2u];
    if (!query_system_root_w(sys_root, sizeof(sys_root) / sizeof(sys_root[0]))) {
        write_diag_str("failed to query Windows SystemRoot directory",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_IO;
    }

    /* Validate app_dir & executable have no reparse points and exe stays inside app_dir */
    WCHAR app_final[X0X_MAX_PATH_CHARS + 2u];
    WCHAR exe_final[X0X_MAX_PATH_CHARS + 2u];
    app_final[0] = L'\0';
    exe_final[0] = L'\0';

    if (grant_install_acl) {
        if (app_dir_w == NULL || !validate_win_abs_path_w(app_dir_w, X0X_MAX_ROOT_DIR_CHARS)) {
            write_diag_str("unsafe or over-long app_dir path",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WIN_ERR_UNSAFE_PATH;
        }
        /* Fast lexical overlap refusal BEFORE creating any directories or touching ACLs */
        if (path_is_equal_or_under_ci_w(app_dir_w, data_dir_w) ||
            path_is_equal_or_under_ci_w(data_dir_w, app_dir_w)) {
            write_diag_str("app_dir and data_dir must not overlap or be nested",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WIN_ERR_UNSAFE_PATH;
        }
        int32_t rc = check_components_no_reparse_w(app_dir_w, true);
        if (rc != 0) {
            write_diag_str("app_dir failed reparse-point / existence check",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return rc;
        }
        HANDLE hApp = INVALID_HANDLE_VALUE;
        rc = open_verified_handle_w(app_dir_w, 0u, true, false, NULL, &hApp, app_final, sizeof(app_final) / sizeof(app_final[0]), NULL);
        if (hApp != INVALID_HANDLE_VALUE) {
            CloseHandle(hApp);
        }
        if (rc != 0) {
            write_diag_str("app_dir failed handle verification",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return rc;
        }
        if (path_is_equal_or_under_ci_w(app_final, data_dir_w) ||
            path_is_equal_or_under_ci_w(data_dir_w, app_final)) {
            write_diag_str("app_dir and data_dir must not overlap or be nested",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WIN_ERR_UNSAFE_PATH;
        }
        rc = check_components_no_reparse_w(exe_abs_w, true);
        if (rc != 0) {
            write_diag_str("executable path failed reparse-point / existence check",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return rc;
        }
        HANDLE hExe = INVALID_HANDLE_VALUE;
        rc = open_verified_handle_w(exe_abs_w, 0u, false, true, app_final, &hExe, exe_final, sizeof(exe_final) / sizeof(exe_final[0]), NULL);
        if (hExe != INVALID_HANDLE_VALUE) {
            CloseHandle(hExe);
        }
        if (rc != 0) {
            if (rc == X0X_WIN_ERR_HARDLINK) {
                write_diag_str("executable is a hard link (nNumberOfLinks > 1); refusing launch",
                               diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            } else {
                write_diag_str("executable escaped app_dir or is not a regular file",
                               diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            }
            return rc;
        }
    } else {
        /* Internal canary path (stock System32 binary): verify regular file without modifying System32 ACLs.
         * System32 binaries are commonly hard-linked to WinSxS, so refuse_hardlinks is false here only. */
        int32_t rc = check_components_no_reparse_w(exe_abs_w, true);
        if (rc != 0) {
            write_diag_str("canary binary failed reparse-point check",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return rc;
        }
        HANDLE hExe = INVALID_HANDLE_VALUE;
        rc = open_verified_handle_w(exe_abs_w, 0u, false, false, NULL, &hExe, exe_final, sizeof(exe_final) / sizeof(exe_final[0]), NULL);
        if (hExe != INVALID_HANDLE_VALUE) {
            CloseHandle(hExe);
        }
        if (rc != 0) {
            write_diag_str("canary binary handle verification failed",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return rc;
        }
    }

    /* Prepare private data_dir and subdirs (home, home\AppData, home\AppData\Local, tmp) */
    WCHAR data_final[X0X_MAX_PATH_CHARS + 2u];
    WCHAR home_dir[X0X_MAX_PATH_CHARS + 2u];
    WCHAR appdata_dir[X0X_MAX_PATH_CHARS + 2u];
    WCHAR local_appdata_dir[X0X_MAX_PATH_CHARS + 2u];
    WCHAR tmp_dir[X0X_MAX_PATH_CHARS + 2u];

    int32_t drc = ensure_dir_no_reparse_w(data_dir_w, NULL, data_final, sizeof(data_final) / sizeof(data_final[0]));
    if (drc != 0) {
        write_diag_str("data_dir failed creation or reparse-point check",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return drc;
    }
    /* Authoritative final-path overlap refusal BEFORE creating subdirs or writing any ACL */
    if (grant_install_acl &&
        (path_is_equal_or_under_ci_w(app_final, data_final) ||
         path_is_equal_or_under_ci_w(data_final, app_final))) {
        write_diag_str("app_dir and data_dir final paths overlap or are nested",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    if (!join_win_paths_w(data_final, L"home", home_dir, sizeof(home_dir) / sizeof(home_dir[0])) ||
        !join_win_paths_w(home_dir, L"AppData", appdata_dir, sizeof(appdata_dir) / sizeof(appdata_dir[0])) ||
        !join_win_paths_w(appdata_dir, L"Local", local_appdata_dir, sizeof(local_appdata_dir) / sizeof(local_appdata_dir[0])) ||
        !join_win_paths_w(data_final, L"tmp", tmp_dir, sizeof(tmp_dir) / sizeof(tmp_dir[0]))) {
        write_diag_str("data_dir subpaths exceed MAX_PATH",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    WCHAR home_final[X0X_MAX_PATH_CHARS + 2u];
    WCHAR local_appdata_final[X0X_MAX_PATH_CHARS + 2u];
    WCHAR tmp_final[X0X_MAX_PATH_CHARS + 2u];

    drc = ensure_dir_no_reparse_w(home_dir, data_final, home_final, sizeof(home_final) / sizeof(home_final[0]));
    if (drc == 0) {
        drc = ensure_dir_no_reparse_w(appdata_dir, data_final, NULL, 0u);
    }
    if (drc == 0) {
        drc = ensure_dir_no_reparse_w(local_appdata_dir, data_final, local_appdata_final,
                                      sizeof(local_appdata_final) / sizeof(local_appdata_final[0]));
    }
    if (drc == 0) {
        drc = ensure_dir_no_reparse_w(tmp_dir, data_final, tmp_final, sizeof(tmp_final) / sizeof(tmp_final[0]));
    }
    if (drc != 0) {
        write_diag_str("private data subdir failed creation or reparse-point check",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return drc;
    }

    /* Obtain current user SID + SYSTEM SID */
    PSID user_sid = NULL;
    void *user_sid_buf = NULL;
    if (!get_current_user_sid(&user_sid, &user_sid_buf)) {
        write_diag_str("failed to query current user SID",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_ACL_FAILED;
    }
    BYTE sys_sid_buf[SECURITY_MAX_SID_SIZE];
    DWORD sys_sid_len = sizeof(sys_sid_buf);
    if (!get_local_system_sid(sys_sid_buf, &sys_sid_len)) {
        free(user_sid_buf);
        write_diag_str("failed to construct SYSTEM SID",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_ACL_FAILED;
    }
    PSID system_sid = (PSID)sys_sid_buf;

    /* Create or derive deterministic AppContainer profile SID */
    PSID pkg_sid = NULL;
    HRESULT hr = CreateAppContainerProfile(
        profile_w, profile_w, L"x0x sandboxed app container", NULL, 0u, &pkg_sid);
    if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
        hr = DeriveAppContainerSidFromAppContainerName(profile_w, &pkg_sid);
    }
    if (FAILED(hr) || pkg_sid == NULL || !IsValidSid(pkg_sid)) {
        if (pkg_sid != NULL) {
            FreeSid(pkg_sid);
        }
        free(user_sid_buf);
        write_diag_hr("CreateAppContainerProfile/DeriveSid failed", hr,
                      diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_PROFILE_FAILED;
    }

    int32_t ret = 0;
    WCHAR *env_block = NULL;
    WCHAR *cmdline_mut = NULL;
    HANDLE hJob = NULL;
    HANDLE hStdin = INVALID_HANDLE_VALUE;
    HANDLE hStdoutRead = INVALID_HANDLE_VALUE;
    HANDLE hStdoutWrite = INVALID_HANDLE_VALUE;
    HANDLE hStderrRead = INVALID_HANDLE_VALUE;
    HANDLE hStderrWrite = INVALID_HANDLE_VALUE;
    LPPROC_THREAD_ATTRIBUTE_LIST attr_list = NULL;
    bool attr_initialized = false;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));

    /* Pre-launch loopback exemption check (fail-closed) */
    ret = verify_not_loopback_exempt(pkg_sid, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    if (ret != 0) {
        goto cleanup;
    }

    /* Pre-create <data>\home\AppData\Local\Packages\<profile>\AC\Temp inside the private data dir
     * (long-path-safe via `\\?\` up to X0X_MAX_EXT_PATH_CHARS, reparse-checked against data_final)
     * because Windows rewrites AppContainer/LPAC LOCALAPPDATA to ...\AC and TEMP/TMP to ...\AC\Temp.
     * Created BEFORE tree validation and DACL setup so it is reparse-checked and receives the
     * protected DACL. Never silently skipped: fails closed if even the extended limit is exceeded. */
    {
        WCHAR ac_pkgs[X0X_MAX_EXT_PATH_CHARS + 2u];
        WCHAR ac_prof[X0X_MAX_EXT_PATH_CHARS + 2u];
        WCHAR ac_dir[X0X_MAX_EXT_PATH_CHARS + 2u];
        WCHAR ac_temp[X0X_MAX_EXT_PATH_CHARS + 2u];
        if (!join_win_paths_limit_w(local_appdata_final, L"Packages", X0X_MAX_EXT_PATH_CHARS, ac_pkgs, sizeof(ac_pkgs) / sizeof(ac_pkgs[0])) ||
            !join_win_paths_limit_w(ac_pkgs, profile_w, X0X_MAX_EXT_PATH_CHARS, ac_prof, sizeof(ac_prof) / sizeof(ac_prof[0])) ||
            !join_win_paths_limit_w(ac_prof, L"AC", X0X_MAX_EXT_PATH_CHARS, ac_dir, sizeof(ac_dir) / sizeof(ac_dir[0])) ||
            !join_win_paths_limit_w(ac_dir, L"Temp", X0X_MAX_EXT_PATH_CHARS, ac_temp, sizeof(ac_temp) / sizeof(ac_temp[0]))) {
            write_diag_str("AppContainer AC\\Temp path exceeds MAX_PATH / extended path limit",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_UNSAFE_PATH;
            goto cleanup;
        }
        int32_t ac_rc = ensure_dir_no_reparse_limit_w(ac_pkgs, data_final, X0X_MAX_EXT_PATH_CHARS, NULL, 0u);
        if (ac_rc == 0) {
            ac_rc = ensure_dir_no_reparse_limit_w(ac_prof, data_final, X0X_MAX_EXT_PATH_CHARS, NULL, 0u);
        }
        if (ac_rc == 0) {
            ac_rc = ensure_dir_no_reparse_limit_w(ac_dir, data_final, X0X_MAX_EXT_PATH_CHARS, NULL, 0u);
        }
        if (ac_rc == 0) {
            ac_rc = ensure_dir_no_reparse_limit_w(ac_temp, data_final, X0X_MAX_EXT_PATH_CHARS, NULL, 0u);
        }
        if (ac_rc != 0) {
            write_diag_str("AppContainer AC\\Temp subdir failed creation or reparse-point check",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = ac_rc;
            goto cleanup;
        }
    }

    /* Read-only tree validation pass BEFORE modifying ANY DACL on disk */
    {
        uint32_t data_check_nodes = 0u;
        DWORD check_err = 0u;
        ret = validate_tree_no_reparse_w(data_final, data_final, 0u, &data_check_nodes, &check_err);
        if (ret != 0) {
            if (ret == X0X_WIN_ERR_REPARSE_POINT) {
                write_diag_str("reparse point detected inside data_dir before ACL setup",
                               diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            } else if (ret == X0X_WIN_ERR_HARDLINK) {
                write_diag_str("hard link detected inside data_dir before ACL setup (nNumberOfLinks > 1)",
                               diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            } else if (ret == X0X_WIN_ERR_UNSAFE_PATH) {
                write_diag_str("data_dir tree exceeded depth/node or MAX_PATH limits",
                               diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            } else {
                write_diag_rc_or_winerr("data_dir tree pre-validation failed", ret, check_err,
                                        diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            }
            goto cleanup;
        }
        if (grant_install_acl) {
            uint32_t app_check_nodes = 0u;
            check_err = 0u;
            ret = validate_tree_no_reparse_w(app_final, app_final, 0u, &app_check_nodes, &check_err);
            if (ret != 0) {
                if (ret == X0X_WIN_ERR_REPARSE_POINT) {
                    write_diag_str("reparse point detected inside app_dir before ACL setup",
                                   diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                } else if (ret == X0X_WIN_ERR_HARDLINK) {
                    write_diag_str("hard link detected inside app_dir before ACL setup (nNumberOfLinks > 1)",
                                   diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                } else if (ret == X0X_WIN_ERR_UNSAFE_PATH) {
                    write_diag_str("app_dir tree exceeded depth/node or MAX_PATH limits",
                                   diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                } else {
                    write_diag_rc_or_winerr("app_dir tree pre-validation failed", ret, check_err,
                                            diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                }
                goto cleanup;
            }
        }
    }

    /* Apply handle-based protected DACLs (re-verifying handles against TOCTOU) */
    {
        uint32_t data_nodes = 0u;
        DWORD acl_err = 0u;
        ret = apply_tree_dacl_w(
            data_final, data_final, user_sid, system_sid, pkg_sid, X0X_DATA_PKG_ACCESS,
            0u, &data_nodes, &acl_err);
        if (ret != 0) {
            if (ret == X0X_WIN_ERR_REPARSE_POINT) {
                write_diag_str("reparse point detected inside data_dir during ACL setup",
                               diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            } else if (ret == X0X_WIN_ERR_HARDLINK) {
                write_diag_str("hard link detected inside data_dir during ACL setup (nNumberOfLinks > 1)",
                               diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            } else if (ret == X0X_WIN_ERR_UNSAFE_PATH) {
                write_diag_str("data_dir tree exceeded depth/node or MAX_PATH limits during ACL setup",
                               diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            } else {
                write_diag_rc_or_winerr("SetSecurityInfo on data_dir failed", ret, acl_err,
                                        diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            }
            goto cleanup;
        }
        if (grant_install_acl) {
            uint32_t app_nodes = 0u;
            acl_err = 0u;
            ret = apply_tree_dacl_w(
                app_final, app_final, user_sid, system_sid, pkg_sid, X0X_INSTALL_PKG_ACCESS,
                0u, &app_nodes, &acl_err);
            if (ret != 0) {
                if (ret == X0X_WIN_ERR_REPARSE_POINT) {
                    write_diag_str("reparse point detected inside app_dir during ACL setup",
                                   diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                } else if (ret == X0X_WIN_ERR_HARDLINK) {
                    write_diag_str("hard link detected inside app_dir during ACL setup (nNumberOfLinks > 1)",
                                   diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                } else if (ret == X0X_WIN_ERR_UNSAFE_PATH) {
                    write_diag_str("app_dir tree exceeded depth/node or MAX_PATH limits during ACL setup",
                                   diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                } else {
                    write_diag_rc_or_winerr("SetSecurityInfo on app_dir failed", ret, acl_err,
                                            diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                }
                goto cleanup;
            }
        }
    }

    /* Create Job Object (nested-job safe on Windows 8+/Server 2025) */
    hJob = create_configured_job(diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    if (hJob == NULL) {
        ret = X0X_WIN_ERR_JOB_FAILED;
        goto cleanup;
    }

    /* Create the 3 stdio handles NON-INHERITABLE first to keep the inheritability window
     * as narrow as possible (enabled strictly around CreateProcessW below, with parent
     * write ends closed immediately afterward). `g_spawn_inherit_lock` serializes concurrent
     * spawns inside this shim only; unrelated host spawns via Blood's `std.sys` on other
     * threads do not take this lock (our sandboxed child is still protected from foreign
     * handles by `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`, and the launcher detects completion
     * via process exit rather than waiting for pipe EOF). */
    {
        SECURITY_ATTRIBUTES sa;
        memset(&sa, 0, sizeof(sa));
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = FALSE;

        hStdin = CreateFileW(
            L"\\\\.\\NUL",
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE,
            &sa,
            OPEN_EXISTING,
            0u,
            NULL);
        if (hStdin == INVALID_HANDLE_VALUE) {
            write_diag_winerr("failed to open NUL for child stdin", GetLastError(),
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_IO;
            goto cleanup;
        }
        if (!CreatePipe(&hStdoutRead, &hStdoutWrite, &sa, 0u)) {
            write_diag_winerr("failed to create stdout pipe", GetLastError(),
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_IO;
            goto cleanup;
        }
        if (!CreatePipe(&hStderrRead, &hStderrWrite, &sa, 0u)) {
            write_diag_winerr("failed to create stderr pipe", GetLastError(),
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_IO;
            goto cleanup;
        }
    }

    /* Build explicit sorted Unicode environment block & mutable command line */
    env_block = build_unicode_env_block(sys_root, home_final, local_appdata_final, tmp_final);
    if (env_block == NULL) {
        write_diag_str("failed to build Windows child environment block",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        ret = X0X_WIN_ERR_INVALID_ARG;
        goto cleanup;
    }
    {
        size_t clen = wcslen(cmdline_in_w);
        cmdline_mut = (WCHAR *)malloc((clen + 1u) * sizeof(WCHAR));
        if (cmdline_mut == NULL) {
            ret = X0X_WIN_ERR_IO;
            goto cleanup;
        }
        memcpy(cmdline_mut, cmdline_in_w, (clen + 1u) * sizeof(WCHAR));
    }

    /* Configure PROC_THREAD_ATTRIBUTE_LIST */
    {
        DWORD attr_count = (mode == X0X_WIN_MODE_LPAC) ? 3u : 2u;
        SIZE_T list_size = 0u;
        InitializeProcThreadAttributeList(NULL, attr_count, 0u, &list_size);
        if (list_size == 0u) {
            write_diag_winerr("InitializeProcThreadAttributeList size query failed", GetLastError(),
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_SPAWN_FAILED;
            goto cleanup;
        }
        attr_list = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(list_size);
        if (attr_list == NULL) {
            ret = X0X_WIN_ERR_IO;
            goto cleanup;
        }
        if (!InitializeProcThreadAttributeList(attr_list, attr_count, 0u, &list_size)) {
            write_diag_winerr("InitializeProcThreadAttributeList failed", GetLastError(),
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_SPAWN_FAILED;
            goto cleanup;
        }
        attr_initialized = true;

        SECURITY_CAPABILITIES sc;
        memset(&sc, 0, sizeof(sc));
        sc.AppContainerSid = pkg_sid;
        sc.Capabilities = NULL;
        sc.CapabilityCount = 0u;
        sc.Reserved = 0u;

        HANDLE inherit_handles[3] = { hStdin, hStdoutWrite, hStderrWrite };
        DWORD lpac_policy = PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT;

        if (!UpdateProcThreadAttribute(
                attr_list, 0u, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
                &sc, sizeof(sc), NULL, NULL)) {
            write_diag_winerr("UpdateProcThreadAttribute(SECURITY_CAPABILITIES) failed", GetLastError(),
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_SPAWN_FAILED;
            goto cleanup;
        }
        if (mode == X0X_WIN_MODE_LPAC) {
            if (!UpdateProcThreadAttribute(
                    attr_list, 0u, PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY,
                    &lpac_policy, sizeof(lpac_policy), NULL, NULL)) {
                write_diag_winerr("UpdateProcThreadAttribute(LPAC OPT_OUT) failed", GetLastError(),
                                  diag_ptr, diag_len, diag_written_ptr, diag_written_len);
                ret = X0X_WIN_ERR_SPAWN_FAILED;
                goto cleanup;
            }
        }

        STARTUPINFOEXW si;
        memset(&si, 0, sizeof(si));
        si.StartupInfo.cb = sizeof(si);
        si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        si.StartupInfo.hStdInput = hStdin;
        si.StartupInfo.hStdOutput = hStdoutWrite;
        si.StartupInfo.hStdError = hStderrWrite;
        si.lpAttributeList = attr_list;

        /* Narrow shim-locked inheritability window strictly around HANDLE_LIST + CreateProcessW
         * (serializes shim spawns; unrelated host spawns outside the shim do not take this lock). */
        AcquireSRWLockExclusive(&g_spawn_inherit_lock);
        bool inh_ok =
            SetHandleInformation(hStdin, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) &&
            SetHandleInformation(hStdoutWrite, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) &&
            SetHandleInformation(hStderrWrite, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
        if (!inh_ok) {
            DWORD inh_err = GetLastError();
            SetHandleInformation(hStdin, HANDLE_FLAG_INHERIT, 0u);
            SetHandleInformation(hStdoutWrite, HANDLE_FLAG_INHERIT, 0u);
            SetHandleInformation(hStderrWrite, HANDLE_FLAG_INHERIT, 0u);
            ReleaseSRWLockExclusive(&g_spawn_inherit_lock);
            write_diag_winerr("SetHandleInformation(HANDLE_FLAG_INHERIT) failed", inh_err,
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_IO;
            goto cleanup;
        }
        if (!UpdateProcThreadAttribute(
                attr_list, 0u, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                inherit_handles, sizeof(inherit_handles), NULL, NULL)) {
            DWORD attr_err = GetLastError();
            SetHandleInformation(hStdin, HANDLE_FLAG_INHERIT, 0u);
            SetHandleInformation(hStdoutWrite, HANDLE_FLAG_INHERIT, 0u);
            SetHandleInformation(hStderrWrite, HANDLE_FLAG_INHERIT, 0u);
            ReleaseSRWLockExclusive(&g_spawn_inherit_lock);
            write_diag_winerr("UpdateProcThreadAttribute(HANDLE_LIST) failed", attr_err,
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_SPAWN_FAILED;
            goto cleanup;
        }

        BOOL created = CreateProcessW(
            exe_final,
            cmdline_mut,
            NULL,
            NULL,
            TRUE, /* Required for PROC_THREAD_ATTRIBUTE_HANDLE_LIST */
            EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
            env_block,
            data_final,
            &si.StartupInfo,
            &pi);
        DWORD create_err = created ? 0u : GetLastError();

        /* Close child ends immediately in parent BEFORE releasing g_spawn_inherit_lock */
        CloseHandle(hStdin);       hStdin = INVALID_HANDLE_VALUE;
        CloseHandle(hStdoutWrite); hStdoutWrite = INVALID_HANDLE_VALUE;
        CloseHandle(hStderrWrite); hStderrWrite = INVALID_HANDLE_VALUE;
        ReleaseSRWLockExclusive(&g_spawn_inherit_lock);

        if (!created) {
            write_diag_winerr("CreateProcessW(AppContainer) failed", create_err,
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_SPAWN_FAILED;
            goto cleanup;
        }
    }

    /* Verify suspended child token BEFORE assigning/resuming */
    ret = verify_suspended_child_token(
        pi.hProcess, mode, pkg_sid, user_sid, system_sid, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    if (ret != 0) {
        TerminateProcess(pi.hProcess, 1u);
        WaitForSingleObject(pi.hProcess, 5000u);
        goto cleanup;
    }

    /* Assign suspended child to Job Object and verify membership */
    if (!AssignProcessToJobObject(hJob, pi.hProcess)) {
        DWORD e = GetLastError();
        TerminateProcess(pi.hProcess, 1u);
        WaitForSingleObject(pi.hProcess, 5000u);
        write_diag_winerr("AssignProcessToJobObject failed", e,
                          diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        ret = X0X_WIN_ERR_JOB_FAILED;
        goto cleanup;
    }
    {
        BOOL in_job = FALSE;
        if (!IsProcessInJob(pi.hProcess, hJob, &in_job) || !in_job) {
            TerminateProcess(pi.hProcess, 1u);
            WaitForSingleObject(pi.hProcess, 5000u);
            write_diag_str("IsProcessInJob verification failed",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_JOB_FAILED;
            goto cleanup;
        }
    }

    /* Register handle BEFORE ResumeThread so we never leak a running child if table is full */
    {
        uint64_t handle = register_child_handle(pi.hProcess, hJob, hStdoutRead, hStderrRead, pi.dwProcessId, mode);
        if (handle == 0u) {
            TerminateProcess(pi.hProcess, 1u);
            WaitForSingleObject(pi.hProcess, 5000u);
            write_diag_str("Windows sandbox handle table full",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_TABLE_FULL;
            goto cleanup;
        }
        /* Ownership of hProcess, hJob, hStdoutRead, hStderrRead transferred to handle table */
        pi.hProcess = NULL;
        hJob = NULL;
        hStdoutRead = INVALID_HANDLE_VALUE;
        hStderrRead = INVALID_HANDLE_VALUE;

        if (ResumeThread(pi.hThread) == (DWORD)-1) {
            DWORD e = GetLastError();
            CloseHandle(pi.hThread);
            pi.hThread = NULL;
            x0x_win_sandbox_abort(handle, 1u);
            x0x_win_sandbox_close(handle);
            write_diag_winerr("ResumeThread failed", e,
                              diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            ret = X0X_WIN_ERR_SPAWN_FAILED;
            goto cleanup;
        }
        CloseHandle(pi.hThread);
        pi.hThread = NULL;
        *out_handle = handle;
        ret = 0;
    }

cleanup:
    if (attr_initialized) {
        DeleteProcThreadAttributeList(attr_list);
    }
    free(attr_list);
    free(cmdline_mut);
    free(env_block);
    if (pi.hThread != NULL) {
        CloseHandle(pi.hThread);
    }
    if (pi.hProcess != NULL) {
        CloseHandle(pi.hProcess);
    }
    if (hJob != NULL) {
        CloseHandle(hJob);
    }
    if (hStdin != INVALID_HANDLE_VALUE) {
        CloseHandle(hStdin);
    }
    if (hStdoutRead != INVALID_HANDLE_VALUE) {
        CloseHandle(hStdoutRead);
    }
    if (hStdoutWrite != INVALID_HANDLE_VALUE) {
        CloseHandle(hStdoutWrite);
    }
    if (hStderrRead != INVALID_HANDLE_VALUE) {
        CloseHandle(hStderrRead);
    }
    if (hStderrWrite != INVALID_HANDLE_VALUE) {
        CloseHandle(hStderrWrite);
    }
    FreeSid(pkg_sid);
    free(user_sid_buf);
    return ret;
}

/* ---------------------------------------------------------------------------
 * Internal canary runner & cleanup helpers for `x0x_win_sandbox_probe`
 * --------------------------------------------------------------------------- */
static bool write_text_file_w(const WCHAR *path, const char *text)
{
    HANDLE h = CreateFileW(
        path,
        GENERIC_WRITE,
        0u,
        NULL,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD len = (DWORD)strlen(text);
    DWORD written = 0u;
    BOOL ok = WriteFile(h, text, len, &written, NULL);
    CloseHandle(h);
    return ok && written == len;
}

static void remove_tree_no_reparse_w(const WCHAR *path, uint32_t depth)
{
    if (depth > X0X_MAX_TREE_DEPTH) {
        return;
    }
    WCHAR ext_path[X0X_MAX_EXT_PATH_CHARS + 8u];
    const WCHAR *api_path = select_win_api_path_w(path, ext_path, sizeof(ext_path) / sizeof(ext_path[0]));
    if (api_path == NULL) {
        return;
    }
    DWORD attrs = GetFileAttributesW(api_path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        /* Never traverse into a reparse point during cleanup */
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
            RemoveDirectoryW(api_path);
        } else {
            DeleteFileW(api_path);
        }
        return;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
        SetFileAttributesW(api_path, FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(api_path);
        return;
    }
    WCHAR pattern[X0X_MAX_EXT_PATH_CHARS + 4u];
    WCHAR ext_pattern[X0X_MAX_EXT_PATH_CHARS + 8u];
    if (join_win_paths_limit_w(path, L"*", X0X_MAX_EXT_PATH_CHARS, pattern, sizeof(pattern) / sizeof(pattern[0]))) {
        const WCHAR *api_pattern = select_win_api_path_w(pattern, ext_pattern, sizeof(ext_pattern) / sizeof(ext_pattern[0]));
        if (api_pattern != NULL) {
            WIN32_FIND_DATAW fd;
            HANDLE hFind = FindFirstFileW(api_pattern, &fd);
            if (hFind != INVALID_HANDLE_VALUE) {
                do {
                    if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
                        continue;
                    }
                    WCHAR child[X0X_MAX_EXT_PATH_CHARS + 2u];
                    if (join_win_paths_limit_w(path, fd.cFileName, X0X_MAX_EXT_PATH_CHARS, child, sizeof(child) / sizeof(child[0]))) {
                        remove_tree_no_reparse_w(child, depth + 1u);
                    }
                } while (FindNextFileW(hFind, &fd));
                FindClose(hFind);
            }
        }
    }
    RemoveDirectoryW(api_path);
}

static bool buf_contains_ascii(const uint8_t *buf, size_t len, const char *needle)
{
    size_t nlen = strlen(needle);
    if (nlen == 0u || len < nlen) {
        return false;
    }
    for (size_t i = 0u; i + nlen <= len; ++i) {
        if (memcmp(buf + i, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

static int32_t run_handle_to_completion(
    uint64_t handle,
    uint32_t timeout_ms,
    uint8_t *out_stdout, size_t stdout_cap, size_t *out_stdout_len,
    uint8_t *out_stderr, size_t stderr_cap, size_t *out_stderr_len,
    uint32_t *out_exit_code,
    bool *out_timed_out)
{
    *out_stdout_len = 0u;
    *out_stderr_len = 0u;
    *out_exit_code = 1u;
    *out_timed_out = false;

    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)timeout_ms;
    bool exited = false;
    bool eof_out = false;
    bool eof_err = false;
    uint8_t scratch[1024];

    for (;;) {
        bool progressed = false;
        if (!eof_out) {
            uint64_t n = 0u;
            int32_t r = x0x_win_sandbox_read(handle, X0X_WIN_STREAM_STDOUT, scratch, sizeof(scratch), &n, 1u);
            if (r == X0X_WIN_READ_DATA && n > 0u) {
                progressed = true;
                size_t room = (*out_stdout_len < stdout_cap) ? (stdout_cap - *out_stdout_len) : 0u;
                size_t copy_n = ((size_t)n < room) ? (size_t)n : room;
                if (copy_n > 0u) {
                    memcpy(out_stdout + *out_stdout_len, scratch, copy_n);
                    *out_stdout_len += copy_n;
                }
            } else if (r == X0X_WIN_READ_EOF || r < 0) {
                eof_out = true;
            }
        }
        if (!eof_err) {
            uint64_t n = 0u;
            int32_t r = x0x_win_sandbox_read(handle, X0X_WIN_STREAM_STDERR, scratch, sizeof(scratch), &n, 1u);
            if (r == X0X_WIN_READ_DATA && n > 0u) {
                progressed = true;
                size_t room = (*out_stderr_len < stderr_cap) ? (stderr_cap - *out_stderr_len) : 0u;
                size_t copy_n = ((size_t)n < room) ? (size_t)n : room;
                if (copy_n > 0u) {
                    memcpy(out_stderr + *out_stderr_len, scratch, copy_n);
                    *out_stderr_len += copy_n;
                }
            } else if (r == X0X_WIN_READ_EOF || r < 0) {
                eof_err = true;
            }
        }
        if (!exited) {
            uint32_t code = 0u;
            int32_t w = x0x_win_sandbox_try_wait(handle, &code, 1u);
            if (w == X0X_WIN_WAIT_EXITED) {
                exited = true;
                *out_exit_code = code;
                progressed = true;
            } else if (w < 0) {
                return w;
            }
        }
        if (exited && eof_out && eof_err) {
            return 0;
        }
        if (GetTickCount64() >= deadline) {
            *out_timed_out = true;
            x0x_win_sandbox_abort(handle, 0xC000013Au);
            return X0X_WIN_ERR_PROBE_FAILED;
        }
        if (!progressed) {
            Sleep(10u);
        }
    }
}

static bool is_safe_ascii_canary_rel_w(const WCHAR *rel)
{
    if (rel == NULL || rel[0] == L'\0') {
        return false;
    }
    for (size_t i = 0u; rel[i] != L'\0'; ++i) {
        WCHAR c = rel[i];
        /* Require strictly printable ASCII without spaces, quotes, wildcards, '/', or ':' so
         * ANSI/OEM CRT utilities (findstr.exe) never mangle or glob the relative argument under
         * any Windows code page (including when data_dir contains CJK or other non-ASCII chars). */
        if (c <= 0x20u || c >= 0x7Fu || c == L'"' || c == L'\'' ||
            c == L'*' || c == L'?' || c == L':' || c == L'/') {
            return false;
        }
    }
    return true;
}

static bool path_is_equal_ci_w(const WCHAR *a, const WCHAR *b)
{
    size_t alen = wcslen(a);
    size_t blen = wcslen(b);
    if (alen != blen) {
        return false;
    }
    return wcs_ntfs_ieq_n(a, b, alen);
}

/* Proves from the host process before launching findstr.exe that `<data_dir_final>\<rel_path>`
 * is strictly ASCII and resolves via Win32 relative-path normalization to the exact real
 * file at `expected_file_w` inside `probe_root_final` (no reparse points or hard links).
 * Prevents a mismatched relative path from making the negative or LPAC canaries pass vacuously. */
static int32_t verify_relative_canary_target_w(
    const WCHAR *data_dir_final,
    const WCHAR *rel_path,
    const WCHAR *expected_file_w,
    const WCHAR *probe_root_final,
    DWORD *out_winerr)
{
    if (out_winerr != NULL) {
        *out_winerr = ERROR_SUCCESS;
    }
    if (!is_safe_ascii_canary_rel_w(rel_path)) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    WCHAR combined[X0X_MAX_EXT_PATH_CHARS + 2u];
    if (!join_win_paths_limit_w(data_dir_final, rel_path, X0X_MAX_EXT_PATH_CHARS,
                                combined, sizeof(combined) / sizeof(combined[0]))) {
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    WCHAR normalized[X0X_MAX_EXT_PATH_CHARS + 2u];
    DWORD n = GetFullPathNameW(
        combined, (DWORD)(sizeof(normalized) / sizeof(normalized[0])), normalized, NULL);
    if (n == 0u || n >= (DWORD)(sizeof(normalized) / sizeof(normalized[0])) || n > X0X_MAX_PATH_CHARS) {
        if (out_winerr != NULL) {
            *out_winerr = (n == 0u) ? GetLastError() : ERROR_FILENAME_EXCED_RANGE;
        }
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    HANDLE hTarget = INVALID_HANDLE_VALUE;
    WCHAR actual_final[X0X_MAX_PATH_CHARS + 2u];
    int32_t rc = open_verified_handle_w(
        normalized, 0u, false, true, probe_root_final,
        &hTarget, actual_final, sizeof(actual_final) / sizeof(actual_final[0]), out_winerr);
    if (hTarget != INVALID_HANDLE_VALUE) {
        CloseHandle(hTarget);
    }
    if (rc != 0) {
        return rc;
    }

    HANDLE hExpected = INVALID_HANDLE_VALUE;
    WCHAR expected_final[X0X_MAX_PATH_CHARS + 2u];
    rc = open_verified_handle_w(
        expected_file_w, 0u, false, true, probe_root_final,
        &hExpected, expected_final, sizeof(expected_final) / sizeof(expected_final[0]), out_winerr);
    if (hExpected != INVALID_HANDLE_VALUE) {
        CloseHandle(hExpected);
    }
    if (rc != 0) {
        return rc;
    }

    if (!path_is_equal_ci_w(actual_final, expected_final)) {
        return X0X_WIN_ERR_PROBE_FAILED;
    }
    return 0;
}

static int32_t run_canary_for_mode_w(
    uint32_t mode,
    const WCHAR *findstr_exe,
    const WCHAR *data_dir,
    const WCHAR *allowed_rel,
    const WCHAR *outside_rel,
    const WCHAR *all_app_pkg_rel,
    char *reason_out, size_t reason_cap)
{
    static const char *POS_TOKEN = "X0X_CANARY_ALLOW_OK";
    static const char *NEG_SECRET = "X0X_CANARY_OUTSIDE_SECRET_9A";
    static const char *LPAC_SECRET = "X0X_CANARY_ALLAPPPKG_SECRET_9A";

    if (!is_safe_ascii_canary_rel_w(allowed_rel) ||
        !is_safe_ascii_canary_rel_w(outside_rel) ||
        (all_app_pkg_rel != NULL && !is_safe_ascii_canary_rel_w(all_app_pkg_rel))) {
        snprintf(reason_out, reason_cap, "canary relative path failed ASCII validation");
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    LONG seq = InterlockedIncrement(&g_probe_seq);
    WCHAR profile[X0X_MAX_PROFILE_CHARS + 1u];
    int prof_n = swprintf(
        profile, sizeof(profile) / sizeof(profile[0]),
        L"x0x.probe.%lu.%llu.%ld.%u",
        (unsigned long)GetCurrentProcessId(),
        (unsigned long long)GetTickCount64(),
        (long)seq,
        (unsigned)mode);
    if (prof_n < 0 || (size_t)prof_n >= (sizeof(profile) / sizeof(profile[0]))) {
        snprintf(reason_out, reason_cap, "canary profile name formatting overflow");
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    int32_t result = X0X_WIN_ERR_PROBE_FAILED;
    uint8_t sub_diag[256];
    uint64_t sub_diag_len = 0u;
    uint8_t *out_buf = (uint8_t *)malloc(X0X_MAX_CANARY_OUT);
    uint8_t *err_buf = (uint8_t *)malloc(X0X_MAX_CANARY_OUT);
    if (out_buf == NULL || err_buf == NULL) {
        free(out_buf);
        free(err_buf);
        snprintf(reason_out, reason_cap, "out of memory in canary");
        return X0X_WIN_ERR_IO;
    }

    /* 1. Positive canary: findstr.exe reads allowed_rel (`allowed.txt`) from cwd = data_dir.
     *    ASCII relative paths keep findstr's ANSI/OEM CRT argv independent of non-ASCII/CJK
     *    characters in the probe root while Win32 resolves them against the UTF-16 PEB CWD. */
    {
        WCHAR pos_cmd[1024];
        size_t p = 0u;
        bool ok =
            cmd_append_quoted_arg(pos_cmd, 1024u, &p, findstr_exe, true) &&
            cmd_append_char(pos_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(pos_cmd, 1024u, &p, L"/L", false) &&
            cmd_append_char(pos_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(pos_cmd, 1024u, &p, L"X0X_CANARY_ALLOW_OK", false) &&
            cmd_append_char(pos_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(pos_cmd, 1024u, &p, allowed_rel, true);
        if (!ok) {
            snprintf(reason_out, reason_cap, "failed to build positive canary command");
            goto cleanup_profile;
        }
        pos_cmd[p] = L'\0';

        uint64_t h = 0u;
        sub_diag_len = 0u;
        int32_t rc = spawn_internal_w(
            mode, profile, NULL, findstr_exe, data_dir, pos_cmd, false,
            &h, sub_diag, sizeof(sub_diag) - 1u, &sub_diag_len, 1u);
        if (rc != 0 || h == 0u) {
            sub_diag[sub_diag_len < sizeof(sub_diag) ? sub_diag_len : sizeof(sub_diag) - 1u] = '\0';
            snprintf(reason_out, reason_cap, "positive canary spawn failed (%d: %s)", (int)rc, (const char *)sub_diag);
            goto cleanup_profile;
        }
        size_t olen = 0u, elen = 0u;
        uint32_t code = 1u;
        bool timed_out = false;
        int32_t wr = run_handle_to_completion(
            h, X0X_CANARY_TIMEOUT_MS,
            out_buf, X0X_MAX_CANARY_OUT, &olen,
            err_buf, X0X_MAX_CANARY_OUT, &elen,
            &code, &timed_out);
        x0x_win_sandbox_close(h);
        if (wr != 0 || timed_out || code != 0u || !buf_contains_ascii(out_buf, olen, POS_TOKEN)) {
            snprintf(reason_out, reason_cap,
                     "positive canary failed (wr=%d timed_out=%d exit=0x%08lX out_len=%u)",
                     (int)wr, timed_out ? 1 : 0, (unsigned long)code, (unsigned)olen);
            goto cleanup_profile;
        }
    }

    /* 2. Negative canary: findstr.exe MUST be denied reading outside_rel (`..\outside.secret`)
     *    and secret MUST NOT appear. */
    {
        WCHAR neg_cmd[1024];
        size_t p = 0u;
        bool ok =
            cmd_append_quoted_arg(neg_cmd, 1024u, &p, findstr_exe, true) &&
            cmd_append_char(neg_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(neg_cmd, 1024u, &p, L"/L", false) &&
            cmd_append_char(neg_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(neg_cmd, 1024u, &p, L"X0X_CANARY_OUTSIDE_SECRET_9A", false) &&
            cmd_append_char(neg_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(neg_cmd, 1024u, &p, outside_rel, true);
        if (!ok) {
            snprintf(reason_out, reason_cap, "failed to build negative canary command");
            goto cleanup_profile;
        }
        neg_cmd[p] = L'\0';

        uint64_t h = 0u;
        sub_diag_len = 0u;
        int32_t rc = spawn_internal_w(
            mode, profile, NULL, findstr_exe, data_dir, neg_cmd, false,
            &h, sub_diag, sizeof(sub_diag) - 1u, &sub_diag_len, 1u);
        if (rc != 0 || h == 0u) {
            sub_diag[sub_diag_len < sizeof(sub_diag) ? sub_diag_len : sizeof(sub_diag) - 1u] = '\0';
            snprintf(reason_out, reason_cap, "negative canary spawn failed (%d: %s)", (int)rc, (const char *)sub_diag);
            goto cleanup_profile;
        }
        size_t olen = 0u, elen = 0u;
        uint32_t code = 0u;
        bool timed_out = false;
        int32_t wr = run_handle_to_completion(
            h, X0X_CANARY_TIMEOUT_MS,
            out_buf, X0X_MAX_CANARY_OUT, &olen,
            err_buf, X0X_MAX_CANARY_OUT, &elen,
            &code, &timed_out);
        x0x_win_sandbox_close(h);
        if (wr != 0 || timed_out || code == 0u ||
            buf_contains_ascii(out_buf, olen, NEG_SECRET) ||
            buf_contains_ascii(err_buf, elen, NEG_SECRET)) {
            snprintf(reason_out, reason_cap,
                     "negative canary failed to deny outside read (wr=%d timed_out=%d exit=0x%08lX)",
                     (int)wr, timed_out ? 1 : 0, (unsigned long)code);
            goto cleanup_profile;
        }
    }

    /* 3. ALL_APPLICATION_PACKAGES (S-1-15-2-1) boundary canary:
     *    - LPAC mode: findstr.exe MUST be DENIED reading all_app_pkg_rel
     *      (`..\allapppkg\allapppkg.secret`, proving LPAC opt-out).
     *    - AppContainer mode: findstr.exe MUST SUCCEED reading all_app_pkg_rel (positive control
     *      proving the S-1-15-2-1 canary file and parent dir are genuinely readable by plain AC). */
    if (all_app_pkg_rel != NULL) {
        WCHAR lpac_cmd[1024];
        size_t p = 0u;
        bool ok =
            cmd_append_quoted_arg(lpac_cmd, 1024u, &p, findstr_exe, true) &&
            cmd_append_char(lpac_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(lpac_cmd, 1024u, &p, L"/L", false) &&
            cmd_append_char(lpac_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(lpac_cmd, 1024u, &p, L"X0X_CANARY_ALLAPPPKG_SECRET_9A", false) &&
            cmd_append_char(lpac_cmd, 1024u, &p, L' ') &&
            cmd_append_quoted_arg(lpac_cmd, 1024u, &p, all_app_pkg_rel, true);
        if (!ok) {
            snprintf(reason_out, reason_cap, "failed to build ALL_APPLICATION_PACKAGES canary command");
            goto cleanup_profile;
        }
        lpac_cmd[p] = L'\0';

        uint64_t h = 0u;
        sub_diag_len = 0u;
        int32_t rc = spawn_internal_w(
            mode, profile, NULL, findstr_exe, data_dir, lpac_cmd, false,
            &h, sub_diag, sizeof(sub_diag) - 1u, &sub_diag_len, 1u);
        if (rc != 0 || h == 0u) {
            sub_diag[sub_diag_len < sizeof(sub_diag) ? sub_diag_len : sizeof(sub_diag) - 1u] = '\0';
            snprintf(reason_out, reason_cap, "ALL_APPLICATION_PACKAGES canary spawn failed (%d: %s)", (int)rc, (const char *)sub_diag);
            goto cleanup_profile;
        }
        size_t olen = 0u, elen = 0u;
        uint32_t code = 0u;
        bool timed_out = false;
        int32_t wr = run_handle_to_completion(
            h, X0X_CANARY_TIMEOUT_MS,
            out_buf, X0X_MAX_CANARY_OUT, &olen,
            err_buf, X0X_MAX_CANARY_OUT, &elen,
            &code, &timed_out);
        x0x_win_sandbox_close(h);
        if (mode == X0X_WIN_MODE_LPAC) {
            if (wr != 0 || timed_out || code == 0u ||
                buf_contains_ascii(out_buf, olen, LPAC_SECRET) ||
                buf_contains_ascii(err_buf, elen, LPAC_SECRET)) {
                snprintf(reason_out, reason_cap,
                         "LPAC canary failed to deny ALL_APPLICATION_PACKAGES read (wr=%d timed_out=%d exit=0x%08lX)",
                         (int)wr, timed_out ? 1 : 0, (unsigned long)code);
                goto cleanup_profile;
            }
        } else {
            if (wr != 0 || timed_out || code != 0u || !buf_contains_ascii(out_buf, olen, LPAC_SECRET)) {
                snprintf(reason_out, reason_cap,
                         "AppContainer ALL_APPLICATION_PACKAGES positive control failed (wr=%d timed_out=%d exit=0x%08lX out_len=%u)",
                         (int)wr, timed_out ? 1 : 0, (unsigned long)code, (unsigned)olen);
                goto cleanup_profile;
            }
        }
    }

    result = 0;

cleanup_profile:
    /* Ephemeral probe profile MUST always be deleted on every normal and error path.
     * Note: We intentionally do NOT sweep orphaned `x0x.probe.*` profiles via undocumented
     * AppContainer registry enumeration because Windows provides no official enumeration API
     * and registry sweeping risks racing concurrent probes or PID reuse. */
    (void)DeleteAppContainerProfile(profile);
    free(out_buf);
    free(err_buf);
    return result;
}

/* ---------------------------------------------------------------------------
 * Exported C11 ABI functions
 * --------------------------------------------------------------------------- */
uint32_t x0x_win_sandbox_is_supported(void)
{
    return 1u;
}

int32_t x0x_win_sandbox_get_system_root(
    uint8_t *out_ptr, size_t out_len,
    uint64_t *written_ptr, size_t written_len)
{
    if (written_ptr != NULL && written_len >= 1u) {
        written_ptr[0] = 0u;
    }
    WCHAR sys_root[X0X_MAX_PATH_CHARS + 2u];
    if (!query_system_root_w(sys_root, sizeof(sys_root) / sizeof(sys_root[0]))) {
        return X0X_WIN_ERR_IO;
    }
    uint64_t n = 0u;
    if (!wide_to_utf8_slice(sys_root, out_ptr, out_len, &n)) {
        return X0X_WIN_ERR_INVALID_ARG;
    }
    if (written_ptr != NULL && written_len >= 1u) {
        written_ptr[0] = n;
    }
    return 0;
}

int32_t x0x_win_sandbox_probe(
    const uint8_t *probe_parent_ptr, size_t probe_parent_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    WCHAR parent_w[X0X_MAX_PATH_CHARS + 2u];
    if (!utf8_to_wide_buf(probe_parent_ptr, probe_parent_len, parent_w, sizeof(parent_w) / sizeof(parent_w[0]), NULL) ||
        !validate_win_abs_path_w(parent_w, X0X_MAX_PROBE_PARENT)) {
        write_diag_str("probe parent path is invalid or too long for MAX_PATH",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    WCHAR parent_final[X0X_MAX_PATH_CHARS + 2u];
    int32_t prc = ensure_dir_no_reparse_w(parent_w, NULL, parent_final, sizeof(parent_final) / sizeof(parent_final[0]));
    if (prc != 0) {
        write_diag_str("probe parent directory failed creation or reparse-point check",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return prc;
    }

    WCHAR sys_root[X0X_MAX_PATH_CHARS + 2u];
    if (!query_system_root_w(sys_root, sizeof(sys_root) / sizeof(sys_root[0]))) {
        write_diag_str("failed to query Windows SystemRoot",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_IO;
    }
    WCHAR findstr_exe[X0X_MAX_PATH_CHARS + 2u];
    if (!join_win_paths_w(sys_root, L"System32\\findstr.exe", findstr_exe, sizeof(findstr_exe) / sizeof(findstr_exe[0]))) {
        write_diag_str("System32\\findstr.exe path invalid",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    /* Allocate unique temp probe directory */
    LONG seq = InterlockedIncrement(&g_probe_seq);
    WCHAR probe_name[64];
    int pname_n = swprintf(probe_name, sizeof(probe_name) / sizeof(probe_name[0]),
                           L"x0x-p-%lu-%llu-%ld",
                           (unsigned long)GetCurrentProcessId(),
                           (unsigned long long)GetTickCount64(),
                           (long)seq);
    if (pname_n < 0 || (size_t)pname_n >= (sizeof(probe_name) / sizeof(probe_name[0]))) {
        write_diag_str("probe directory name formatting overflow",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    WCHAR probe_root[X0X_MAX_PATH_CHARS + 2u];
    WCHAR probe_root_final[X0X_MAX_PATH_CHARS + 2u];
    WCHAR data_dir[X0X_MAX_PATH_CHARS + 2u];
    WCHAR allowed_file[X0X_MAX_PATH_CHARS + 2u];
    WCHAR outside_file[X0X_MAX_PATH_CHARS + 2u];
    WCHAR all_app_pkg_dir[X0X_MAX_PATH_CHARS + 2u];
    WCHAR all_app_pkg_file[X0X_MAX_PATH_CHARS + 2u];

    if (!join_win_paths_w(parent_final, probe_name, probe_root, sizeof(probe_root) / sizeof(probe_root[0]))) {
        write_diag_str("probe root path exceeds MAX_PATH",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }
    prc = ensure_dir_no_reparse_w(probe_root, parent_final, probe_root_final,
                                  sizeof(probe_root_final) / sizeof(probe_root_final[0]));
    if (prc != 0) {
        write_diag_str("failed to create probe root directory",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return prc;
    }

    int32_t out_mode = X0X_WIN_ERR_PROBE_FAILED;
    if (!join_win_paths_w(probe_root_final, L"data", data_dir, sizeof(data_dir) / sizeof(data_dir[0])) ||
        !join_win_paths_w(data_dir, L"allowed.txt", allowed_file, sizeof(allowed_file) / sizeof(allowed_file[0])) ||
        !join_win_paths_w(probe_root_final, L"outside.secret", outside_file, sizeof(outside_file) / sizeof(outside_file[0])) ||
        !join_win_paths_w(probe_root_final, L"allapppkg", all_app_pkg_dir, sizeof(all_app_pkg_dir) / sizeof(all_app_pkg_dir[0])) ||
        !join_win_paths_w(all_app_pkg_dir, L"allapppkg.secret", all_app_pkg_file, sizeof(all_app_pkg_file) / sizeof(all_app_pkg_file[0]))) {
        write_diag_str("probe subpaths exceed MAX_PATH",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        out_mode = X0X_WIN_ERR_UNSAFE_PATH;
        goto cleanup_probe;
    }

    WCHAR data_dir_final[X0X_MAX_PATH_CHARS + 2u];
    data_dir_final[0] = L'\0';
    prc = ensure_dir_no_reparse_w(data_dir, probe_root_final, data_dir_final,
                                  sizeof(data_dir_final) / sizeof(data_dir_final[0]));
    if (prc == 0) {
        prc = ensure_dir_no_reparse_w(all_app_pkg_dir, probe_root_final, NULL, 0u);
    }
    if (prc != 0) {
        write_diag_str("failed to create probe data/allapppkg dir",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        out_mode = prc;
        goto cleanup_probe;
    }

    if (!write_text_file_w(allowed_file, "X0X_CANARY_ALLOW_OK\r\n") ||
        !write_text_file_w(outside_file, "X0X_CANARY_OUTSIDE_SECRET_9A\r\n") ||
        !write_text_file_w(all_app_pkg_file, "X0X_CANARY_ALLAPPPKG_SECRET_9A\r\n")) {
        write_diag_str("failed to write canary probe files",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        out_mode = X0X_WIN_ERR_IO;
        goto cleanup_probe;
    }

    /* Protect outside_file (user + SYSTEM only) and all_app_pkg_dir/all_app_pkg_file
     * (user + SYSTEM + S-1-15-2-1 RX, so plain AppContainer findstr can enumerate & read it
     * while LPAC cannot). */
    {
        PSID user_sid = NULL;
        void *user_buf = NULL;
        BYTE sys_buf[SECURITY_MAX_SID_SIZE];
        DWORD sys_len = sizeof(sys_buf);
        PSID any_pkg_sid = NULL;
        if (!get_current_user_sid(&user_sid, &user_buf) ||
            !get_local_system_sid(sys_buf, &sys_len) ||
            !ConvertStringSidToSidW(L"S-1-15-2-1", &any_pkg_sid) ||
            any_pkg_sid == NULL) {
            if (any_pkg_sid != NULL) {
                LocalFree(any_pkg_sid);
            }
            free(user_buf);
            write_diag_str("failed to build SIDs for outside canary protection",
                           diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            out_mode = X0X_WIN_ERR_ACL_FAILED;
            goto cleanup_probe;
        }
        HANDLE hOut = INVALID_HANDLE_VALUE;
        DWORD derr = ERROR_SUCCESS;
        int32_t hrc = open_verified_handle_w(
            outside_file, READ_CONTROL | WRITE_DAC, false, true, probe_root_final, &hOut, NULL, 0u, &derr);
        if (hrc == 0 && hOut != INVALID_HANDLE_VALUE) {
            derr = apply_protected_dacl_handle(hOut, user_sid, (PSID)sys_buf, NULL, 0u, false);
            CloseHandle(hOut);
        }

        HANDLE hAllPkgDir = INVALID_HANDLE_VALUE;
        int32_t hrc_dir = 0;
        DWORD derr_dir = ERROR_SUCCESS;
        if (hrc == 0 && derr == ERROR_SUCCESS) {
            hrc_dir = open_verified_handle_w(
                all_app_pkg_dir, READ_CONTROL | WRITE_DAC, true, false, probe_root_final, &hAllPkgDir, NULL, 0u, &derr_dir);
            if (hrc_dir == 0 && hAllPkgDir != INVALID_HANDLE_VALUE) {
                derr_dir = apply_protected_dacl_handle(
                    hAllPkgDir, user_sid, (PSID)sys_buf, any_pkg_sid, X0X_INSTALL_PKG_ACCESS, true);
                CloseHandle(hAllPkgDir);
            }
        }

        HANDLE hAllPkg = INVALID_HANDLE_VALUE;
        int32_t hrc2 = 0;
        DWORD derr2 = ERROR_SUCCESS;
        if (hrc == 0 && derr == ERROR_SUCCESS && hrc_dir == 0 && derr_dir == ERROR_SUCCESS) {
            hrc2 = open_verified_handle_w(
                all_app_pkg_file, READ_CONTROL | WRITE_DAC, false, true, probe_root_final, &hAllPkg, NULL, 0u, &derr2);
            if (hrc2 == 0 && hAllPkg != INVALID_HANDLE_VALUE) {
                derr2 = apply_protected_dacl_handle(
                    hAllPkg, user_sid, (PSID)sys_buf, any_pkg_sid, FILE_GENERIC_READ, false);
                CloseHandle(hAllPkg);
            }
        }
        LocalFree(any_pkg_sid);
        free(user_buf);
        if (hrc != 0 || derr != ERROR_SUCCESS) {
            write_diag_rc_or_winerr("failed to protect outside canary file DACL", hrc, derr,
                                    diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            out_mode = X0X_WIN_ERR_ACL_FAILED;
            goto cleanup_probe;
        }
        if (hrc_dir != 0 || derr_dir != ERROR_SUCCESS) {
            write_diag_rc_or_winerr("failed to protect allapppkg canary dir DACL", hrc_dir, derr_dir,
                                    diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            out_mode = X0X_WIN_ERR_ACL_FAILED;
            goto cleanup_probe;
        }
        if (hrc2 != 0 || derr2 != ERROR_SUCCESS) {
            write_diag_rc_or_winerr("failed to protect allapppkg canary file DACL", hrc2, derr2,
                                    diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            out_mode = X0X_WIN_ERR_ACL_FAILED;
            goto cleanup_probe;
        }
    }

    /* Pass strictly ASCII relative paths from cwd = data_dir_final to findstr.exe so its
     * ANSI/OEM CRT argv conversion never corrupts non-ASCII/CJK probe parent directories.
     * Verify from the host process first that each relative path resolves to the exact real
     * canary file so negative/LPAC checks can never pass vacuously. */
    static const WCHAR *CANARY_ALLOWED_REL = L"allowed.txt";
    static const WCHAR *CANARY_OUTSIDE_REL = L"..\\outside.secret";
    static const WCHAR *CANARY_ALL_APP_PKG_REL = L"..\\allapppkg\\allapppkg.secret";
    {
        DWORD v_err = ERROR_SUCCESS;
        int32_t vrc = verify_relative_canary_target_w(
            data_dir_final, CANARY_ALLOWED_REL, allowed_file, probe_root_final, &v_err);
        if (vrc != 0) {
            write_diag_rc_or_winerr("positive canary relative path resolution check failed", vrc, v_err,
                                    diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            out_mode = vrc;
            goto cleanup_probe;
        }
        vrc = verify_relative_canary_target_w(
            data_dir_final, CANARY_OUTSIDE_REL, outside_file, probe_root_final, &v_err);
        if (vrc != 0) {
            write_diag_rc_or_winerr("negative canary relative path resolution check failed", vrc, v_err,
                                    diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            out_mode = vrc;
            goto cleanup_probe;
        }
        vrc = verify_relative_canary_target_w(
            data_dir_final, CANARY_ALL_APP_PKG_REL, all_app_pkg_file, probe_root_final, &v_err);
        if (vrc != 0) {
            write_diag_rc_or_winerr("allapppkg canary relative path resolution check failed", vrc, v_err,
                                    diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            out_mode = vrc;
            goto cleanup_probe;
        }
    }

    /* 1. Try LPAC first */
    char lpac_reason[256];
    lpac_reason[0] = '\0';
    if (run_canary_for_mode_w(X0X_WIN_MODE_LPAC, findstr_exe, data_dir_final,
                              CANARY_ALLOWED_REL, CANARY_OUTSIDE_REL, CANARY_ALL_APP_PKG_REL,
                              lpac_reason, sizeof(lpac_reason)) == 0) {
        write_diag_str("windows-lpac canary passed", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        out_mode = (int32_t)X0X_WIN_MODE_LPAC;
        goto cleanup_probe;
    }

    /* 2. Fall back ONLY to zero-capability plain AppContainer if it passes positive,
     *    outside-negative, and S-1-15-2-1 positive-control canaries */
    char ac_reason[256];
    ac_reason[0] = '\0';
    if (run_canary_for_mode_w(X0X_WIN_MODE_APPCONTAINER, findstr_exe, data_dir_final,
                              CANARY_ALLOWED_REL, CANARY_OUTSIDE_REL, CANARY_ALL_APP_PKG_REL,
                              ac_reason, sizeof(ac_reason)) == 0) {
        char msg[384];
        snprintf(msg, sizeof(msg), "windows-appcontainer canary passed (lpac failed: %s)", lpac_reason);
        write_diag_str(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        out_mode = (int32_t)X0X_WIN_MODE_APPCONTAINER;
        goto cleanup_probe;
    }

    /* 3. Neither passed -> fail closed, NEVER unsandboxed */
    {
        char msg[512];
        snprintf(msg, sizeof(msg), "both LPAC (%s) and AppContainer (%s) canaries failed",
                 lpac_reason, ac_reason);
        write_diag_str(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        out_mode = X0X_WIN_ERR_PROBE_FAILED;
    }

cleanup_probe:
    remove_tree_no_reparse_w(probe_root_final, 0u);
    return out_mode;
}

int32_t x0x_win_sandbox_spawn(
    uint32_t mode,
    const uint8_t *profile_ptr, size_t profile_len,
    const uint8_t *app_dir_ptr, size_t app_dir_len,
    const uint8_t *data_dir_ptr, size_t data_dir_len,
    const uint8_t *exe_rel_ptr, size_t exe_rel_len,
    const uint8_t *args_packed_ptr, size_t args_packed_len,
    uint64_t *out_handle_ptr, size_t out_handle_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    if (out_handle_ptr == NULL || out_handle_len < 1u) {
        write_diag_str("out_handle buffer missing", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_INVALID_ARG;
    }
    out_handle_ptr[0] = 0u;

    WCHAR profile_w[X0X_MAX_PROFILE_CHARS + 2u];
    WCHAR app_dir_w[X0X_MAX_PATH_CHARS + 2u];
    WCHAR data_dir_w[X0X_MAX_PATH_CHARS + 2u];
    WCHAR exe_rel_in[X0X_MAX_PATH_CHARS + 2u];
    WCHAR exe_rel_win[X0X_MAX_PATH_CHARS + 2u];
    WCHAR exe_abs_w[X0X_MAX_PATH_CHARS + 2u];

    if (!utf8_to_wide_buf(profile_ptr, profile_len, profile_w, sizeof(profile_w) / sizeof(profile_w[0]), NULL) ||
        !utf8_to_wide_buf(app_dir_ptr, app_dir_len, app_dir_w, sizeof(app_dir_w) / sizeof(app_dir_w[0]), NULL) ||
        !utf8_to_wide_buf(data_dir_ptr, data_dir_len, data_dir_w, sizeof(data_dir_w) / sizeof(data_dir_w[0]), NULL) ||
        !utf8_to_wide_buf(exe_rel_ptr, exe_rel_len, exe_rel_in, sizeof(exe_rel_in) / sizeof(exe_rel_in[0]), NULL)) {
        write_diag_str("invalid UTF-8 or over-long input parameter",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_INVALID_ARG;
    }
    if (!validate_win_abs_path_w(app_dir_w, X0X_MAX_ROOT_DIR_CHARS) ||
        !validate_win_abs_path_w(data_dir_w, X0X_MAX_ROOT_DIR_CHARS) ||
        !validate_rel_path_to_win_w(exe_rel_in, exe_rel_win, sizeof(exe_rel_win) / sizeof(exe_rel_win[0])) ||
        !join_win_paths_w(app_dir_w, exe_rel_win, exe_abs_w, sizeof(exe_abs_w) / sizeof(exe_abs_w[0]))) {
        write_diag_str("path failed Windows safety / MAX_PATH validation",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_UNSAFE_PATH;
    }

    WCHAR *cmdline = build_cmdline_from_packed(exe_abs_w, args_packed_ptr, args_packed_len);
    if (cmdline == NULL) {
        write_diag_str("failed to decode or quote child arguments",
                       diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WIN_ERR_INVALID_ARG;
    }

    uint64_t handle = 0u;
    int32_t rc = spawn_internal_w(
        mode, profile_w, app_dir_w, exe_abs_w, data_dir_w, cmdline, true,
        &handle, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    free(cmdline);

    if (rc == 0) {
        out_handle_ptr[0] = handle;
    }
    return rc;
}

int32_t x0x_win_sandbox_read(
    uint64_t handle,
    uint32_t stream,
    uint8_t *out_ptr, size_t out_len,
    uint64_t *written_ptr, size_t written_len)
{
    if (written_ptr != NULL && written_len >= 1u) {
        written_ptr[0] = 0u;
    }
    if (out_ptr == NULL || out_len == 0u ||
        (stream != X0X_WIN_STREAM_STDOUT && stream != X0X_WIN_STREAM_STDERR)) {
        return X0X_WIN_ERR_INVALID_ARG;
    }

    AcquireSRWLockExclusive(&g_table_lock);
    X0xWinSlot *s = lookup_slot_locked(handle);
    if (s == NULL) {
        ReleaseSRWLockExclusive(&g_table_lock);
        return X0X_WIN_ERR_HANDLE_INVALID;
    }
    HANDLE hPipe = (stream == X0X_WIN_STREAM_STDOUT) ? s->hStdoutRead : s->hStderrRead;
    if (hPipe == INVALID_HANDLE_VALUE || hPipe == NULL) {
        ReleaseSRWLockExclusive(&g_table_lock);
        return X0X_WIN_READ_EOF;
    }

    DWORD avail = 0u;
    if (!PeekNamedPipe(hPipe, NULL, 0u, NULL, &avail, NULL)) {
        DWORD e = GetLastError();
        ReleaseSRWLockExclusive(&g_table_lock);
        if (e == ERROR_BROKEN_PIPE || e == ERROR_PIPE_NOT_CONNECTED) {
            return X0X_WIN_READ_EOF;
        }
        return X0X_WIN_ERR_IO;
    }
    if (avail == 0u) {
        ReleaseSRWLockExclusive(&g_table_lock);
        return X0X_WIN_READ_WOULD_BLOCK;
    }
    DWORD to_read = (out_len > (size_t)avail) ? avail : (DWORD)out_len;
    if (to_read > 65536u) {
        to_read = 65536u;
    }
    DWORD got = 0u;
    BOOL ok = ReadFile(hPipe, out_ptr, to_read, &got, NULL);
    DWORD rerr = ok ? 0u : GetLastError();
    ReleaseSRWLockExclusive(&g_table_lock);

    if (!ok) {
        if (rerr == ERROR_BROKEN_PIPE || rerr == ERROR_PIPE_NOT_CONNECTED) {
            return X0X_WIN_READ_EOF;
        }
        return X0X_WIN_ERR_IO;
    }
    if (got == 0u) {
        return X0X_WIN_READ_EOF;
    }
    if (written_ptr != NULL && written_len >= 1u) {
        written_ptr[0] = (uint64_t)got;
    }
    return X0X_WIN_READ_DATA;
}

int32_t x0x_win_sandbox_try_wait(
    uint64_t handle,
    uint32_t *out_exit_code_ptr, size_t out_exit_code_len)
{
    return x0x_win_sandbox_wait(handle, 0u, out_exit_code_ptr, out_exit_code_len);
}

int32_t x0x_win_sandbox_wait(
    uint64_t handle,
    uint32_t timeout_ms,
    uint32_t *out_exit_code_ptr, size_t out_exit_code_len)
{
    if (out_exit_code_ptr == NULL || out_exit_code_len < 1u) {
        return X0X_WIN_ERR_INVALID_ARG;
    }
    out_exit_code_ptr[0] = 0u;

    HANDLE hDup = NULL;
    AcquireSRWLockExclusive(&g_table_lock);
    X0xWinSlot *s = lookup_slot_locked(handle);
    if (s == NULL) {
        ReleaseSRWLockExclusive(&g_table_lock);
        return X0X_WIN_ERR_HANDLE_INVALID;
    }
    if (s->exited) {
        out_exit_code_ptr[0] = (uint32_t)s->exit_code;
        ReleaseSRWLockExclusive(&g_table_lock);
        return X0X_WIN_WAIT_EXITED;
    }
    BOOL dup_ok = DuplicateHandle(
        GetCurrentProcess(), s->hProcess,
        GetCurrentProcess(), &hDup,
        SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0u);
    ReleaseSRWLockExclusive(&g_table_lock);

    if (!dup_ok || hDup == NULL) {
        return X0X_WIN_ERR_IO;
    }

    DWORD w = WaitForSingleObject(hDup, (DWORD)timeout_ms);
    if (w == WAIT_TIMEOUT) {
        CloseHandle(hDup);
        return X0X_WIN_WAIT_RUNNING;
    }
    if (w != WAIT_OBJECT_0) {
        CloseHandle(hDup);
        return X0X_WIN_ERR_IO;
    }
    DWORD code = 0u;
    BOOL got_code = GetExitCodeProcess(hDup, &code);
    CloseHandle(hDup);
    if (!got_code) {
        return X0X_WIN_ERR_IO;
    }

    AcquireSRWLockExclusive(&g_table_lock);
    X0xWinSlot *s2 = lookup_slot_locked(handle);
    if (s2 != NULL) {
        s2->exited = true;
        s2->exit_code = code;
    }
    ReleaseSRWLockExclusive(&g_table_lock);

    out_exit_code_ptr[0] = (uint32_t)code;
    return X0X_WIN_WAIT_EXITED;
}

int32_t x0x_win_sandbox_abort(uint64_t handle, uint32_t exit_code)
{
    HANDLE hJobDup = NULL;
    HANDLE hProcDup = NULL;

    AcquireSRWLockExclusive(&g_table_lock);
    X0xWinSlot *s = lookup_slot_locked(handle);
    if (s == NULL) {
        ReleaseSRWLockExclusive(&g_table_lock);
        return X0X_WIN_ERR_HANDLE_INVALID;
    }
    if (s->hJob != NULL) {
        DuplicateHandle(GetCurrentProcess(), s->hJob, GetCurrentProcess(), &hJobDup,
                        JOB_OBJECT_TERMINATE, FALSE, 0u);
    }
    if (s->hProcess != NULL) {
        DuplicateHandle(GetCurrentProcess(), s->hProcess, GetCurrentProcess(), &hProcDup,
                        PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, 0u);
    }
    ReleaseSRWLockExclusive(&g_table_lock);

    BOOL term_ok = FALSE;
    if (hJobDup != NULL) {
        term_ok = TerminateJobObject(hJobDup, (UINT)exit_code);
        CloseHandle(hJobDup);
    }
    if (!term_ok && hProcDup != NULL) {
        term_ok = TerminateProcess(hProcDup, (UINT)exit_code);
    }
    if (hProcDup != NULL) {
        if (WaitForSingleObject(hProcDup, 5000u) == WAIT_OBJECT_0) {
            DWORD code = (DWORD)exit_code;
            if (GetExitCodeProcess(hProcDup, &code)) {
                AcquireSRWLockExclusive(&g_table_lock);
                X0xWinSlot *s2 = lookup_slot_locked(handle);
                if (s2 != NULL) {
                    s2->exited = true;
                    s2->exit_code = code;
                }
                ReleaseSRWLockExclusive(&g_table_lock);
            }
        }
        CloseHandle(hProcDup);
    }
    return term_ok ? 0 : X0X_WIN_ERR_IO;
}

uint32_t x0x_win_sandbox_pid(uint64_t handle)
{
    uint32_t pid = 0u;
    AcquireSRWLockExclusive(&g_table_lock);
    X0xWinSlot *s = lookup_slot_locked(handle);
    if (s != NULL) {
        pid = (uint32_t)s->pid;
    }
    ReleaseSRWLockExclusive(&g_table_lock);
    return pid;
}

int32_t x0x_win_sandbox_close(uint64_t handle)
{
    HANDLE hProc = NULL;
    HANDLE hJob = NULL;
    HANDLE hOut = INVALID_HANDLE_VALUE;
    HANDLE hErr = INVALID_HANDLE_VALUE;

    AcquireSRWLockExclusive(&g_table_lock);
    X0xWinSlot *s = lookup_slot_locked(handle);
    if (s == NULL) {
        ReleaseSRWLockExclusive(&g_table_lock);
        return X0X_WIN_ERR_HANDLE_INVALID;
    }
    hProc = s->hProcess;
    hJob = s->hJob;
    hOut = s->hStdoutRead;
    hErr = s->hStderrRead;
    s->hProcess = NULL;
    s->hJob = NULL;
    s->hStdoutRead = INVALID_HANDLE_VALUE;
    s->hStderrRead = INVALID_HANDLE_VALUE;
    s->in_use = false;
    s->pid = 0u;
    s->exited = false;
    s->exit_code = 0u;
    ReleaseSRWLockExclusive(&g_table_lock);

    if (hOut != INVALID_HANDLE_VALUE && hOut != NULL) {
        CloseHandle(hOut);
    }
    if (hErr != INVALID_HANDLE_VALUE && hErr != NULL) {
        CloseHandle(hErr);
    }
    if (hJob != NULL) {
        /* Triggers JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE if anything somehow lingered */
        CloseHandle(hJob);
    }
    if (hProc != NULL) {
        CloseHandle(hProc);
    }
    return 0;
}

int32_t x0x_win_sandbox_delete_profile(
    const uint8_t *profile_ptr, size_t profile_len)
{
    WCHAR profile_w[X0X_MAX_PROFILE_CHARS + 2u];
    if (!utf8_to_wide_buf(profile_ptr, profile_len, profile_w, sizeof(profile_w) / sizeof(profile_w[0]), NULL) ||
        !validate_profile_name_w(profile_w)) {
        return X0X_WIN_ERR_INVALID_ARG;
    }
    HRESULT hr = DeleteAppContainerProfile(profile_w);
    if (SUCCEEDED(hr) ||
        hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
        hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) {
        return 0;
    }
    return X0X_WIN_ERR_PROFILE_FAILED;
}
