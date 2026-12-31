/* Plain C11 runtime-probed Windows WebView2 host shim (`packages/x0x_wasm_host`).
 *
 * Design invariants (WASM-IN-APP-SPEC D1-D5, D9; Slice 11e):
 * - Strict ISO C11 (`#define COBJMACROS` with vendored `c/vendor/WebView2.h`).
 * - ZERO link-time dependency on WebView2 (`WebView2LoaderStatic.lib` / `.lib`),
 *   ZERO hand-written COM vtables for WebView2 interfaces (uses `WebView2.h`
 *   `ICoreWebView2*Vtbl` structs and `COBJMACROS` macros exclusively), ZERO
 *   undocumented internal WebView2 DLL exports, and ZERO inline assembly.
 * - Runtime loader locates `WebView2Loader.dll` STRICTLY alongside the current
 *   executable (`GetModuleFileNameW(NULL, ...)` -> replace basename with
 *   `WebView2Loader.dll`) and loads it with
 *   `LoadLibraryExW(path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)`.
 *   Never falls back to PATH, CWD, or environment variables.
 * - Isolated per-`ant_id` persistent storage via `<LOCALAPPDATA>\x0x-app-store\wasm-webview2\<uuid>`
 *   using the deterministic RFC 4122 v5-style UUID from `x0x_wasm_host_derive_store_uuid`.
 *   Refuses `FILE_ATTRIBUTE_REPARSE_POINT` on all parent directories, target directory,
 *   and every descendant during `reset_store`.
 * - Navigation, subframe navigation, popup, download, and media permission policies
 *   delegate directly to the shared C11 checkers in `wasm_host_policy.c`.
 * - Hardened `ICoreWebView2Settings`: DevTools off, status bar off, web messages off,
 *   default script dialogs off, host objects off, built-in error pages off, zero JS bridge.
 * - Document-start `AddScriptToExecuteOnDocumentCreated` defence-in-depth script locks
 *   down `navigator.mediaDevices.getDisplayMedia` in main frame and subframes before
 *   navigating to the validated origin.
 * - Kill-on-close Win32 Job Object (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) ensures zero
 *   orphan `msedgewebview2.exe` child processes on exit or crash.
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
#ifndef COBJMACROS
#define COBJMACROS
#endif

#include "wasm_host_abi.h"

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <tlhelp32.h>

#ifndef DEFINE_ENUM_FLAG_OPERATORS
#define DEFINE_ENUM_FLAG_OPERATORS(ENUMTYPE)
#endif

#include "WebView2.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Portable Windows 10 SDK constant fallbacks */
#ifndef LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR
#define LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR 0x00000100u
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
#ifndef PROCESS_QUERY_LIMITED_INFORMATION
#define PROCESS_QUERY_LIMITED_INFORMATION 0x1000u
#endif

#define X0X_MAX_PLAIN_DIR_CHARS 247u
#define X0X_MAX_PATH_WCHARS     2048u
#define X0X_MAX_RESET_DEPTH     48u
#define X0X_MIN_WEBVIEW2_MAJOR  134u

#define WM_X0X_STOP             (WM_APP + 1)
#define TIMER_DEADLINE          1u
#define TIMER_SELFTEST          2u
#define TIMER_NAV_RETRY         3u
#define INITIAL_NAV_MAX_RETRIES 2

/* Process-lifetime kill-on-close Win32 Job Object. Intentionally never closed
 * before process exit so `CloseHandle` does not prematurely self-terminate
 * `wasm-host.exe`; the Windows kernel closes it automatically on normal return
 * from `main()` (after stdout/stderr flush) or immediately on crash/kill. */
static HANDLE g_process_job = NULL;

static bool ensure_process_job_object(DWORD *out_winerr)
{
    if (out_winerr != NULL) {
        *out_winerr = ERROR_SUCCESS;
    }
    if (g_process_job != NULL) {
        return true;
    }
    HANDLE hJob = CreateJobObjectW(NULL, NULL);
    if (hJob == NULL) {
        DWORD err = GetLastError();
        if (out_winerr != NULL) {
            *out_winerr = err;
        }
        return false;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli;
    memset(&jeli, 0, sizeof(jeli));
    jeli.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(hJob, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli))
        || !AssignProcessToJobObject(hJob, GetCurrentProcess())) {
        DWORD err = GetLastError();
        CloseHandle(hJob);
        if (out_winerr != NULL) {
            *out_winerr = err;
        }
        return false;
    }
    g_process_job = hJob;
    return true;
}

/* Local GUID definitions (zero -luuid linker dependency) */
static const GUID X0X_IID_IUnknown = {
    0x00000000u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};

static const GUID X0X_FOLDERID_LocalAppData = {
    0xF1B32785u, 0x6FBAu, 0x4FCFu,
    { 0x9Du, 0x55u, 0x7Bu, 0x8Eu, 0x7Fu, 0x15u, 0x70u, 0x91u }
};

/* Verified against c/vendor/WebView2.h */
static const GUID X0X_IID_ICoreWebView2ExecuteScriptCompletedHandler = {
    0x49511172u, 0xCC67u, 0x4BCAu,
    { 0x99u, 0x23u, 0x13u, 0x71u, 0x12u, 0xF4u, 0xC4u, 0xCCu }
};

static const GUID X0X_IID_ICoreWebView2_3 = {
    0xA0D6DF20u, 0x3B92u, 0x416Du,
    { 0xAAu, 0x0Cu, 0x43u, 0x7Au, 0x9Cu, 0x72u, 0x78u, 0x57u }
};

static const GUID X0X_IID_ICoreWebView2TrySuspendCompletedHandler = {
    0x00F206A7u, 0x9D17u, 0x4605u,
    { 0x91u, 0xF6u, 0x4Eu, 0x8Eu, 0x4Du, 0xE1u, 0x92u, 0xE3u }
};

static bool guid_eq(const GUID *a, const GUID *b)
{
    return a != NULL && b != NULL && memcmp(a, b, sizeof(GUID)) == 0;
}

/* Dynamic loader function pointer types (matching STDAPI in WebView2.h) */
typedef HRESULT (STDAPICALLTYPE *PFN_GetAvailableCoreWebView2BrowserVersionString)(
    PCWSTR browserExecutableFolder,
    LPWSTR *versionInfo);

typedef HRESULT (STDAPICALLTYPE *PFN_CreateCoreWebView2EnvironmentWithOptions)(
    PCWSTR browserExecutableFolder,
    PCWSTR userDataFolder,
    ICoreWebView2EnvironmentOptions *environmentOptions,
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *environmentCreatedHandler);

typedef struct {
    HMODULE dll;
    PFN_GetAvailableCoreWebView2BrowserVersionString get_version;
    PFN_CreateCoreWebView2EnvironmentWithOptions create_env;
} X0xWebView2Loader;

/* ========================================================================= */
/* String, buffer, and UTF-8 / UTF-16 helpers                                */
/* ========================================================================= */

static void write_buf(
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

static void sanitize_token(const char *in, char *out, size_t out_cap)
{
    if (out_cap == 0u) {
        return;
    }
    if (in == NULL || in[0] == '\0') {
        snprintf(out, out_cap, "none");
        return;
    }
    size_t j = 0u;
    for (size_t i = 0u; in[i] != '\0' && j + 1u < out_cap; ++i) {
        unsigned char c = (unsigned char)in[i];
        if (c >= 0x21u && c <= 0x7Eu && c != '\t' && c != '\r' && c != '\n') {
            out[j++] = (char)c;
        } else if (c == ' ') {
            out[j++] = '_';
        }
    }
    if (j == 0u) {
        snprintf(out, out_cap, "none");
        return;
    }
    out[j] = '\0';
}

static int eq_str_ci(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32u);
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32u);
        if (ca != cb) {
            return 0;
        }
    }
    return *a == '\0' && *b == '\0';
}

static bool utf8_to_wide_buf(const char *src, WCHAR *dst, size_t dst_cap)
{
    if (src == NULL || dst == NULL || dst_cap == 0u) {
        return false;
    }
    size_t slen = strlen(src);
    if (slen == 0u) {
        dst[0] = L'\0';
        return true;
    }
    if (slen > (size_t)INT_MAX) {
        return false;
    }
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, (int)slen, NULL, 0);
    if (needed <= 0 || (size_t)needed >= dst_cap) {
        return false;
    }
    int got = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, (int)slen, dst, (int)(dst_cap - 1u));
    if (got != needed) {
        return false;
    }
    dst[got] = L'\0';
    return true;
}

static WCHAR *utf8_to_wide_alloc(const char *src)
{
    if (src == NULL) {
        return NULL;
    }
    size_t slen = strlen(src);
    if (slen == 0u) {
        WCHAR *empty = (WCHAR *)calloc(1u, sizeof(WCHAR));
        return empty;
    }
    if (slen > (size_t)INT_MAX) {
        return NULL;
    }
    int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, (int)slen, NULL, 0);
    if (needed <= 0) {
        return NULL;
    }
    WCHAR *buf = (WCHAR *)calloc((size_t)needed + 1u, sizeof(WCHAR));
    if (buf == NULL) {
        return NULL;
    }
    int got = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, src, (int)slen, buf, needed);
    if (got != needed) {
        free(buf);
        return NULL;
    }
    buf[got] = L'\0';
    return buf;
}

static bool wide_to_utf8_buf(const WCHAR *src, char *dst, size_t dst_cap)
{
    if (dst == NULL || dst_cap == 0u) {
        return false;
    }
    dst[0] = '\0';
    if (src == NULL) {
        return false;
    }
    size_t wlen = wcslen(src);
    if (wlen == 0u) {
        return true;
    }
    if (wlen > (size_t)INT_MAX) {
        return false;
    }
    int needed = WideCharToMultiByte(CP_UTF8, 0, src, (int)wlen, NULL, 0, NULL, NULL);
    if (needed <= 0 || (size_t)needed >= dst_cap) {
        return false;
    }
    int got = WideCharToMultiByte(CP_UTF8, 0, src, (int)wlen, dst, (int)(dst_cap - 1u), NULL, NULL);
    if (got != needed) {
        dst[0] = '\0';
        return false;
    }
    dst[got] = '\0';
    return true;
}

static int hex_nibble_w(WCHAR c)
{
    if (c >= L'0' && c <= L'9') return (int)(c - L'0');
    if (c >= L'a' && c <= L'f') return 10 + (int)(c - L'a');
    if (c >= L'A' && c <= L'F') return 10 + (int)(c - L'A');
    return -1;
}

/* Unescapes a JSON string returned by `ICoreWebView2::ExecuteScript` into UTF-8.
 * Returns false if `json_w` is NULL, `"null"`, or not a JSON string literal. */
static bool json_unquote_wide_to_utf8(LPCWSTR json_w, char *out, size_t out_cap)
{
    if (out == NULL || out_cap == 0u) {
        return false;
    }
    out[0] = '\0';
    if (json_w == NULL) {
        return false;
    }
    size_t len = wcslen(json_w);
    if (len < 2u || json_w[0] != L'"' || json_w[len - 1u] != L'"') {
        return false;
    }

    WCHAR *tmp = (WCHAR *)malloc((len + 1u) * sizeof(WCHAR));
    if (tmp == NULL) {
        return false;
    }
    size_t j = 0u;
    size_t i = 1u;
    size_t end = len - 1u;
    while (i < end) {
        WCHAR c = json_w[i++];
        if (c == L'\\' && i < end) {
            WCHAR esc = json_w[i++];
            switch (esc) {
                case L'"':  tmp[j++] = L'"'; break;
                case L'\\': tmp[j++] = L'\\'; break;
                case L'/':  tmp[j++] = L'/'; break;
                case L'b':  tmp[j++] = L'\b'; break;
                case L'f':  tmp[j++] = L'\f'; break;
                case L'n':  tmp[j++] = L'\n'; break;
                case L'r':  tmp[j++] = L'\r'; break;
                case L't':  tmp[j++] = L'\t'; break;
                case L'u':
                    if (i + 4u <= end) {
                        int d0 = hex_nibble_w(json_w[i]);
                        int d1 = hex_nibble_w(json_w[i + 1u]);
                        int d2 = hex_nibble_w(json_w[i + 2u]);
                        int d3 = hex_nibble_w(json_w[i + 3u]);
                        if (d0 >= 0 && d1 >= 0 && d2 >= 0 && d3 >= 0) {
                            tmp[j++] = (WCHAR)((d0 << 12) | (d1 << 8) | (d2 << 4) | d3);
                            i += 4u;
                        } else {
                            free(tmp);
                            return false;
                        }
                    } else {
                        free(tmp);
                        return false;
                    }
                    break;
                default:
                    tmp[j++] = esc;
                    break;
            }
        } else {
            tmp[j++] = c;
        }
    }
    tmp[j] = L'\0';
    bool ok = wide_to_utf8_buf(tmp, out, out_cap);
    free(tmp);
    return ok;
}

static void split_tab_field(const char *s, int field_idx, char *out, size_t out_cap)
{
    if (out_cap == 0u) {
        return;
    }
    out[0] = '\0';
    if (s == NULL) {
        return;
    }
    int cur = 0;
    const char *p = s;
    while (*p != '\0' && cur < field_idx) {
        if (*p == '\t') {
            cur++;
        }
        p++;
    }
    if (cur != field_idx) {
        return;
    }
    size_t j = 0u;
    while (*p != '\0' && *p != '\t' && j + 1u < out_cap) {
        out[j++] = *p++;
    }
    out[j] = '\0';
}

/* ========================================================================= */
/* Runtime WebView2Loader.dll resolution (strictly <exe_dir>)                */
/* ========================================================================= */

static bool get_exe_dir_loader_path_w(WCHAR *out_path, size_t out_cap)
{
    if (out_path == NULL || out_cap < 32u) {
        return false;
    }
    WCHAR exe_path[X0X_MAX_PATH_WCHARS];
    DWORD n = GetModuleFileNameW(NULL, exe_path, (DWORD)(sizeof(exe_path) / sizeof(exe_path[0])));
    if (n == 0u || n >= (DWORD)(sizeof(exe_path) / sizeof(exe_path[0]))) {
        return false;
    }
    exe_path[n] = L'\0';

    size_t slash_idx = (size_t)-1;
    for (size_t i = 0u; i < (size_t)n; ++i) {
        if (exe_path[i] == L'\\' || exe_path[i] == L'/') {
            slash_idx = i;
        }
    }
    if (slash_idx == (size_t)-1) {
        return false;
    }

    static const WCHAR kDllName[] = L"WebView2Loader.dll";
    size_t dll_len = (sizeof(kDllName) / sizeof(kDllName[0])) - 1u;
    size_t prefix_len = slash_idx + 1u;
    if (prefix_len + dll_len + 1u > out_cap) {
        return false;
    }
    memcpy(out_path, exe_path, prefix_len * sizeof(WCHAR));
    memcpy(out_path + prefix_len, kDllName, (dll_len + 1u) * sizeof(WCHAR));
    return true;
}

static void unload_webview2_loader(X0xWebView2Loader *loader)
{
    if (loader != NULL && loader->dll != NULL) {
        FreeLibrary(loader->dll);
        loader->dll = NULL;
    }
    if (loader != NULL) {
        loader->get_version = NULL;
        loader->create_env = NULL;
    }
}

static bool load_webview2_loader(X0xWebView2Loader *loader, char *err_buf, size_t err_cap)
{
    memset(loader, 0, sizeof(*loader));
    WCHAR loader_path[X0X_MAX_PATH_WCHARS];
    if (!get_exe_dir_loader_path_w(loader_path, sizeof(loader_path) / sizeof(loader_path[0]))) {
        snprintf(err_buf, err_cap, "unsupported: failed to resolve executable directory for WebView2Loader.dll");
        return false;
    }

    HMODULE hMod = LoadLibraryExW(
        loader_path,
        NULL,
        LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (hMod == NULL) {
        DWORD e = GetLastError();
        snprintf(
            err_buf, err_cap,
            "unsupported: WebView2Loader.dll not found or unreadable beside executable (winerr=%lu)",
            (unsigned long)e);
        return false;
    }

    FARPROC p_ver = GetProcAddress(hMod, "GetAvailableCoreWebView2BrowserVersionString");
    if (p_ver == NULL) {
        DWORD e = GetLastError();
        FreeLibrary(hMod);
        snprintf(
            err_buf, err_cap,
            "unsupported: WebView2Loader.dll missing GetAvailableCoreWebView2BrowserVersionString (winerr=%lu)",
            (unsigned long)e);
        return false;
    }

    FARPROC p_env = GetProcAddress(hMod, "CreateCoreWebView2EnvironmentWithOptions");
    if (p_env == NULL) {
        DWORD e = GetLastError();
        FreeLibrary(hMod);
        snprintf(
            err_buf, err_cap,
            "unsupported: WebView2Loader.dll missing CreateCoreWebView2EnvironmentWithOptions (winerr=%lu)",
            (unsigned long)e);
        return false;
    }

    loader->dll = hMod;
    memcpy(&loader->get_version, &p_ver, sizeof(loader->get_version));
    memcpy(&loader->create_env, &p_env, sizeof(loader->create_env));
    return true;
}

static bool parse_u32_digits(const char **pp, uint32_t *out)
{
    const char *p = *pp;
    if (p == NULL || *p < '0' || *p > '9') {
        return false;
    }
    uint64_t acc = 0ull;
    while (*p >= '0' && *p <= '9') {
        acc = acc * 10ull + (uint64_t)(*p - '0');
        if (acc > 0xFFFFFFFFull) {
            return false;
        }
        p++;
    }
    *pp = p;
    *out = (uint32_t)acc;
    return true;
}

static bool parse_webview2_version(
    const char *ver,
    uint32_t *out_maj,
    uint32_t *out_min,
    uint32_t *out_pat)
{
    *out_maj = 0u;
    *out_min = 0u;
    *out_pat = 0u;
    if (ver == NULL || ver[0] == '\0') {
        return false;
    }
    const char *p = ver;
    uint32_t maj = 0u;
    uint32_t min = 0u;
    uint32_t pat = 0u;
    if (!parse_u32_digits(&p, &maj) || *p != '.') {
        return false;
    }
    p++;
    if (!parse_u32_digits(&p, &min) || *p != '.') {
        return false;
    }
    p++;
    if (!parse_u32_digits(&p, &pat)) {
        return false;
    }
    if (*p == '.') {
        uint32_t build = 0u;
        p++;
        if (!parse_u32_digits(&p, &build)) {
            return false;
        }
    }
    if (*p == ' ') {
        p++;
        if (!((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))) {
            return false;
        }
        while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) {
            p++;
        }
    }
    if (*p != '\0') {
        return false;
    }
    *out_maj = maj;
    *out_min = min;
    *out_pat = pat;
    return true;
}

static bool query_webview2_version(
    const X0xWebView2Loader *loader,
    uint32_t *out_maj,
    uint32_t *out_min,
    uint32_t *out_pat,
    char *diag_buf,
    size_t diag_cap)
{
    if (out_maj != NULL) *out_maj = 0u;
    if (out_min != NULL) *out_min = 0u;
    if (out_pat != NULL) *out_pat = 0u;

    LPWSTR ver_w = NULL;
    HRESULT hr = loader->get_version(NULL, &ver_w);
    if (FAILED(hr) || ver_w == NULL || ver_w[0] == L'\0') {
        if (ver_w != NULL) {
            CoTaskMemFree(ver_w);
        }
        snprintf(
            diag_buf, diag_cap,
            "unsupported: WebView2 runtime not installed or unavailable (hr=0x%08lX)",
            (unsigned long)hr);
        return false;
    }

    char ver_utf8[128];
    bool conv_ok = wide_to_utf8_buf(ver_w, ver_utf8, sizeof(ver_utf8));
    CoTaskMemFree(ver_w);
    if (!conv_ok || ver_utf8[0] == '\0') {
        snprintf(diag_buf, diag_cap, "unsupported: failed to decode WebView2 version string");
        return false;
    }

    uint32_t maj = 0u, min = 0u, pat = 0u;
    if (!parse_webview2_version(ver_utf8, &maj, &min, &pat) || maj == 0u) {
        snprintf(diag_buf, diag_cap, "unsupported: unparseable WebView2 runtime version '%s'", ver_utf8);
        return false;
    }

    if (out_maj != NULL) *out_maj = maj;
    if (out_min != NULL) *out_min = min;
    if (out_pat != NULL) *out_pat = pat;

    if (maj < X0X_MIN_WEBVIEW2_MAJOR) {
        snprintf(
            diag_buf, diag_cap,
            "unsupported: WebView2 runtime %s is below minimum required major version %u",
            ver_utf8, (unsigned)X0X_MIN_WEBVIEW2_MAJOR);
        return false;
    }

    snprintf(diag_buf, diag_cap, "supported: WebView2 runtime %s ready", ver_utf8);
    return true;
}

/* ========================================================================= */
/* Public ABI: Runtime probe & support check                                 */
/* ========================================================================= */

int32_t x0x_wasm_host_probe(
    uint32_t *out_major_ptr, size_t out_major_len,
    uint32_t *out_minor_ptr, size_t out_minor_len,
    uint32_t *out_patch_ptr, size_t out_patch_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    if (out_major_ptr != NULL && out_major_len >= 1u) out_major_ptr[0] = 0u;
    if (out_minor_ptr != NULL && out_minor_len >= 1u) out_minor_ptr[0] = 0u;
    if (out_patch_ptr != NULL && out_patch_len >= 1u) out_patch_ptr[0] = 0u;

    char msg[320];
    X0xWebView2Loader loader;
    if (!load_webview2_loader(&loader, msg, sizeof(msg))) {
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_PROBE_UNSUPPORTED;
    }

    uint32_t maj = 0u, min = 0u, pat = 0u;
    bool ok = query_webview2_version(&loader, &maj, &min, &pat, msg, sizeof(msg));
    unload_webview2_loader(&loader);

    if (out_major_ptr != NULL && out_major_len >= 1u) out_major_ptr[0] = maj;
    if (out_minor_ptr != NULL && out_minor_len >= 1u) out_minor_ptr[0] = min;
    if (out_patch_ptr != NULL && out_patch_len >= 1u) out_patch_ptr[0] = pat;

    write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return ok ? X0X_WASM_PROBE_SUPPORTED : X0X_WASM_PROBE_UNSUPPORTED;
}

uint32_t x0x_wasm_host_is_supported(void)
{
    return (x0x_wasm_host_probe(NULL, 0, NULL, 0, NULL, 0, NULL, 0, NULL, 0) == X0X_WASM_PROBE_SUPPORTED)
        ? 1u
        : 0u;
}

/* ========================================================================= */
/* Isolated per-ant_id userDataFolder helpers (reparse-point safe)           */
/* ========================================================================= */

static bool is_ascii_alpha_w(WCHAR c)
{
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z');
}

static bool validate_base_dir_w(WCHAR *path)
{
    if (path == NULL) {
        return false;
    }
    size_t len = wcslen(path);
    for (size_t i = 0u; i < len; ++i) {
        if (path[i] == L'/') {
            path[i] = L'\\';
        }
    }
    while (len > 3u && path[len - 1u] == L'\\') {
        path[--len] = L'\0';
    }
    if (len < 3u || len > 512u) {
        return false;
    }
    if (!is_ascii_alpha_w(path[0]) || path[1] != L':' || path[2] != L'\\') {
        return false;
    }
    for (size_t i = 0u; i < len; ++i) {
        WCHAR c = path[i];
        if ((uint32_t)c < 0x20u || (uint32_t)c == 0x7Fu || c == L'?' || c == L'*' || c == L'"'
            || c == L'<' || c == L'>' || c == L'|') {
            return false;
        }
        if (i >= 2u && c == L':') {
            return false;
        }
    }
    /* Reject empty segments (`\\`), `.`, and `..` components. */
    size_t start = 3u;
    for (size_t i = 3u; i <= len; ++i) {
        if (i == len || path[i] == L'\\') {
            size_t seg_len = i - start;
            if (len > 3u) {
                if (seg_len == 0u) {
                    return false;
                }
                if ((seg_len == 1u && path[start] == L'.')
                    || (seg_len == 2u && path[start] == L'.' && path[start + 1u] == L'.')) {
                    return false;
                }
            }
            start = i + 1u;
        }
    }
    return true;
}

static const WCHAR *select_win_api_path_w(
    const WCHAR *dos_path,
    WCHAR *ext_buf,
    size_t ext_cap)
{
    if (dos_path == NULL) {
        return NULL;
    }
    size_t len = wcslen(dos_path);
    if (len < 3u || len >= X0X_MAX_PATH_WCHARS) {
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

static bool join_path_w(const WCHAR *base, const WCHAR *child, WCHAR *out, size_t out_cap)
{
    size_t blen = wcslen(base);
    size_t clen = wcslen(child);
    bool base_ends_sep = (blen > 0u && base[blen - 1u] == L'\\');
    size_t sep_len = base_ends_sep ? 0u : 1u;
    if (blen + sep_len + clen + 1u > out_cap || blen + sep_len + clen >= X0X_MAX_PATH_WCHARS) {
        return false;
    }
    memcpy(out, base, blen * sizeof(WCHAR));
    if (!base_ends_sep) {
        out[blen] = L'\\';
    }
    memcpy(out + blen + sep_len, child, (clen + 1u) * sizeof(WCHAR));
    return true;
}

/* Returns:
 *   0 = ok (check *out_exists, *out_is_dir)
 *  -1 = I/O error
 *  -2 = reparse point detected (refused!) */
static int check_path_no_reparse_w(const WCHAR *dos_path, bool *out_exists, bool *out_is_dir)
{
    *out_exists = false;
    *out_is_dir = false;
    WCHAR ext_buf[X0X_MAX_PATH_WCHARS + 8u];
    const WCHAR *api_path = select_win_api_path_w(dos_path, ext_buf, sizeof(ext_buf) / sizeof(ext_buf[0]));
    if (api_path == NULL) {
        return -1;
    }
    HANDLE h = CreateFileW(
        api_path,
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        NULL);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) {
            return 0;
        }
        return -1;
    }
    BY_HANDLE_FILE_INFORMATION bhfi;
    BOOL ok = GetFileInformationByHandle(h, &bhfi);
    DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    CloseHandle(h);
    if (!ok) {
        SetLastError(err);
        return -1;
    }
    if ((bhfi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
        SetLastError(ERROR_ACCESS_DENIED);
        return -2;
    }
    *out_exists = true;
    *out_is_dir = (bhfi.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
    return 0;
}

static bool normalize_store_dir_w(const WCHAR *in_path, WCHAR *out_path, size_t out_cap)
{
    if (in_path == NULL || in_path[0] == L'\0' || out_path == NULL || out_cap < 4u) {
        return false;
    }
    const WCHAR *src = in_path;
    if (wcsncmp(src, L"\\\\?\\", 4u) == 0 && src[4] != L'\0') {
        src += 4;
    }

    WCHAR full_buf[X0X_MAX_PATH_WCHARS];
    DWORD full_len = GetFullPathNameW(
        src, (DWORD)(sizeof(full_buf) / sizeof(full_buf[0])), full_buf, NULL);
    if (full_len == 0u || full_len >= (DWORD)(sizeof(full_buf) / sizeof(full_buf[0]))) {
        return false;
    }
    full_buf[full_len] = L'\0';

    const WCHAR *resolved = full_buf;
    WCHAR long_buf[X0X_MAX_PATH_WCHARS];
    DWORD long_len = GetLongPathNameW(
        full_buf, long_buf, (DWORD)(sizeof(long_buf) / sizeof(long_buf[0])));
    if (long_len > 0u && long_len < (DWORD)(sizeof(long_buf) / sizeof(long_buf[0]))) {
        long_buf[long_len] = L'\0';
        resolved = long_buf;
    }

    if (wcsncmp(resolved, L"\\\\?\\", 4u) == 0 && resolved[4] != L'\0') {
        resolved += 4;
    }

    size_t len = wcslen(resolved);
    if (len == 0u || len >= out_cap) {
        return false;
    }
    memcpy(out_path, resolved, (len + 1u) * sizeof(WCHAR));
    for (size_t i = 0u; i < len; ++i) {
        if (out_path[i] == L'/') {
            out_path[i] = L'\\';
        }
    }
    while (len > 3u && out_path[len - 1u] == L'\\') {
        out_path[--len] = L'\0';
    }
    return len >= 3u;
}

static bool resolve_local_appdata_base_w(WCHAR *out_base, size_t out_cap)
{
    if (out_base == NULL || out_cap < 16u) {
        return false;
    }
    DWORD got = GetEnvironmentVariableW(L"LOCALAPPDATA", out_base, (DWORD)out_cap);
    if (got > 0u && got < (DWORD)out_cap) {
        out_base[got] = L'\0';
        return validate_base_dir_w(out_base);
    }

    PWSTR known = NULL;
    HRESULT hr = SHGetKnownFolderPath(&X0X_FOLDERID_LocalAppData, 0u, NULL, &known);
    if (FAILED(hr) || known == NULL) {
        if (known != NULL) {
            CoTaskMemFree(known);
        }
        return false;
    }
    size_t klen = wcslen(known);
    bool ok = false;
    if (klen > 0u && klen < out_cap) {
        memcpy(out_base, known, (klen + 1u) * sizeof(WCHAR));
        ok = validate_base_dir_w(out_base);
    }
    CoTaskMemFree(known);
    return ok;
}

typedef struct {
    WCHAR base[600];
    WCHAR dir_app[700];     /* <base>\x0x-app-store */
    WCHAR dir_wv2[760];     /* <base>\x0x-app-store\wasm-webview2 */
    WCHAR dir_store[840];   /* <base>\x0x-app-store\wasm-webview2\<uuid> */
} X0xStorePaths;

static bool build_store_paths(const char *uuid_str, X0xStorePaths *paths)
{
    memset(paths, 0, sizeof(*paths));
    if (!resolve_local_appdata_base_w(paths->base, sizeof(paths->base) / sizeof(paths->base[0]))) {
        return false;
    }
    WCHAR uuid_w[48];
    if (!utf8_to_wide_buf(uuid_str, uuid_w, sizeof(uuid_w) / sizeof(uuid_w[0]))) {
        return false;
    }
    if (!join_path_w(paths->base, L"x0x-app-store", paths->dir_app, sizeof(paths->dir_app) / sizeof(paths->dir_app[0]))
        || !join_path_w(paths->dir_app, L"wasm-webview2", paths->dir_wv2, sizeof(paths->dir_wv2) / sizeof(paths->dir_wv2[0]))
        || !join_path_w(paths->dir_wv2, uuid_w, paths->dir_store, sizeof(paths->dir_store) / sizeof(paths->dir_store[0]))) {
        return false;
    }
    return true;
}

static bool ensure_dir_no_reparse_w(const WCHAR *dir_path, char *err_buf, size_t err_cap)
{
    bool exists = false, is_dir = false;
    int rc = check_path_no_reparse_w(dir_path, &exists, &is_dir);
    if (rc == -2) {
        snprintf(err_buf, err_cap, "refusing symlink or reparse point on WebView2 userDataFolder path");
        return false;
    }
    if (rc != 0) {
        snprintf(err_buf, err_cap, "failed to inspect WebView2 userDataFolder directory");
        return false;
    }
    if (exists) {
        if (!is_dir) {
            snprintf(err_buf, err_cap, "WebView2 userDataFolder component exists as a non-directory");
            return false;
        }
        return true;
    }

    WCHAR ext_buf[X0X_MAX_PATH_WCHARS + 8u];
    const WCHAR *api_path = select_win_api_path_w(dir_path, ext_buf, sizeof(ext_buf) / sizeof(ext_buf[0]));
    if (api_path == NULL) {
        snprintf(err_buf, err_cap, "WebView2 userDataFolder path exceeds limit");
        return false;
    }
    if (!CreateDirectoryW(api_path, NULL)) {
        DWORD e = GetLastError();
        if (e != ERROR_ALREADY_EXISTS) {
            snprintf(err_buf, err_cap, "CreateDirectoryW failed for WebView2 userDataFolder (winerr=%lu)", (unsigned long)e);
            return false;
        }
    }

    rc = check_path_no_reparse_w(dir_path, &exists, &is_dir);
    if (rc == -2 || rc != 0 || !exists || !is_dir) {
        snprintf(err_buf, err_cap, "WebView2 userDataFolder failed post-create reparse/directory check");
        return false;
    }
    return true;
}

static bool ensure_store_dirs(const X0xStorePaths *paths, char *err_buf, size_t err_cap)
{
    return ensure_dir_no_reparse_w(paths->dir_app, err_buf, err_cap)
        && ensure_dir_no_reparse_w(paths->dir_wv2, err_buf, err_cap)
        && ensure_dir_no_reparse_w(paths->dir_store, err_buf, err_cap);
}

/* Recursively deletes `dir_path` while refusing ANY reparse point on any child
 * file or directory so it can never follow a junction/symlink outside the store. */
static int delete_tree_no_reparse_w(const WCHAR *dir_path, uint32_t depth, DWORD *out_winerr)
{
    if (depth > X0X_MAX_RESET_DEPTH) {
        if (out_winerr != NULL) *out_winerr = ERROR_ACCESS_DENIED;
        return -1;
    }

    bool exists = false, is_dir = false;
    int chk = check_path_no_reparse_w(dir_path, &exists, &is_dir);
    if (chk == -2) {
        if (out_winerr != NULL) *out_winerr = ERROR_ACCESS_DENIED;
        return -2;
    }
    if (chk != 0) {
        if (out_winerr != NULL) *out_winerr = GetLastError();
        return -1;
    }
    if (!exists) {
        return 0;
    }
    if (!is_dir) {
        if (out_winerr != NULL) *out_winerr = ERROR_ACCESS_DENIED;
        return -1;
    }

    WCHAR *pattern = (WCHAR *)malloc((X0X_MAX_PATH_WCHARS + 4u) * sizeof(WCHAR));
    WCHAR *ext_buf = (WCHAR *)malloc((X0X_MAX_PATH_WCHARS + 12u) * sizeof(WCHAR));
    WCHAR *child = (WCHAR *)malloc((X0X_MAX_PATH_WCHARS + 4u) * sizeof(WCHAR));
    if (pattern == NULL || ext_buf == NULL || child == NULL) {
        free(pattern);
        free(ext_buf);
        free(child);
        return -1;
    }

    int result = 0;
    if (!join_path_w(dir_path, L"*", pattern, X0X_MAX_PATH_WCHARS + 4u)) {
        result = -1;
    } else {
        const WCHAR *api_pattern = select_win_api_path_w(pattern, ext_buf, X0X_MAX_PATH_WCHARS + 12u);
        if (api_pattern == NULL) {
            result = -1;
        } else {
            WIN32_FIND_DATAW fd;
            HANDLE hFind = FindFirstFileW(api_pattern, &fd);
            if (hFind == INVALID_HANDLE_VALUE) {
                DWORD e = GetLastError();
                if (e != ERROR_FILE_NOT_FOUND) {
                    if (out_winerr != NULL) *out_winerr = e;
                    result = -1;
                }
            } else {
                do {
                    if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
                        continue;
                    }
                    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
                        result = -2;
                        break;
                    }
                    if (!join_path_w(dir_path, fd.cFileName, child, X0X_MAX_PATH_WCHARS + 4u)) {
                        result = -1;
                        break;
                    }
                    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
                        result = delete_tree_no_reparse_w(child, depth + 1u, out_winerr);
                        if (result != 0) {
                            break;
                        }
                    } else {
                        bool c_exists = false, c_is_dir = false;
                        int c_chk = check_path_no_reparse_w(child, &c_exists, &c_is_dir);
                        if (c_chk == -2) {
                            if (out_winerr != NULL) *out_winerr = ERROR_ACCESS_DENIED;
                            result = -2;
                            break;
                        }
                        if (c_chk != 0 || c_is_dir) {
                            if (out_winerr != NULL) {
                                *out_winerr = c_is_dir ? ERROR_ACCESS_DENIED : GetLastError();
                            }
                            result = -1;
                            break;
                        }
                        if (c_exists) {
                            const WCHAR *api_child = select_win_api_path_w(child, ext_buf, X0X_MAX_PATH_WCHARS + 12u);
                            if (api_child == NULL) {
                                result = -1;
                                break;
                            }
                            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) != 0u) {
                                (void)SetFileAttributesW(api_child, FILE_ATTRIBUTE_NORMAL);
                            }
                            if (!DeleteFileW(api_child)) {
                                DWORD e = GetLastError();
                                if (e != ERROR_FILE_NOT_FOUND) {
                                    if (out_winerr != NULL) *out_winerr = e;
                                    result = -1;
                                    break;
                                }
                            }
                        }
                    }
                } while (FindNextFileW(hFind, &fd));

                if (result == 0) {
                    DWORD e = GetLastError();
                    if (e != ERROR_NO_MORE_FILES) {
                        if (out_winerr != NULL) *out_winerr = e;
                        result = -1;
                    }
                }
                FindClose(hFind);
            }
        }
    }

    if (result == 0) {
        const WCHAR *api_dir = select_win_api_path_w(dir_path, ext_buf, X0X_MAX_PATH_WCHARS + 12u);
        if (api_dir == NULL) {
            result = -1;
        } else {
            DWORD attrs = GetFileAttributesW(api_dir);
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_READONLY) != 0u) {
                (void)SetFileAttributesW(api_dir, attrs & ~(DWORD)FILE_ATTRIBUTE_READONLY);
            }
            if (!RemoveDirectoryW(api_dir)) {
                DWORD e = GetLastError();
                if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) {
                    if (out_winerr != NULL) *out_winerr = e;
                    result = -1;
                }
            }
        }
    }

    free(pattern);
    free(ext_buf);
    free(child);
    return result;
}

/* ========================================================================= */
/* Public ABI: Remove isolated per-ant_id WebView2 userDataFolder            */
/* ========================================================================= */

int32_t x0x_wasm_host_reset_store(
    const uint8_t *ant_id_ptr, size_t ant_id_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    if (diag_written_ptr != NULL && diag_written_len >= 1u) {
        diag_written_ptr[0] = 0u;
    }

    uint8_t uuid_bytes[16];
    uint8_t uuid_str_buf[40];
    uint64_t uuid_str_len = 0u;
    if (x0x_wasm_host_derive_store_uuid(
            ant_id_ptr, ant_id_len,
            uuid_bytes, sizeof(uuid_bytes),
            uuid_str_buf, sizeof(uuid_str_buf),
            &uuid_str_len, 1u) != X0X_WASM_OK || uuid_str_len != 36u) {
        write_buf("ant_id must be exactly 64 lowercase hex characters", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }
    uuid_str_buf[36] = '\0';

    X0xStorePaths paths;
    if (!build_store_paths((const char *)uuid_str_buf, &paths)) {
        write_buf("failed to resolve LOCALAPPDATA path for WebView2 userDataFolder", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }

    char msg[320];
    bool exists = false, is_dir = false;
    int chk = check_path_no_reparse_w(paths.dir_app, &exists, &is_dir);
    if (chk == -2) {
        write_buf("refusing symlink or reparse point on x0x-app-store directory", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    if (chk != 0) {
        write_buf("failed to inspect x0x-app-store directory", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    if (!exists) {
        snprintf(msg, sizeof(msg), "WebView2 userDataFolder %s already absent", (const char *)uuid_str_buf);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_OK;
    }
    if (!is_dir) {
        write_buf("x0x-app-store path is not a directory", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }

    chk = check_path_no_reparse_w(paths.dir_wv2, &exists, &is_dir);
    if (chk == -2) {
        write_buf("refusing symlink or reparse point on wasm-webview2 directory", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    if (chk != 0) {
        write_buf("failed to inspect wasm-webview2 directory", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    if (!exists) {
        snprintf(msg, sizeof(msg), "WebView2 userDataFolder %s already absent", (const char *)uuid_str_buf);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_OK;
    }
    if (!is_dir) {
        write_buf("wasm-webview2 path is not a directory", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }

    chk = check_path_no_reparse_w(paths.dir_store, &exists, &is_dir);
    if (chk == -2) {
        write_buf("refusing symlink or reparse point on WebView2 userDataFolder target", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    if (chk != 0) {
        write_buf("failed to inspect WebView2 userDataFolder target", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    if (!exists) {
        snprintf(msg, sizeof(msg), "WebView2 userDataFolder %s already absent", (const char *)uuid_str_buf);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_OK;
    }
    if (!is_dir) {
        write_buf("WebView2 userDataFolder target is not a directory", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }

    DWORD winerr = ERROR_SUCCESS;
    int drc = 0;
    for (int attempt = 0; attempt < 12; ++attempt) {
        winerr = ERROR_SUCCESS;
        drc = delete_tree_no_reparse_w(paths.dir_store, 0u, &winerr);
        if (drc == 0 || drc == -2) {
            break;
        }
        if (winerr != ERROR_SHARING_VIOLATION
            && winerr != ERROR_LOCK_VIOLATION
            && winerr != ERROR_ACCESS_DENIED
            && winerr != ERROR_DIR_NOT_EMPTY) {
            break;
        }
        Sleep(150u);
    }
    if (drc == -2) {
        snprintf(
            msg, sizeof(msg),
            "refusing symlink or reparse point inside WebView2 userDataFolder %s",
            (const char *)uuid_str_buf);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    if (drc != 0) {
        snprintf(
            msg, sizeof(msg),
            "failed to remove WebView2 userDataFolder %s (winerr=%lu)",
            (const char *)uuid_str_buf, (unsigned long)winerr);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }

    snprintf(msg, sizeof(msg), "cleared WebView2 userDataFolder %s", (const char *)uuid_str_buf);
    write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return X0X_WASM_OK;
}

/* ========================================================================= */
/* URI origin parser for PermissionRequested -> wasm_host_policy.c           */
/* ========================================================================= */

static bool parse_origin_for_policy(
    const char *uri,
    char *proto, size_t proto_cap,
    char *host, size_t host_cap,
    int64_t *out_port)
{
    if (uri == NULL || proto == NULL || host == NULL || out_port == NULL) {
        return false;
    }
    proto[0] = '\0';
    host[0] = '\0';
    *out_port = -1;

    const char *sep = strstr(uri, "://");
    if (sep == NULL || sep == uri) {
        return false;
    }
    size_t plen = (size_t)(sep - uri);
    if (plen >= proto_cap) {
        return false;
    }
    for (size_t i = 0u; i < plen; ++i) {
        unsigned char c = (unsigned char)uri[i];
        if (c <= 0x20u || c >= 0x7Fu) {
            return false;
        }
        proto[i] = (char)c;
    }
    proto[plen] = '\0';

    const char *auth_start = sep + 3;
    const char *auth_end = auth_start;
    while (*auth_end != '\0' && *auth_end != '/' && *auth_end != '?' && *auth_end != '#') {
        unsigned char c = (unsigned char)*auth_end;
        if (c <= 0x20u || c >= 0x7Fu || c == '@' || c == '\\') {
            return false;
        }
        auth_end++;
    }
    if (auth_end == auth_start) {
        return false;
    }

    const char *colon = NULL;
    for (const char *p = auth_start; p < auth_end; ++p) {
        if (*p == ':') {
            if (colon != NULL) {
                return false;
            }
            colon = p;
        }
    }

    size_t hlen = (colon != NULL) ? (size_t)(colon - auth_start) : (size_t)(auth_end - auth_start);
    if (hlen == 0u || hlen >= host_cap) {
        return false;
    }
    memcpy(host, auth_start, hlen);
    host[hlen] = '\0';

    if (colon != NULL) {
        const char *port_s = colon + 1;
        size_t port_len = (size_t)(auth_end - port_s);
        if (port_len == 0u || port_len > 5u || port_s[0] == '0') {
            return false;
        }
        uint32_t acc = 0u;
        for (size_t i = 0u; i < port_len; ++i) {
            if (port_s[i] < '0' || port_s[i] > '9') {
                return false;
            }
            acc = acc * 10u + (uint32_t)(port_s[i] - '0');
        }
        if (acc == 0u || acc > 65535u) {
            return false;
        }
        *out_port = (int64_t)acc;
    } else if (eq_str_ci(proto, "http")) {
        *out_port = 80;
    } else if (eq_str_ci(proto, "https")) {
        *out_port = 443;
    } else {
        return false;
    }
    return true;
}

/* ========================================================================= */
/* Host session state, refcounted slot, and self-test state machine          */
/* ========================================================================= */

typedef enum {
    ST_IDLE = 0,
    ST_WAIT_LOAD,
    ST_POLL_WASM,
    ST_STORAGE,
    ST_MEDIA_START,
    ST_MEDIA_POLL,
    ST_POPUP_AND_EXT_NAV,
    ST_WAIT_EXT_NAV,
    ST_VERIFY_FINAL_HOST,
    ST_DONE
} X0xSelfTestStage;

typedef struct X0xHostContext X0xHostContext;

typedef struct {
    LONG ref_count;
    X0xHostContext *ctx;
} X0xHostSlot;

static X0xHostSlot *slot_create(X0xHostContext *ctx)
{
    X0xHostSlot *s = (X0xHostSlot *)calloc(1u, sizeof(X0xHostSlot));
    if (s != NULL) {
        s->ref_count = 1;
        s->ctx = ctx;
    }
    return s;
}

static void slot_retain(X0xHostSlot *s)
{
    if (s != NULL) {
        InterlockedIncrement(&s->ref_count);
    }
}

static void slot_release(X0xHostSlot *s)
{
    if (s != NULL && InterlockedDecrement(&s->ref_count) == 0) {
        free(s);
    }
}

typedef struct {
    LONG ref_count;
    HANDLE event;
} X0xBrowserExitSignal;

static X0xBrowserExitSignal *browser_exit_signal_create(void)
{
    X0xBrowserExitSignal *sig = (X0xBrowserExitSignal *)calloc(1u, sizeof(X0xBrowserExitSignal));
    if (sig == NULL) {
        return NULL;
    }
    sig->event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (sig->event == NULL) {
        free(sig);
        return NULL;
    }
    sig->ref_count = 1;
    return sig;
}

static void browser_exit_signal_retain(X0xBrowserExitSignal *sig)
{
    if (sig != NULL) {
        InterlockedIncrement(&sig->ref_count);
    }
}

static void browser_exit_signal_release(X0xBrowserExitSignal *sig)
{
    if (sig != NULL && InterlockedDecrement(&sig->ref_count) == 0) {
        if (sig->event != NULL) {
            CloseHandle(sig->event);
            sig->event = NULL;
        }
        free(sig);
    }
}

typedef struct {
    LONG ref_count;
    LONG stopping;
    HWND hwnd;
} X0xStdinWatcherState;

struct X0xHostContext {
    char origin[128];
    WCHAR origin_w[128];
    WCHAR expected_store_dir[840];
    char label[64];
    char expected_host[80];
    uint16_t port;
    char ant_id[72];
    char uuid_str[40];
    uint32_t wv2_major;
    uint32_t wv2_minor;
    uint32_t wv2_patch;
    uint32_t flags;
    uint32_t timeout_ms;
    ULONGLONG start_tick;
    ULONGLONG media_poll_start_tick;
    int self_test;
    int allow_camera;
    int allow_microphone;
    int allow_about_blank;

    HWND hwnd;
    X0xStdinWatcherState *stdin_state;
    X0xHostSlot *slot;
    ICoreWebView2Environment *env;
    ICoreWebView2Environment5 *env5;
    ICoreWebView2Controller *controller;
    ICoreWebView2 *webview;
    ICoreWebView2_4 *webview4;
    ICoreWebView2_27 *webview27;
    UINT32 browser_pid;
    HANDLE browser_proc;
    X0xBrowserExitSignal *browser_exit_signal;

    EventRegistrationToken tok_browser_exited;
    EventRegistrationToken tok_nav_start;
    EventRegistrationToken tok_frame_nav_start;
    EventRegistrationToken tok_nav_complete;
    EventRegistrationToken tok_new_window;
    EventRegistrationToken tok_perm;
    EventRegistrationToken tok_proc_failed;
    EventRegistrationToken tok_download;
    EventRegistrationToken tok_screen_cap;
    bool has_tok_browser_exited;
    bool has_tok_nav_start;
    bool has_tok_frame_nav_start;
    bool has_tok_nav_complete;
    bool has_tok_new_window;
    bool has_tok_perm;
    bool has_tok_proc_failed;
    bool has_tok_download;
    bool has_tok_screen_cap;

    int stopping;
    int return_code;
    int timed_out;
    int renderer_crashed;
    int job_assigned;
    int store_id_match;
    int settings_bridge_disabled;
    int web_message_blocked_native;
    int load_finished;
    int initial_load_succeeded;
    int load_failed;
    char load_err[192];
    UINT64 target_nav_id;
    int has_target_nav_id;
    UINT64 about_blank_nav_id;
    int has_about_blank_nav_id;
    int initial_nav_retry_count;
    int nav_retry_pending;

    /* Policy counters */
    int ext_nav_blocked_count;
    int nav_denied_count;
    int download_blocked_count;
    int media_delegate_denied_count;
    int media_delegate_granted_count;
    int media_delegate_via_webview;
    int media_delegate_via_hook;
    int in_native_perm_hook;
    int perm_saves_in_profile_ok;
    int display_delegate_denied_count;
    int display_native_deny;
    int display_script_installed;
    int popup_delegate_denied_count;

    /* Self-test observations */
    X0xSelfTestStage stage;
    int poll_count;
    bool eval_in_flight;
    char observed_host[128];
    char observed_origin[128];
    char visibility_state[32];
    int secure_context;
    int cross_origin_isolated;
    int wasm_ready;
    int bridge_absent;
    char bridge_f_custom[16];
    char bridge_f_ho[16];
    char bridge_f_pm[32];
    HRESULT bridge_pm_hr;
    char status_text[128];
    int storage_rw;
    char storage_prev[96];
    int camera_denied;
    char camera_err[64];
    int display_denied;
    char display_err[64];
    int display_denied_iframe;
    char display_iframe_err[64];
    int popup_blocked;
    char final_host[128];

    char report[2048];
};

static void stop_host_loop(X0xHostContext *ctx)
{
    if (ctx == NULL || ctx->stopping) {
        return;
    }
    ctx->stopping = 1;
    if (ctx->stdin_state != NULL) {
        InterlockedExchange(&ctx->stdin_state->stopping, 1);
    }
    if (ctx->hwnd != NULL) {
        KillTimer(ctx->hwnd, TIMER_DEADLINE);
        KillTimer(ctx->hwnd, TIMER_SELFTEST);
        KillTimer(ctx->hwnd, TIMER_NAV_RETRY);
        ShowWindow(ctx->hwnd, SW_HIDE);
        (void)PostMessageW(ctx->hwnd, WM_NULL, 0u, 0);
    } else {
        (void)PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0u, 0);
    }
}

static DWORD remaining_ms_until(ULONGLONG deadline)
{
    ULONGLONG now = GetTickCount64();
    if (now >= deadline) {
        return 0u;
    }
    ULONGLONG diff = deadline - now;
    return (diff > (ULONGLONG)0xFFFFFFFFu) ? 0xFFFFFFFFu : (DWORD)diff;
}

static bool pump_sta_wait_handle(HANDLE wait_handle, DWORD max_ms)
{
    if (wait_handle == NULL) {
        return true;
    }
    if (WaitForSingleObject(wait_handle, 0u) == WAIT_OBJECT_0) {
        return true;
    }
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)max_ms;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, NULL, 0u, 0u, PM_REMOVE)) {
            if (m.message != WM_QUIT) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            if (WaitForSingleObject(wait_handle, 0u) == WAIT_OBJECT_0) {
                return true;
            }
            if (GetTickCount64() >= deadline) {
                return false;
            }
        }
        if (WaitForSingleObject(wait_handle, 0u) == WAIT_OBJECT_0) {
            return true;
        }
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            return false;
        }
        DWORD rem = (DWORD)(deadline - now);
        DWORD w = MsgWaitForMultipleObjects(1u, &wait_handle, FALSE, rem, QS_ALLINPUT);
        if (w == WAIT_OBJECT_0) {
            return true;
        }
        if (w == WAIT_TIMEOUT || w == WAIT_FAILED) {
            return false;
        }
    }
}

/* Forward declarations for self-test & synthetic permission probe */
static void finalize_self_test(X0xHostContext *ctx);
static void schedule_next_eval(X0xHostContext *ctx, UINT delay_ms);
static void run_current_stage_eval(X0xHostContext *ctx);
static void run_native_permission_probe(X0xHostContext *ctx);
static void run_perm_saves_in_profile_self_test(X0xHostContext *ctx);

static void fail_closed_veto(X0xHostContext *ctx, const char *veto_name, HRESULT hr)
{
    const char *name = (veto_name != NULL) ? veto_name : "unknown";
    fprintf(stderr, "WASM_HOST_VETO_FAILED veto=%s hr=0x%08lX\n", name, (unsigned long)hr);
    fflush(stderr);
    if (ctx == NULL) {
        return;
    }
    if (ctx->load_err[0] == '\0') {
        snprintf(
            ctx->load_err, sizeof(ctx->load_err),
            "veto_failed:%s:hr=0x%08lX",
            name, (unsigned long)hr);
    }
    ctx->load_failed = 1;
    if (ctx->self_test && ctx->stage != ST_DONE && !ctx->stopping) {
        finalize_self_test(ctx);
        ctx->return_code = X0X_WASM_ERR_INTERNAL;
    } else if (!ctx->stopping) {
        snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
        ctx->return_code = X0X_WASM_ERR_INTERNAL;
        stop_host_loop(ctx);
    }
}

static void finalize_self_test(X0xHostContext *ctx)
{
    if (ctx == NULL || ctx->stage == ST_DONE) {
        return;
    }
    ctx->stage = ST_DONE;

    run_perm_saves_in_profile_self_test(ctx);

    char expected_host_port[96];
    snprintf(expected_host_port, sizeof(expected_host_port), "%s.localhost:%u", ctx->label, (unsigned)ctx->port);

    int host_match = eq_str_ci(ctx->observed_host, expected_host_port);
    int final_host_match = eq_str_ci(ctx->final_host, expected_host_port);
    int ext_blocked = (ctx->ext_nav_blocked_count >= 1 && final_host_match) ? 1 : 0;
    int download_native_deny = ctx->has_tok_download ? 1 : 0;
    int cam_delegate_denied = (ctx->media_delegate_denied_count > 0
                               && ctx->media_delegate_granted_count == 0
                               && (ctx->media_delegate_via_webview || ctx->media_delegate_via_hook)) ? 1 : 0;
    const char *delegate_via = ctx->media_delegate_via_webview
        ? "webview2"
        : (ctx->media_delegate_via_hook ? "native_hook" : "none");
    int cam_ok = ctx->allow_camera ? 1 : ((ctx->camera_denied && cam_delegate_denied) ? 1 : 0);

    int all_ok = (!ctx->timed_out
                  && !ctx->load_failed
                  && !ctx->renderer_crashed
                  && ctx->job_assigned
                  && ctx->store_id_match
                  && ctx->load_finished
                  && host_match
                  && ctx->secure_context
                  && ctx->wasm_ready
                  && ctx->bridge_absent
                  && ctx->storage_rw
                  && ext_blocked
                  && ctx->popup_blocked
                  && download_native_deny
                  && cam_ok
                  && ctx->perm_saves_in_profile_ok != 0
                  && ctx->display_native_deny
                  && ctx->display_script_installed
                  && ctx->display_denied
                  && ctx->display_denied_iframe) ? 1 : 0;

    char clean_host[96];
    char clean_prev[96];
    char clean_cam_err[64];
    char clean_disp_err[64];
    char clean_disp_ifr_err[64];
    char clean_status[96];
    char clean_load_err[160];
    char clean_vis[32];
    sanitize_token(ctx->observed_host, clean_host, sizeof(clean_host));
    sanitize_token(ctx->storage_prev, clean_prev, sizeof(clean_prev));
    sanitize_token(ctx->camera_err, clean_cam_err, sizeof(clean_cam_err));
    sanitize_token(ctx->display_err, clean_disp_err, sizeof(clean_disp_err));
    sanitize_token(ctx->display_iframe_err, clean_disp_ifr_err, sizeof(clean_disp_ifr_err));
    sanitize_token(ctx->status_text, clean_status, sizeof(clean_status));
    sanitize_token(ctx->load_err, clean_load_err, sizeof(clean_load_err));
    sanitize_token(ctx->visibility_state, clean_vis, sizeof(clean_vis));

    snprintf(
        ctx->report, sizeof(ctx->report),
        "WASM_HOST_SELFTEST ok=%d probe=supported webview2=%u.%u.%u store_uuid=%s store_id_match=%d "
        "job_assigned=%d host=%s host_match=%d secure_context=%d cross_origin_isolated=%d wasm_ready=%d "
        "bridge_absent=%d storage_rw=%d storage_prev=%s ext_nav_blocked=%d popup_blocked=%d "
        "download_native_deny=%d download_blocked=%d camera_denied=%d camera_delegate_denied=%d "
        "camera_delegate_via=%s camera_err=%s perm_saves_in_profile_ok=%d "
        "display_native_deny=%d display_delegate_denied_count=%d display_denied=%d display_err=%s "
        "display_denied_iframe=%d display_iframe_err=%s "
        "vis=%s timed_out=%d load_failed=%d load_err=%s status=%s",
        all_ok,
        (unsigned)ctx->wv2_major, (unsigned)ctx->wv2_minor, (unsigned)ctx->wv2_patch,
        ctx->uuid_str,
        ctx->store_id_match,
        ctx->job_assigned,
        clean_host,
        host_match,
        ctx->secure_context,
        ctx->cross_origin_isolated,
        ctx->wasm_ready,
        ctx->bridge_absent,
        ctx->storage_rw,
        clean_prev,
        ext_blocked,
        ctx->popup_blocked,
        download_native_deny,
        ctx->download_blocked_count,
        ctx->camera_denied,
        cam_delegate_denied,
        delegate_via,
        clean_cam_err,
        ctx->perm_saves_in_profile_ok,
        ctx->display_native_deny,
        ctx->display_delegate_denied_count,
        ctx->display_denied,
        clean_disp_err,
        ctx->display_denied_iframe,
        clean_disp_ifr_err,
        clean_vis,
        ctx->timed_out,
        ctx->load_failed,
        clean_load_err,
        clean_status);

    if (ctx->timed_out) {
        ctx->return_code = X0X_WASM_ERR_TIMEOUT;
    } else if (ctx->load_failed) {
        ctx->return_code = X0X_WASM_ERR_LOAD_FAILED;
    } else if (ctx->renderer_crashed) {
        ctx->return_code = X0X_WASM_ERR_RENDERER_CRASHED;
    } else {
        ctx->return_code = all_ok ? X0X_WASM_OK : X0X_WASM_ERR_SELF_TEST_FAILED;
    }
    stop_host_loop(ctx);
}

/* ========================================================================= */
/* COM event & completion handlers (strict WebView2.h vtable structs)        */
/* ========================================================================= */

/* 1. ExecuteScriptCompletedHandler */
typedef struct {
    ICoreWebView2ExecuteScriptCompletedHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xExecScriptHandler;

static HRESULT STDMETHODCALLTYPE exec_script_qi(
    ICoreWebView2ExecuteScriptCompletedHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2ExecuteScriptCompletedHandler)) {
        *ppv = This;
        ICoreWebView2ExecuteScriptCompletedHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE exec_script_addref(ICoreWebView2ExecuteScriptCompletedHandler *This)
{
    X0xExecScriptHandler *self = (X0xExecScriptHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE exec_script_release(ICoreWebView2ExecuteScriptCompletedHandler *This)
{
    X0xExecScriptHandler *self = (X0xExecScriptHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE exec_script_invoke(
    ICoreWebView2ExecuteScriptCompletedHandler *This,
    HRESULT errorCode,
    LPCWSTR resultObjectAsJson)
{
    X0xExecScriptHandler *self = (X0xExecScriptHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (ctx == NULL || ctx->stopping || !ctx->self_test || ctx->stage == ST_DONE) {
        return S_OK;
    }
    ctx->eval_in_flight = false;

    if (FAILED(errorCode) && ctx->stage != ST_POPUP_AND_EXT_NAV) {
        if (ctx->stage == ST_POLL_WASM && ctx->poll_count < 40) {
            ctx->poll_count++;
            schedule_next_eval(ctx, 50u);
            return S_OK;
        }
        if (ctx->load_err[0] == '\0') {
            snprintf(ctx->load_err, sizeof(ctx->load_err), "js_s%d:hr=0x%08lX", (int)ctx->stage, (unsigned long)errorCode);
        }
        finalize_self_test(ctx);
        return S_OK;
    }

    char res_buf[512];
    bool has_str = json_unquote_wide_to_utf8(resultObjectAsJson, res_buf, sizeof(res_buf));
    const char *res_str = has_str ? res_buf : NULL;

    if (ctx->stage == ST_POLL_WASM) {
        if (res_str != NULL && strncmp(res_str, "READY\t", 6) == 0) {
            char f_sec[16], f_iso[16], f_wasm[16];
            split_tab_field(res_str, 1, ctx->observed_host, sizeof(ctx->observed_host));
            split_tab_field(res_str, 2, ctx->observed_origin, sizeof(ctx->observed_origin));
            split_tab_field(res_str, 3, f_sec, sizeof(f_sec));
            split_tab_field(res_str, 4, f_iso, sizeof(f_iso));
            split_tab_field(res_str, 5, f_wasm, sizeof(f_wasm));
            split_tab_field(res_str, 6, ctx->status_text, sizeof(ctx->status_text));
            split_tab_field(res_str, 7, ctx->visibility_state, sizeof(ctx->visibility_state));
            split_tab_field(res_str, 8, ctx->bridge_f_custom, sizeof(ctx->bridge_f_custom));
            split_tab_field(res_str, 9, ctx->bridge_f_ho, sizeof(ctx->bridge_f_ho));
            split_tab_field(res_str, 10, ctx->bridge_f_pm, sizeof(ctx->bridge_f_pm));
            ctx->secure_context = (f_sec[0] == '1') ? 1 : 0;
            ctx->cross_origin_isolated = (f_iso[0] == '1') ? 1 : 0;
            ctx->wasm_ready = (f_wasm[0] == '1') ? 1 : 0;

            ctx->bridge_pm_hr = (ctx->webview != NULL)
                ? ICoreWebView2_PostWebMessageAsString(ctx->webview, L"x0x-bridge-probe")
                : E_FAIL;

            ctx->stage = ST_STORAGE;
            ctx->poll_count = 0;
            schedule_next_eval(ctx, 25u);
            return S_OK;
        }
        ctx->poll_count++;
        if (ctx->poll_count < 80) {
            schedule_next_eval(ctx, 50u);
            return S_OK;
        }
        finalize_self_test(ctx);
        return S_OK;
    }

    if (ctx->stage == ST_STORAGE) {
        char f_msg_cnt[16];
        f_msg_cnt[0] = '\0';
        if (res_str != NULL && strncmp(res_str, "STORAGE\t", 8) == 0) {
            char f_rw[16];
            split_tab_field(res_str, 1, f_rw, sizeof(f_rw));
            split_tab_field(res_str, 2, ctx->storage_prev, sizeof(ctx->storage_prev));
            split_tab_field(res_str, 3, f_msg_cnt, sizeof(f_msg_cnt));
            ctx->storage_rw = (f_rw[0] == '1') ? 1 : 0;
        }

        int zero_msgs = (strcmp(f_msg_cnt, "0") == 0) ? 1 : 0;
        ctx->web_message_blocked_native = (FAILED(ctx->bridge_pm_hr)
                                           || (ctx->settings_bridge_disabled && zero_msgs)) ? 1 : 0;

        int js_custom_ok = (ctx->bridge_f_custom[0] == '1') ? 1 : 0;
        int js_ho_ok = (ctx->bridge_f_ho[0] == '1' && ctx->settings_bridge_disabled) ? 1 : 0;
        int js_pm_ok = (((strcmp(ctx->bridge_f_pm, "absent") == 0
                          || strcmp(ctx->bridge_f_pm, "threw") == 0)
                         && zero_msgs)
                        || (strcmp(ctx->bridge_f_pm, "noop") == 0
                            && ctx->settings_bridge_disabled
                            && ctx->web_message_blocked_native
                            && zero_msgs)) ? 1 : 0;
        ctx->bridge_absent = (js_custom_ok && js_ho_ok && js_pm_ok) ? 1 : 0;
        if (!ctx->bridge_absent) {
            fprintf(
                stderr,
                "WASM_HOST_BRIDGE_DIAG custom=%s ho=%s pm=%s settings=%d pm_hr=0x%08lX msg_cnt=%s\n",
                ctx->bridge_f_custom, ctx->bridge_f_ho, ctx->bridge_f_pm,
                ctx->settings_bridge_disabled, (unsigned long)ctx->bridge_pm_hr,
                f_msg_cnt[0] != '\0' ? f_msg_cnt : "missing");
            fflush(stderr);
        }

        ctx->stage = ST_MEDIA_START;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 10u);
        return S_OK;
    }

    if (ctx->stage == ST_MEDIA_START) {
        ctx->stage = ST_MEDIA_POLL;
        ctx->poll_count = 0;
        ctx->media_poll_start_tick = GetTickCount64();
        schedule_next_eval(ctx, 50u);
        return S_OK;
    }

    if (ctx->stage == ST_MEDIA_POLL) {
        ULONGLONG now = GetTickCount64();
        ULONGLONG media_elapsed_ms = now - ctx->media_poll_start_tick;
        int media_timed_out = (media_elapsed_ms >= 8000ull) ? 1 : 0;
        if (!media_timed_out && ctx->timeout_ms > 0u) {
            ULONGLONG total_elapsed = now - ctx->start_tick;
            if (total_elapsed + 1500ull >= (ULONGLONG)ctx->timeout_ms) {
                media_timed_out = 1;
            }
        }
        if (res_str != NULL && strncmp(res_str, "MEDIA\t", 6) == 0) {
            char f_done[16], f_cam_done[16], f_cam[16], f_disp_done[16], f_disp[16];
            char f_ifr_done[16], f_ifr[16];
            split_tab_field(res_str, 1, f_done, sizeof(f_done));
            split_tab_field(res_str, 2, f_cam_done, sizeof(f_cam_done));
            split_tab_field(res_str, 3, f_cam, sizeof(f_cam));
            split_tab_field(res_str, 4, ctx->camera_err, sizeof(ctx->camera_err));
            split_tab_field(res_str, 5, f_disp_done, sizeof(f_disp_done));
            split_tab_field(res_str, 6, f_disp, sizeof(f_disp));
            split_tab_field(res_str, 7, ctx->display_err, sizeof(ctx->display_err));
            split_tab_field(res_str, 8, f_ifr_done, sizeof(f_ifr_done));
            split_tab_field(res_str, 9, f_ifr, sizeof(f_ifr));
            split_tab_field(res_str, 10, ctx->display_iframe_err, sizeof(ctx->display_iframe_err));
            split_tab_field(res_str, 11, ctx->visibility_state, sizeof(ctx->visibility_state));
            ctx->camera_denied = (f_cam[0] == '1') ? 1 : 0;
            ctx->display_denied = (f_disp[0] == '1') ? 1 : 0;
            ctx->display_denied_iframe = (f_ifr[0] == '1') ? 1 : 0;
            if (f_done[0] == '1') {
                ctx->stage = ST_POPUP_AND_EXT_NAV;
                ctx->poll_count = 0;
                schedule_next_eval(ctx, 10u);
                return S_OK;
            }
            if (media_timed_out) {
                if (f_cam_done[0] != '1') {
                    if (eq_str_ci(ctx->visibility_state, "hidden")) {
                        ctx->camera_denied = 1;
                        snprintf(ctx->camera_err, sizeof(ctx->camera_err), "DeferredHidden");
                    } else {
                        ctx->camera_denied = 0;
                        snprintf(ctx->camera_err, sizeof(ctx->camera_err), "Timeout");
                    }
                }
                if (f_disp_done[0] != '1') {
                    ctx->display_denied = 0;
                    snprintf(ctx->display_err, sizeof(ctx->display_err), "Timeout");
                }
                if (f_ifr_done[0] != '1') {
                    ctx->display_denied_iframe = 0;
                    snprintf(ctx->display_iframe_err, sizeof(ctx->display_iframe_err), "Timeout");
                }
                ctx->stage = ST_POPUP_AND_EXT_NAV;
                ctx->poll_count = 0;
                schedule_next_eval(ctx, 10u);
                return S_OK;
            }
        }
        ctx->poll_count++;
        if (!media_timed_out) {
            UINT next_ms = (ctx->poll_count < 20) ? 50u : 100u;
            schedule_next_eval(ctx, next_ms);
            return S_OK;
        }
        ctx->stage = ST_POPUP_AND_EXT_NAV;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 10u);
        return S_OK;
    }

    if (ctx->stage == ST_POPUP_AND_EXT_NAV) {
        if (res_str != NULL && strncmp(res_str, "POPUP\t", 6) == 0) {
            char f_pop[16];
            split_tab_field(res_str, 1, f_pop, sizeof(f_pop));
            ctx->popup_blocked = (f_pop[0] == '1' || ctx->popup_delegate_denied_count > 0) ? 1 : 0;
        }
        ctx->stage = ST_WAIT_EXT_NAV;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 100u);
        return S_OK;
    }

    if (ctx->stage == ST_VERIFY_FINAL_HOST) {
        if (res_str != NULL) {
            snprintf(ctx->final_host, sizeof(ctx->final_host), "%.127s", res_str);
        }
        run_native_permission_probe(ctx);
        finalize_self_test(ctx);
        return S_OK;
    }

    return S_OK;
}

static CONST_VTBL ICoreWebView2ExecuteScriptCompletedHandlerVtbl g_exec_script_vtbl = {
    exec_script_qi,
    exec_script_addref,
    exec_script_release,
    exec_script_invoke
};

static void evaluate_js(X0xHostContext *ctx, const char *js)
{
    if (ctx == NULL || ctx->webview == NULL || ctx->stopping || ctx->eval_in_flight) {
        return;
    }
    WCHAR *js_w = utf8_to_wide_alloc(js);
    if (js_w == NULL) {
        finalize_self_test(ctx);
        return;
    }
    X0xExecScriptHandler *h = (X0xExecScriptHandler *)calloc(1u, sizeof(X0xExecScriptHandler));
    if (h == NULL) {
        free(js_w);
        finalize_self_test(ctx);
        return;
    }
    h->iface.lpVtbl = &g_exec_script_vtbl;
    h->ref_count = 1;
    h->slot = ctx->slot;
    slot_retain(ctx->slot);

    ctx->eval_in_flight = true;
    HRESULT hr = ICoreWebView2_ExecuteScript(ctx->webview, js_w, &h->iface);
    free(js_w);
    ICoreWebView2ExecuteScriptCompletedHandler_Release(&h->iface);
    if (FAILED(hr)) {
        ctx->eval_in_flight = false;
        if (ctx->load_err[0] == '\0') {
            snprintf(ctx->load_err, sizeof(ctx->load_err), "exec_hr=0x%08lX", (unsigned long)hr);
        }
        finalize_self_test(ctx);
    }
}

static void schedule_next_eval(X0xHostContext *ctx, UINT delay_ms)
{
    if (ctx == NULL || ctx->hwnd == NULL || ctx->stopping) {
        return;
    }
    SetTimer(ctx->hwnd, TIMER_SELFTEST, delay_ms > 0u ? delay_ms : 10u, NULL);
}

static void run_current_stage_eval(X0xHostContext *ctx)
{
    if (ctx == NULL || ctx->stopping || ctx->stage == ST_DONE || ctx->eval_in_flight) {
        return;
    }

    if (ctx->stage == ST_POLL_WASM) {
        evaluate_js(
            ctx,
            "(function(){"
            "if(typeof window.__x0xWasmToyReady==='undefined')return 'PENDING';"
            "var st=document.getElementById('status');"
            "var customOk=(typeof window.x0x==='undefined'"
            "&&typeof window.__x0x==='undefined'"
            "&&!(window.webkit&&window.webkit.messageHandlers))?'1':'0';"
            "var hoOk='1';"
            "var pmState='absent';"
            "window.__x0xBridgeMsgCount=0;"
            "try{"
            "var wv=window.chrome&&window.chrome.webview;"
            "if(wv){"
            "if(typeof wv.addEventListener==='function'){"
            "try{"
            "if(!window.__x0xBridgeListenerAdded){"
            "wv.addEventListener('message',function(){"
            "window.__x0xBridgeMsgCount=(window.__x0xBridgeMsgCount||0)+1;"
            "});"
            "window.__x0xBridgeListenerAdded=true;"
            "}"
            "}catch(_le){window.__x0xBridgeMsgCount='threw';}"
            "}"
            "try{"
            "var ho=wv.hostObjects;"
            "if(typeof ho!=='undefined'&&ho!==null){"
            "var b=['sync','async','options','cleanupSome'];"
            "var ks=Object.keys(ho);"
            "for(var i=0;i<ks.length;i++){if(b.indexOf(ks[i])<0){hoOk='0';break;}}"
            "if(hoOk==='1'&&typeof ho.sync!=='undefined'&&ho.sync!==null){"
            "var sk=Object.keys(ho.sync);"
            "for(var j=0;j<sk.length;j++){if(b.indexOf(sk[j])<0){hoOk='0';break;}}"
            "}"
            "}"
            "}catch(_he){hoOk='0';}"
            "if(typeof wv.postMessage==='function'){"
            "try{wv.postMessage('x0x-bridge-probe');pmState='noop';}catch(_pe){pmState='threw';}"
            "}"
            "}"
            "}catch(_e){hoOk='0';pmState='err';}"
            "return 'READY\\t'+location.host+'\\t'+location.origin+'\\t'"
            "+(window.isSecureContext?'1':'0')+'\\t'"
            "+(self.crossOriginIsolated?'1':'0')+'\\t'"
            "+(window.__x0xWasmToyReady?'1':'0')+'\\t'"
            "+(st?String(st.textContent||'').slice(0,96):'')+'\\t'"
            "+String(document.visibilityState||'unknown')+'\\t'"
            "+customOk+'\\t'+hoOk+'\\t'+pmState;"
            "})()");
        return;
    }

    if (ctx->stage == ST_STORAGE) {
        char js[768];
        snprintf(
            js, sizeof(js),
            "(function(){"
            "var mc=(window.__x0xBridgeMsgCount==='threw')?'threw':String(typeof window.__x0xBridgeMsgCount==='number'?window.__x0xBridgeMsgCount:-1);"
            "try{"
            "var prev=localStorage.getItem('__x0x_store_probe');"
            "if(prev===null)prev='none';"
            "var val='store:%s';"
            "localStorage.setItem('__x0x_store_probe',val);"
            "var got=localStorage.getItem('__x0x_store_probe');"
            "return 'STORAGE\\t'+(got===val?'1':'0')+'\\t'+prev+'\\t'+mc;"
            "}catch(e){"
            "return 'STORAGE\\t0\\tERR:'+String(e&&e.name?e.name:e)+'\\t'+mc;"
            "}"
            "})()",
            ctx->uuid_str);
        evaluate_js(ctx, js);
        return;
    }

    if (ctx->stage == ST_MEDIA_START) {
        evaluate_js(
            ctx,
            "(function(){"
            "window.__x0xMediaResult={camDone:false,camDenied:0,camErr:'pending',"
            "dispDone:false,dispDenied:0,dispErr:'pending',"
            "ifrDone:false,ifrDenied:0,ifrErr:'pending'};"
            "if(!navigator.mediaDevices||typeof navigator.mediaDevices.getUserMedia!=='function'){"
            "window.__x0xMediaResult.camDone=true;window.__x0xMediaResult.camDenied=1;window.__x0xMediaResult.camErr='Unavailable';"
            "}else{"
            "try{navigator.mediaDevices.getUserMedia({video:true}).then("
            "function(s){if(s&&s.getTracks)s.getTracks().forEach(function(t){t.stop();});"
            "window.__x0xMediaResult.camDone=true;window.__x0xMediaResult.camDenied=0;window.__x0xMediaResult.camErr='GRANTED';},"
            "function(e){window.__x0xMediaResult.camDone=true;window.__x0xMediaResult.camDenied=1;window.__x0xMediaResult.camErr=String(e&&e.name?e.name:e);});"
            "}catch(e){window.__x0xMediaResult.camDone=true;window.__x0xMediaResult.camDenied=1;window.__x0xMediaResult.camErr=String(e&&e.name?e.name:e);}"
            "}"
            "setTimeout(function(){"
            "if(!navigator.mediaDevices){"
            "if(window.isSecureContext===true){"
            "window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=1;window.__x0xMediaResult.dispErr='UnavailableHeadless';"
            "}else{"
            "window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=0;window.__x0xMediaResult.dispErr='InsecureContext';"
            "}"
            "}else if(typeof navigator.mediaDevices.getDisplayMedia!=='function'){"
            "window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=1;window.__x0xMediaResult.dispErr='Unavailable';"
            "}else{"
            "try{navigator.mediaDevices.getDisplayMedia({video:true}).then("
            "function(s){if(s&&s.getTracks)s.getTracks().forEach(function(t){t.stop();});"
            "window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=0;window.__x0xMediaResult.dispErr='GRANTED';},"
            "function(e){window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=1;window.__x0xMediaResult.dispErr=String(e&&e.name?e.name:e);});"
            "}catch(e){window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=1;window.__x0xMediaResult.dispErr=String(e&&e.name?e.name:e);}"
            "}"
            "try{"
            "var ifr=document.createElement('iframe');ifr.style.display='none';document.body.appendChild(ifr);"
            "var iw=ifr.contentWindow;"
            "var imd=iw&&iw.navigator&&iw.navigator.mediaDevices;"
            "if(!iw){"
            "window.__x0xMediaResult.ifrDone=true;window.__x0xMediaResult.ifrDenied=0;window.__x0xMediaResult.ifrErr='NoIframeWin';"
            "}else if(!imd){"
            "if(iw.isSecureContext===true){"
            "window.__x0xMediaResult.ifrDone=true;window.__x0xMediaResult.ifrDenied=1;window.__x0xMediaResult.ifrErr='UnavailableHeadless';"
            "}else{"
            "window.__x0xMediaResult.ifrDone=true;window.__x0xMediaResult.ifrDenied=0;window.__x0xMediaResult.ifrErr='InsecureContext';"
            "}"
            "}else if(typeof imd.getDisplayMedia!=='function'){"
            "window.__x0xMediaResult.ifrDone=true;window.__x0xMediaResult.ifrDenied=1;window.__x0xMediaResult.ifrErr='Unavailable';"
            "}else{"
            "imd.getDisplayMedia({video:true}).then("
            "function(s){if(s&&s.getTracks)s.getTracks().forEach(function(t){t.stop();});"
            "window.__x0xMediaResult.ifrDone=true;window.__x0xMediaResult.ifrDenied=0;window.__x0xMediaResult.ifrErr='GRANTED';},"
            "function(e){window.__x0xMediaResult.ifrDone=true;window.__x0xMediaResult.ifrDenied=1;window.__x0xMediaResult.ifrErr=String(e&&e.name?e.name:e);});"
            "}"
            "}catch(e){window.__x0xMediaResult.ifrDone=true;window.__x0xMediaResult.ifrDenied=1;window.__x0xMediaResult.ifrErr=String(e&&e.name?e.name:e);}"
            "},20);"
            "return 'STARTED';"
            "})()");
        return;
    }

    if (ctx->stage == ST_MEDIA_POLL) {
        evaluate_js(
            ctx,
            "(function(){"
            "var r=window.__x0xMediaResult;"
            "var vis=String(document.visibilityState||'unknown');"
            "if(!r)return 'MEDIA\\t0\\t0\\t0\\tmissing\\t0\\t0\\tmissing\\t0\\t0\\tmissing\\t'+vis;"
            "return 'MEDIA\\t'+((r.camDone&&r.dispDone&&r.ifrDone)?'1':'0')+'\\t'"
            "+(r.camDone?'1':'0')+'\\t'+r.camDenied+'\\t'+r.camErr+'\\t'"
            "+(r.dispDone?'1':'0')+'\\t'+r.dispDenied+'\\t'+r.dispErr+'\\t'"
            "+(r.ifrDone?'1':'0')+'\\t'+r.ifrDenied+'\\t'+r.ifrErr+'\\t'+vis;"
            "})()");
        return;
    }

    if (ctx->stage == ST_POPUP_AND_EXT_NAV) {
        evaluate_js(
            ctx,
            "(function(){"
            "var w=null;"
            "try{w=window.open('https://popup-probe.example.invalid/popup','_blank');}catch(e){}"
            "var blocked=(w===null||typeof w==='undefined'||w.closed===true)?'1':'0';"
            "setTimeout(function(){window.location.href='https://extnav-probe.example.invalid/blocked';},10);"
            "return 'POPUP\\t'+blocked;"
            "})()");
        return;
    }

    if (ctx->stage == ST_WAIT_EXT_NAV) {
        if (ctx->ext_nav_blocked_count >= 1 || ctx->poll_count >= 20) {
            ctx->stage = ST_VERIFY_FINAL_HOST;
            evaluate_js(ctx, "location.host");
            return;
        }
        ctx->poll_count++;
        schedule_next_eval(ctx, 50u);
        return;
    }
}

/* 2. NavigationStartingEventHandler (shared by main frame & subframe) */
typedef struct {
    ICoreWebView2NavigationStartingEventHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
    uint32_t is_main_frame;
} X0xNavStartingHandler;

static HRESULT STDMETHODCALLTYPE nav_start_qi(
    ICoreWebView2NavigationStartingEventHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2NavigationStartingEventHandler)) {
        *ppv = This;
        ICoreWebView2NavigationStartingEventHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE nav_start_addref(ICoreWebView2NavigationStartingEventHandler *This)
{
    X0xNavStartingHandler *self = (X0xNavStartingHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE nav_start_release(ICoreWebView2NavigationStartingEventHandler *This)
{
    X0xNavStartingHandler *self = (X0xNavStartingHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE nav_start_invoke(
    ICoreWebView2NavigationStartingEventHandler *This,
    ICoreWebView2 *sender,
    ICoreWebView2NavigationStartingEventArgs *args)
{
    (void)sender;
    X0xNavStartingHandler *self = (X0xNavStartingHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (args == NULL) {
        if (ctx != NULL) {
            fail_closed_veto(ctx, "NavigationStarting.null_args", E_POINTER);
        }
        return E_POINTER;
    }
    if (ctx == NULL) {
        HRESULT cancel_hr = ICoreWebView2NavigationStartingEventArgs_put_Cancel(args, TRUE);
        return FAILED(cancel_hr) ? cancel_hr : S_OK;
    }

    LPWSTR uri_w = NULL;
    HRESULT hr = ICoreWebView2NavigationStartingEventArgs_get_Uri(args, &uri_w);
    char uri_utf8[8192];
    bool ok_uri = SUCCEEDED(hr) && uri_w != NULL && wide_to_utf8_buf(uri_w, uri_utf8, sizeof(uri_utf8));
    if (uri_w != NULL) {
        CoTaskMemFree(uri_w);
    }

    int32_t verdict = X0X_WASM_NAV_DENY_INVALID;
    if (ok_uri) {
        verdict = x0x_wasm_host_check_navigation(
            (const uint8_t *)ctx->label, strlen(ctx->label),
            ctx->port,
            (const uint8_t *)uri_utf8, strlen(uri_utf8),
            self->is_main_frame,
            0u,
            0u,
            (uint32_t)ctx->allow_about_blank);
    }

    if (verdict != X0X_WASM_NAV_ALLOW) {
        HRESULT cancel_hr = ICoreWebView2NavigationStartingEventArgs_put_Cancel(args, TRUE);
        if (FAILED(cancel_hr)) {
            fail_closed_veto(ctx, "NavigationStarting.put_Cancel", cancel_hr);
            return cancel_hr;
        }
        ctx->nav_denied_count++;
        if (ok_uri && strncmp(uri_utf8, "https://extnav-probe.example.invalid/", 37) == 0) {
            ctx->ext_nav_blocked_count++;
            if (ctx->self_test && ctx->stage == ST_WAIT_EXT_NAV && !ctx->eval_in_flight) {
                schedule_next_eval(ctx, 10u);
            }
        }
    } else if (self->is_main_frame != 0u && ok_uri) {
        UINT64 nav_id = 0u;
        HRESULT hr_id = ICoreWebView2NavigationStartingEventArgs_get_NavigationId(args, &nav_id);
        if (SUCCEEDED(hr_id)) {
            if (x0x_wasm_host_check_navigation(
                    (const uint8_t *)ctx->label, strlen(ctx->label),
                    ctx->port,
                    (const uint8_t *)uri_utf8, strlen(uri_utf8),
                    1u,
                    0u,
                    0u,
                    0u) == X0X_WASM_NAV_ALLOW) {
                ctx->target_nav_id = nav_id;
                ctx->has_target_nav_id = 1;
            } else if (ctx->allow_about_blank != 0) {
                ctx->about_blank_nav_id = nav_id;
                ctx->has_about_blank_nav_id = 1;
            }
        }
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2NavigationStartingEventHandlerVtbl g_nav_start_vtbl = {
    nav_start_qi,
    nav_start_addref,
    nav_start_release,
    nav_start_invoke
};

/* 3. NavigationCompletedEventHandler */
typedef struct {
    ICoreWebView2NavigationCompletedEventHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xNavCompletedHandler;

static HRESULT STDMETHODCALLTYPE nav_comp_qi(
    ICoreWebView2NavigationCompletedEventHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2NavigationCompletedEventHandler)) {
        *ppv = This;
        ICoreWebView2NavigationCompletedEventHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE nav_comp_addref(ICoreWebView2NavigationCompletedEventHandler *This)
{
    X0xNavCompletedHandler *self = (X0xNavCompletedHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE nav_comp_release(ICoreWebView2NavigationCompletedEventHandler *This)
{
    X0xNavCompletedHandler *self = (X0xNavCompletedHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE nav_comp_invoke(
    ICoreWebView2NavigationCompletedEventHandler *This,
    ICoreWebView2 *sender,
    ICoreWebView2NavigationCompletedEventArgs *args)
{
    X0xNavCompletedHandler *self = (X0xNavCompletedHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (ctx == NULL || ctx->stopping || args == NULL) {
        return S_OK;
    }

    BOOL is_success = FALSE;
    COREWEBVIEW2_WEB_ERROR_STATUS err_status = COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN;
    HRESULT hr_ok = ICoreWebView2NavigationCompletedEventArgs_get_IsSuccess(args, &is_success);
    HRESULT hr_err = ICoreWebView2NavigationCompletedEventArgs_get_WebErrorStatus(args, &err_status);
    UINT64 comp_nav_id = 0u;
    HRESULT hr_id = ICoreWebView2NavigationCompletedEventArgs_get_NavigationId(args, &comp_nav_id);

    int http_status = 0;
    int have_http_status = 0;
    ICoreWebView2NavigationCompletedEventArgs2 *args2 = NULL;
    if (SUCCEEDED(ICoreWebView2NavigationCompletedEventArgs_QueryInterface(
            args, &IID_ICoreWebView2NavigationCompletedEventArgs2, (void **)&args2))
        && args2 != NULL) {
        int raw_http_status = 0;
        if (SUCCEEDED(ICoreWebView2NavigationCompletedEventArgs2_get_HttpStatusCode(args2, &raw_http_status))) {
            http_status = raw_http_status;
            have_http_status = 1;
        }
        ICoreWebView2NavigationCompletedEventArgs2_Release(args2);
    }

    if (FAILED(hr_ok) || !is_success) {
        /* During initial load, ignore:
         * 1. Any late/stale failure while a retry timer is pending (before Navigate is re-issued).
         * 2. Aborted initial about:blank navigation (matched by about_blank_nav_id, or an
         *    OPERATION_CANCELED before NavigationStarting(origin_w) ran with zero policy denials).
         * 3. Any non-target navigation whose NavigationId differs from target_nav_id. */
        if (!ctx->load_finished && !ctx->initial_load_succeeded) {
            if (ctx->nav_retry_pending) {
                return S_OK;
            }
            if (ctx->has_about_blank_nav_id
                && SUCCEEDED(hr_id)
                && comp_nav_id == ctx->about_blank_nav_id) {
                return S_OK;
            }
            if (!ctx->has_target_nav_id
                && ctx->nav_denied_count == 0
                && SUCCEEDED(hr_ok)
                && SUCCEEDED(hr_err)
                && err_status == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
                return S_OK;
            }
            if (ctx->has_target_nav_id
                && SUCCEEDED(hr_id)
                && comp_nav_id != ctx->target_nav_id) {
                return S_OK;
            }
        }

        if (ctx->self_test) {
            if (ctx->stage >= ST_POPUP_AND_EXT_NAV || ctx->load_finished) {
                return S_OK;
            }
        } else if (ctx->initial_load_succeeded
                   && SUCCEEDED(hr_ok)
                   && SUCCEEDED(hr_err)
                   && err_status == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED) {
            /* Normal mode: after initial load succeeds, ignore OPERATION_CANCELED raised
             * when our own NavigationStarting policy blocks an off-origin navigation. */
            return S_OK;
        }

        /* Strict bounded transient retry ONLY for COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN (0)
         * on initial load (never after policy veto, never for 400/403/404/421/5xx). */
        if (!ctx->load_finished
            && !ctx->initial_load_succeeded
            && (!ctx->self_test || ctx->stage == ST_WAIT_LOAD)
            && SUCCEEDED(hr_ok) && !is_success && SUCCEEDED(hr_err)
            && err_status == COREWEBVIEW2_WEB_ERROR_STATUS_UNKNOWN
            && have_http_status
            && (http_status == 0 || http_status == 408)
            && ctx->nav_denied_count == 0
            && ctx->display_script_installed == 1
            && !ctx->renderer_crashed
            && !ctx->stopping
            && !ctx->nav_retry_pending
            && ctx->webview != NULL
            && ctx->hwnd != NULL
            && ctx->initial_nav_retry_count < INITIAL_NAV_MAX_RETRIES) {
            UINT backoff_ms = (ctx->initial_nav_retry_count == 0) ? 150u : 350u;
            if (ctx->timeout_ms == 0u
                || ((GetTickCount64() - ctx->start_tick) + (ULONGLONG)backoff_ms + 1500ull
                    < (ULONGLONG)ctx->timeout_ms)) {
                ctx->initial_nav_retry_count++;
                ctx->nav_retry_pending = 1;
                ctx->has_target_nav_id = 0;
                ctx->target_nav_id = 0u;
                if (SetTimer(ctx->hwnd, TIMER_NAV_RETRY, backoff_ms, NULL) != 0) {
                    return S_OK;
                }
                ctx->nav_retry_pending = 0;
            }
        }

        ctx->load_failed = 1;
        if (FAILED(hr_ok) || FAILED(hr_err)) {
            snprintf(
                ctx->load_err, sizeof(ctx->load_err),
                "nav:com_err:ok=0x%08lx:err=0x%08lx",
                (unsigned long)hr_ok, (unsigned long)hr_err);
        } else if (http_status > 0) {
            snprintf(
                ctx->load_err, sizeof(ctx->load_err),
                "nav:web_error:%d:http=%d",
                (int)err_status, http_status);
        } else {
            snprintf(
                ctx->load_err, sizeof(ctx->load_err),
                "nav:web_error:%d",
                (int)err_status);
        }

        if (ctx->self_test) {
            finalize_self_test(ctx);
            return S_OK;
        }
        snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
        ctx->return_code = X0X_WASM_ERR_LOAD_FAILED;
        stop_host_loop(ctx);
        return S_OK;
    }

    LPWSTR src_w = NULL;
    char src_utf8[8192];
    bool ok_src = false;
    if (sender != NULL && SUCCEEDED(ICoreWebView2_get_Source(sender, &src_w)) && src_w != NULL) {
        ok_src = wide_to_utf8_buf(src_w, src_utf8, sizeof(src_utf8));
        CoTaskMemFree(src_w);
    }
    if (!ok_src
        || x0x_wasm_host_check_navigation(
               (const uint8_t *)ctx->label, strlen(ctx->label),
               ctx->port,
               (const uint8_t *)src_utf8, strlen(src_utf8),
               1u, 0u, 0u, 0u) != X0X_WASM_NAV_ALLOW) {
        return S_OK;
    }

    if (ctx->nav_retry_pending) {
        if (ctx->hwnd != NULL) {
            KillTimer(ctx->hwnd, TIMER_NAV_RETRY);
        }
        ctx->nav_retry_pending = 0;
    }
    ctx->load_finished = 1;
    ctx->allow_about_blank = 0;
    if (!ctx->self_test && !ctx->initial_load_succeeded) {
        ctx->initial_load_succeeded = 1;
        fprintf(stdout, "WASM_HOST_LOADED uuid=%s origin=%s\n", ctx->uuid_str, ctx->origin);
        fflush(stdout);
        if (ctx->browser_pid != 0u && ctx->browser_pid != (UINT32)GetCurrentProcessId()) {
            fprintf(stdout, "WASM_HOST_WEB_PID pid=%lu\n", (unsigned long)ctx->browser_pid);
            fflush(stdout);
        }
    }
    if (ctx->self_test && ctx->stage == ST_WAIT_LOAD) {
        ctx->stage = ST_POLL_WASM;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 20u);
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2NavigationCompletedEventHandlerVtbl g_nav_comp_vtbl = {
    nav_comp_qi,
    nav_comp_addref,
    nav_comp_release,
    nav_comp_invoke
};

/* 4. NewWindowRequestedEventHandler (always block all popups) */
typedef struct {
    ICoreWebView2NewWindowRequestedEventHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xNewWindowHandler;

static HRESULT STDMETHODCALLTYPE new_win_qi(
    ICoreWebView2NewWindowRequestedEventHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2NewWindowRequestedEventHandler)) {
        *ppv = This;
        ICoreWebView2NewWindowRequestedEventHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE new_win_addref(ICoreWebView2NewWindowRequestedEventHandler *This)
{
    X0xNewWindowHandler *self = (X0xNewWindowHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE new_win_release(ICoreWebView2NewWindowRequestedEventHandler *This)
{
    X0xNewWindowHandler *self = (X0xNewWindowHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE new_win_invoke(
    ICoreWebView2NewWindowRequestedEventHandler *This,
    ICoreWebView2 *sender,
    ICoreWebView2NewWindowRequestedEventArgs *args)
{
    (void)sender;
    X0xNewWindowHandler *self = (X0xNewWindowHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (args == NULL) {
        if (ctx != NULL) {
            fail_closed_veto(ctx, "NewWindowRequested.null_args", E_POINTER);
        }
        return E_POINTER;
    }
    HRESULT handled_hr = ICoreWebView2NewWindowRequestedEventArgs_put_Handled(args, TRUE);
    if (FAILED(handled_hr)) {
        if (ctx != NULL) {
            fail_closed_veto(ctx, "NewWindowRequested.put_Handled", handled_hr);
        }
        return handled_hr;
    }
    if (ctx != NULL) {
        ctx->popup_delegate_denied_count++;
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2NewWindowRequestedEventHandlerVtbl g_new_win_vtbl = {
    new_win_qi,
    new_win_addref,
    new_win_release,
    new_win_invoke
};

/* 5. PermissionRequestedEventHandler (deny-by-default; explicit camera/mic only) */
typedef struct {
    ICoreWebView2PermissionRequestedEventHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xPermissionHandler;

static HRESULT STDMETHODCALLTYPE perm_qi(
    ICoreWebView2PermissionRequestedEventHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2PermissionRequestedEventHandler)) {
        *ppv = This;
        ICoreWebView2PermissionRequestedEventHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE perm_addref(ICoreWebView2PermissionRequestedEventHandler *This)
{
    X0xPermissionHandler *self = (X0xPermissionHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE perm_release(ICoreWebView2PermissionRequestedEventHandler *This)
{
    X0xPermissionHandler *self = (X0xPermissionHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE perm_invoke(
    ICoreWebView2PermissionRequestedEventHandler *This,
    ICoreWebView2 *sender,
    ICoreWebView2PermissionRequestedEventArgs *args)
{
    (void)sender;
    X0xPermissionHandler *self = (X0xPermissionHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (args == NULL) {
        if (ctx != NULL) {
            fail_closed_veto(ctx, "PermissionRequested.null_args", E_POINTER);
        }
        return E_POINTER;
    }

    COREWEBVIEW2_PERMISSION_STATE state = COREWEBVIEW2_PERMISSION_STATE_DENY;
    COREWEBVIEW2_PERMISSION_KIND kind = COREWEBVIEW2_PERMISSION_KIND_UNKNOWN_PERMISSION;
    (void)ICoreWebView2PermissionRequestedEventArgs_get_PermissionKind(args, &kind);
    bool is_media_kind = (kind == COREWEBVIEW2_PERMISSION_KIND_CAMERA
                          || kind == COREWEBVIEW2_PERMISSION_KIND_MICROPHONE);

    if (ctx != NULL && is_media_kind) {
        LPWSTR uri_w = NULL;
        char uri_utf8[8192];
        bool ok_uri = SUCCEEDED(ICoreWebView2PermissionRequestedEventArgs_get_Uri(args, &uri_w))
                   && uri_w != NULL
                   && wide_to_utf8_buf(uri_w, uri_utf8, sizeof(uri_utf8));
        if (uri_w != NULL) {
            CoTaskMemFree(uri_w);
        }

        char proto[32];
        char host[256];
        int64_t orig_port = -1;
        uint32_t capture_type = (kind == COREWEBVIEW2_PERMISSION_KIND_CAMERA)
            ? X0X_WASM_MEDIA_CAMERA
            : X0X_WASM_MEDIA_MICROPHONE;

        int32_t verdict = X0X_WASM_PERM_DENY;
        if (ok_uri && parse_origin_for_policy(uri_utf8, proto, sizeof(proto), host, sizeof(host), &orig_port)) {
            verdict = x0x_wasm_host_check_media_permission(
                (const uint8_t *)ctx->label, strlen(ctx->label),
                ctx->port,
                (const uint8_t *)proto, strlen(proto),
                (const uint8_t *)host, strlen(host),
                orig_port,
                capture_type,
                (uint32_t)ctx->allow_camera,
                (uint32_t)ctx->allow_microphone);
        }

        if (verdict == X0X_WASM_PERM_GRANT) {
            state = COREWEBVIEW2_PERMISSION_STATE_ALLOW;
        }
    }

    /* Never persist permission decisions in the WebView2 profile; fail closed
     * from ALLOW to DENY if Args3 / put_SavesInProfile(FALSE) is unavailable. */
    ICoreWebView2PermissionRequestedEventArgs3 *args3 = NULL;
    HRESULT qi_hr = ICoreWebView2PermissionRequestedEventArgs_QueryInterface(
        args, &IID_ICoreWebView2PermissionRequestedEventArgs3, (void **)&args3);
    HRESULT sip_hr = E_NOINTERFACE;
    if (SUCCEEDED(qi_hr) && args3 != NULL) {
        sip_hr = ICoreWebView2PermissionRequestedEventArgs3_put_SavesInProfile(args3, FALSE);
        ICoreWebView2PermissionRequestedEventArgs3_Release(args3);
    }
    if (state == COREWEBVIEW2_PERMISSION_STATE_ALLOW
        && (FAILED(qi_hr) || args3 == NULL || FAILED(sip_hr))) {
        state = COREWEBVIEW2_PERMISSION_STATE_DENY;
    }

    HRESULT state_hr = ICoreWebView2PermissionRequestedEventArgs_put_State(args, state);
    if (FAILED(state_hr)) {
        if (ctx != NULL) {
            fail_closed_veto(ctx, "PermissionRequested.put_State", state_hr);
        }
        return state_hr;
    }

    if (ctx != NULL && is_media_kind) {
        if (state == COREWEBVIEW2_PERMISSION_STATE_ALLOW) {
            ctx->media_delegate_granted_count++;
        } else {
            ctx->media_delegate_denied_count++;
            if (!ctx->in_native_perm_hook) {
                ctx->media_delegate_via_webview = 1;
            }
        }
    }

    return S_OK;
}

static CONST_VTBL ICoreWebView2PermissionRequestedEventHandlerVtbl g_perm_vtbl = {
    perm_qi,
    perm_addref,
    perm_release,
    perm_invoke
};

/* Minimal synthetic `ICoreWebView2PermissionRequestedEventArgs` used ONLY during
 * `--self-test` when a headless Windows runner has no webcam hardware (so Chromium
 * rejects `getUserMedia` with `NotFoundError` before firing `PermissionRequested`).
 * Invokes our exact `perm_invoke` COM handler to verify `put_State(DENY)`. */
typedef struct {
    ICoreWebView2PermissionRequestedEventArgs iface;
    LONG ref_count;
    LPCWSTR uri_w;
    COREWEBVIEW2_PERMISSION_KIND kind;
    COREWEBVIEW2_PERMISSION_STATE state;
    bool state_set;
} X0xSyntheticPermArgs;

static HRESULT STDMETHODCALLTYPE synth_perm_qi(
    ICoreWebView2PermissionRequestedEventArgs *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2PermissionRequestedEventArgs)) {
        *ppv = This;
        ICoreWebView2PermissionRequestedEventArgs_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE synth_perm_addref(ICoreWebView2PermissionRequestedEventArgs *This)
{
    X0xSyntheticPermArgs *self = (X0xSyntheticPermArgs *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE synth_perm_release(ICoreWebView2PermissionRequestedEventArgs *This)
{
    X0xSyntheticPermArgs *self = (X0xSyntheticPermArgs *)This;
    return (ULONG)InterlockedDecrement(&self->ref_count);
}

static HRESULT STDMETHODCALLTYPE synth_perm_get_uri(
    ICoreWebView2PermissionRequestedEventArgs *This, LPWSTR *uri)
{
    X0xSyntheticPermArgs *self = (X0xSyntheticPermArgs *)This;
    if (uri == NULL) return E_POINTER;
    size_t n = wcslen(self->uri_w) + 1u;
    LPWSTR copy = (LPWSTR)CoTaskMemAlloc(n * sizeof(WCHAR));
    if (copy == NULL) return E_OUTOFMEMORY;
    memcpy(copy, self->uri_w, n * sizeof(WCHAR));
    *uri = copy;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm_get_kind(
    ICoreWebView2PermissionRequestedEventArgs *This, COREWEBVIEW2_PERMISSION_KIND *kind)
{
    X0xSyntheticPermArgs *self = (X0xSyntheticPermArgs *)This;
    if (kind == NULL) return E_POINTER;
    *kind = self->kind;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm_get_user_init(
    ICoreWebView2PermissionRequestedEventArgs *This, BOOL *isUserInitiated)
{
    (void)This;
    if (isUserInitiated == NULL) return E_POINTER;
    *isUserInitiated = FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm_get_state(
    ICoreWebView2PermissionRequestedEventArgs *This, COREWEBVIEW2_PERMISSION_STATE *state)
{
    X0xSyntheticPermArgs *self = (X0xSyntheticPermArgs *)This;
    if (state == NULL) return E_POINTER;
    *state = self->state;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm_put_state(
    ICoreWebView2PermissionRequestedEventArgs *This, COREWEBVIEW2_PERMISSION_STATE state)
{
    X0xSyntheticPermArgs *self = (X0xSyntheticPermArgs *)This;
    self->state = state;
    self->state_set = true;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm_get_deferral(
    ICoreWebView2PermissionRequestedEventArgs *This, ICoreWebView2Deferral **deferral)
{
    (void)This;
    if (deferral != NULL) *deferral = NULL;
    return E_NOTIMPL;
}

static CONST_VTBL ICoreWebView2PermissionRequestedEventArgsVtbl g_synth_perm_args_vtbl = {
    synth_perm_qi,
    synth_perm_addref,
    synth_perm_release,
    synth_perm_get_uri,
    synth_perm_get_kind,
    synth_perm_get_user_init,
    synth_perm_get_state,
    synth_perm_put_state,
    synth_perm_get_deferral
};

static void run_native_permission_probe(X0xHostContext *ctx)
{
    if (ctx == NULL || !ctx->self_test || ctx->allow_camera) {
        return;
    }
    if (ctx->media_delegate_denied_count > 0 && ctx->media_delegate_via_webview) {
        return;
    }
    if (ctx->timed_out || ctx->load_failed || ctx->renderer_crashed || !ctx->has_tok_perm) {
        return;
    }

    X0xPermissionHandler probe_handler;
    memset(&probe_handler, 0, sizeof(probe_handler));
    probe_handler.iface.lpVtbl = &g_perm_vtbl;
    probe_handler.ref_count = 1;
    probe_handler.slot = ctx->slot;

    X0xSyntheticPermArgs probe_args;
    memset(&probe_args, 0, sizeof(probe_args));
    probe_args.iface.lpVtbl = &g_synth_perm_args_vtbl;
    probe_args.ref_count = 1;
    probe_args.uri_w = ctx->origin_w;
    probe_args.kind = COREWEBVIEW2_PERMISSION_KIND_CAMERA;
    probe_args.state = COREWEBVIEW2_PERMISSION_STATE_DEFAULT;
    probe_args.state_set = false;

    ctx->in_native_perm_hook = 1;
    (void)perm_invoke(&probe_handler.iface, ctx->webview, &probe_args.iface);
    ctx->in_native_perm_hook = 0;

    if (probe_args.state_set
        && probe_args.state == COREWEBVIEW2_PERMISSION_STATE_DENY
        && ctx->media_delegate_denied_count > 0) {
        ctx->media_delegate_via_hook = 1;
    }
}

/* Synthetic `ICoreWebView2PermissionRequestedEventArgs` + `Args3` object used
 * exclusively by `run_perm_saves_in_profile_self_test` on a scratch context to
 * verify `put_SavesInProfile(FALSE)` and fail-closed override on headless CI. */
typedef struct {
    ICoreWebView2PermissionRequestedEventArgs iface;
    ICoreWebView2PermissionRequestedEventArgs3 iface3;
    LONG ref_count;
    LPCWSTR uri_w;
    COREWEBVIEW2_PERMISSION_KIND kind;
    COREWEBVIEW2_PERMISSION_STATE state;
    bool state_set;
    BOOL handled;
    BOOL saves_in_profile;
    int saves_in_profile_set;
    HRESULT put_saves_in_profile_hr;
} X0xSyntheticPermArgs3;

static X0xSyntheticPermArgs3 *synth_perm3_from_v3(ICoreWebView2PermissionRequestedEventArgs3 *This)
{
    return (X0xSyntheticPermArgs3 *)(void *)((char *)This - offsetof(X0xSyntheticPermArgs3, iface3));
}

static HRESULT synth_perm3_qi_common(X0xSyntheticPermArgs3 *self, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2PermissionRequestedEventArgs)) {
        *ppv = &self->iface;
        InterlockedIncrement(&self->ref_count);
        return S_OK;
    }
    if (guid_eq(riid, &IID_ICoreWebView2PermissionRequestedEventArgs3)) {
        *ppv = &self->iface3;
        InterlockedIncrement(&self->ref_count);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static HRESULT synth_perm3_get_uri_common(X0xSyntheticPermArgs3 *self, LPWSTR *uri)
{
    if (uri == NULL) return E_POINTER;
    size_t n = wcslen(self->uri_w) + 1u;
    LPWSTR copy = (LPWSTR)CoTaskMemAlloc(n * sizeof(WCHAR));
    if (copy == NULL) return E_OUTOFMEMORY;
    memcpy(copy, self->uri_w, n * sizeof(WCHAR));
    *uri = copy;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_base_qi(
    ICoreWebView2PermissionRequestedEventArgs *This, REFIID riid, void **ppv)
{
    return synth_perm3_qi_common((X0xSyntheticPermArgs3 *)This, riid, ppv);
}

static ULONG STDMETHODCALLTYPE synth_perm3_base_addref(
    ICoreWebView2PermissionRequestedEventArgs *This)
{
    X0xSyntheticPermArgs3 *self = (X0xSyntheticPermArgs3 *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE synth_perm3_base_release(
    ICoreWebView2PermissionRequestedEventArgs *This)
{
    X0xSyntheticPermArgs3 *self = (X0xSyntheticPermArgs3 *)This;
    return (ULONG)InterlockedDecrement(&self->ref_count);
}

static HRESULT STDMETHODCALLTYPE synth_perm3_base_get_uri(
    ICoreWebView2PermissionRequestedEventArgs *This, LPWSTR *uri)
{
    return synth_perm3_get_uri_common((X0xSyntheticPermArgs3 *)This, uri);
}

static HRESULT STDMETHODCALLTYPE synth_perm3_base_get_kind(
    ICoreWebView2PermissionRequestedEventArgs *This, COREWEBVIEW2_PERMISSION_KIND *kind)
{
    X0xSyntheticPermArgs3 *self = (X0xSyntheticPermArgs3 *)This;
    if (kind == NULL) return E_POINTER;
    *kind = self->kind;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_base_get_user_init(
    ICoreWebView2PermissionRequestedEventArgs *This, BOOL *isUserInitiated)
{
    (void)This;
    if (isUserInitiated == NULL) return E_POINTER;
    *isUserInitiated = FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_base_get_state(
    ICoreWebView2PermissionRequestedEventArgs *This, COREWEBVIEW2_PERMISSION_STATE *state)
{
    X0xSyntheticPermArgs3 *self = (X0xSyntheticPermArgs3 *)This;
    if (state == NULL) return E_POINTER;
    *state = self->state;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_base_put_state(
    ICoreWebView2PermissionRequestedEventArgs *This, COREWEBVIEW2_PERMISSION_STATE state)
{
    X0xSyntheticPermArgs3 *self = (X0xSyntheticPermArgs3 *)This;
    self->state = state;
    self->state_set = true;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_base_get_deferral(
    ICoreWebView2PermissionRequestedEventArgs *This, ICoreWebView2Deferral **deferral)
{
    (void)This;
    if (deferral != NULL) *deferral = NULL;
    return E_NOTIMPL;
}

static CONST_VTBL ICoreWebView2PermissionRequestedEventArgsVtbl g_synth_perm_args3_base_vtbl = {
    synth_perm3_base_qi,
    synth_perm3_base_addref,
    synth_perm3_base_release,
    synth_perm3_base_get_uri,
    synth_perm3_base_get_kind,
    synth_perm3_base_get_user_init,
    synth_perm3_base_get_state,
    synth_perm3_base_put_state,
    synth_perm3_base_get_deferral
};

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_qi(
    ICoreWebView2PermissionRequestedEventArgs3 *This, REFIID riid, void **ppv)
{
    return synth_perm3_qi_common(synth_perm3_from_v3(This), riid, ppv);
}

static ULONG STDMETHODCALLTYPE synth_perm3_v3_addref(
    ICoreWebView2PermissionRequestedEventArgs3 *This)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE synth_perm3_v3_release(
    ICoreWebView2PermissionRequestedEventArgs3 *This)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    return (ULONG)InterlockedDecrement(&self->ref_count);
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_get_uri(
    ICoreWebView2PermissionRequestedEventArgs3 *This, LPWSTR *uri)
{
    return synth_perm3_get_uri_common(synth_perm3_from_v3(This), uri);
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_get_kind(
    ICoreWebView2PermissionRequestedEventArgs3 *This, COREWEBVIEW2_PERMISSION_KIND *kind)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    if (kind == NULL) return E_POINTER;
    *kind = self->kind;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_get_user_init(
    ICoreWebView2PermissionRequestedEventArgs3 *This, BOOL *isUserInitiated)
{
    (void)This;
    if (isUserInitiated == NULL) return E_POINTER;
    *isUserInitiated = FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_get_state(
    ICoreWebView2PermissionRequestedEventArgs3 *This, COREWEBVIEW2_PERMISSION_STATE *state)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    if (state == NULL) return E_POINTER;
    *state = self->state;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_put_state(
    ICoreWebView2PermissionRequestedEventArgs3 *This, COREWEBVIEW2_PERMISSION_STATE state)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    self->state = state;
    self->state_set = true;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_get_deferral(
    ICoreWebView2PermissionRequestedEventArgs3 *This, ICoreWebView2Deferral **deferral)
{
    (void)This;
    if (deferral != NULL) *deferral = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_get_handled(
    ICoreWebView2PermissionRequestedEventArgs3 *This, BOOL *value)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    if (value == NULL) return E_POINTER;
    *value = self->handled;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_put_handled(
    ICoreWebView2PermissionRequestedEventArgs3 *This, BOOL value)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    self->handled = value;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_get_saves_in_profile(
    ICoreWebView2PermissionRequestedEventArgs3 *This, BOOL *value)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    if (value == NULL) return E_POINTER;
    *value = self->saves_in_profile;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE synth_perm3_v3_put_saves_in_profile(
    ICoreWebView2PermissionRequestedEventArgs3 *This, BOOL value)
{
    X0xSyntheticPermArgs3 *self = synth_perm3_from_v3(This);
    self->saves_in_profile_set = 1;
    if (FAILED(self->put_saves_in_profile_hr)) {
        return self->put_saves_in_profile_hr;
    }
    self->saves_in_profile = value;
    return S_OK;
}

static CONST_VTBL ICoreWebView2PermissionRequestedEventArgs3Vtbl g_synth_perm_args3_v3_vtbl = {
    synth_perm3_v3_qi,
    synth_perm3_v3_addref,
    synth_perm3_v3_release,
    synth_perm3_v3_get_uri,
    synth_perm3_v3_get_kind,
    synth_perm3_v3_get_user_init,
    synth_perm3_v3_get_state,
    synth_perm3_v3_put_state,
    synth_perm3_v3_get_deferral,
    synth_perm3_v3_get_handled,
    synth_perm3_v3_put_handled,
    synth_perm3_v3_get_saves_in_profile,
    synth_perm3_v3_put_saves_in_profile
};

static void run_perm_saves_in_profile_self_test(X0xHostContext *ctx)
{
    if (ctx == NULL || !ctx->self_test) {
        return;
    }
    ctx->perm_saves_in_profile_ok = 0;

    X0xHostContext *scratch = (X0xHostContext *)calloc(1u, sizeof(X0xHostContext));
    if (scratch == NULL) {
        return;
    }
    memcpy(scratch->label, ctx->label, sizeof(scratch->label));
    scratch->port = ctx->port;
    memcpy(scratch->origin_w, ctx->origin_w, sizeof(scratch->origin_w));
    scratch->in_native_perm_hook = 1;
    scratch->stopping = 1;

    X0xHostSlot scratch_slot;
    scratch_slot.ref_count = 1;
    scratch_slot.ctx = scratch;

    X0xPermissionHandler handler;
    memset(&handler, 0, sizeof(handler));
    handler.iface.lpVtbl = &g_perm_vtbl;
    handler.ref_count = 1;
    handler.slot = &scratch_slot;

    /* (a) Args3 + allow_camera = 1 -> ALLOW and put_SavesInProfile(FALSE) called */
    scratch->allow_camera = 1;
    scratch->allow_microphone = 0;
    X0xSyntheticPermArgs3 args3_allow;
    memset(&args3_allow, 0, sizeof(args3_allow));
    args3_allow.iface.lpVtbl = &g_synth_perm_args3_base_vtbl;
    args3_allow.iface3.lpVtbl = &g_synth_perm_args3_v3_vtbl;
    args3_allow.ref_count = 1;
    args3_allow.uri_w = scratch->origin_w;
    args3_allow.kind = COREWEBVIEW2_PERMISSION_KIND_CAMERA;
    args3_allow.state = COREWEBVIEW2_PERMISSION_STATE_DEFAULT;
    args3_allow.saves_in_profile = TRUE;
    args3_allow.saves_in_profile_set = 0;
    (void)perm_invoke(&handler.iface, NULL, &args3_allow.iface);
    bool ok_a = args3_allow.state_set
             && args3_allow.state == COREWEBVIEW2_PERMISSION_STATE_ALLOW
             && args3_allow.saves_in_profile_set == 1
             && args3_allow.saves_in_profile == FALSE
             && args3_allow.ref_count == 1
             && scratch->media_delegate_granted_count == 1
             && scratch->media_delegate_denied_count == 0;

    /* (b) Args-only (E_NOINTERFACE for Args3) + allow_camera = 1 -> fail-closed DENY */
    scratch->allow_camera = 1;
    scratch->media_delegate_granted_count = 0;
    scratch->media_delegate_denied_count = 0;
    X0xSyntheticPermArgs args1_allow;
    memset(&args1_allow, 0, sizeof(args1_allow));
    args1_allow.iface.lpVtbl = &g_synth_perm_args_vtbl;
    args1_allow.ref_count = 1;
    args1_allow.uri_w = scratch->origin_w;
    args1_allow.kind = COREWEBVIEW2_PERMISSION_KIND_CAMERA;
    args1_allow.state = COREWEBVIEW2_PERMISSION_STATE_DEFAULT;
    (void)perm_invoke(&handler.iface, NULL, &args1_allow.iface);
    bool ok_b = args1_allow.state_set
             && args1_allow.state == COREWEBVIEW2_PERMISSION_STATE_DENY
             && args1_allow.ref_count == 1
             && scratch->media_delegate_granted_count == 0
             && scratch->media_delegate_denied_count == 1;

    /* (c) Args-only (E_NOINTERFACE for Args3) + allow_camera = 0 -> clean DENY */
    scratch->allow_camera = 0;
    scratch->media_delegate_granted_count = 0;
    scratch->media_delegate_denied_count = 0;
    X0xSyntheticPermArgs args1_deny;
    memset(&args1_deny, 0, sizeof(args1_deny));
    args1_deny.iface.lpVtbl = &g_synth_perm_args_vtbl;
    args1_deny.ref_count = 1;
    args1_deny.uri_w = scratch->origin_w;
    args1_deny.kind = COREWEBVIEW2_PERMISSION_KIND_CAMERA;
    args1_deny.state = COREWEBVIEW2_PERMISSION_STATE_DEFAULT;
    (void)perm_invoke(&handler.iface, NULL, &args1_deny.iface);
    bool ok_c = args1_deny.state_set
             && args1_deny.state == COREWEBVIEW2_PERMISSION_STATE_DENY
             && args1_deny.ref_count == 1
             && scratch->media_delegate_granted_count == 0
             && scratch->media_delegate_denied_count == 1;

    /* (d) Args3 + allow_camera = 1 + put_SavesInProfile returns E_FAIL -> fail-closed DENY */
    scratch->allow_camera = 1;
    scratch->allow_microphone = 0;
    scratch->media_delegate_granted_count = 0;
    scratch->media_delegate_denied_count = 0;
    X0xSyntheticPermArgs3 args3_sip_fail;
    memset(&args3_sip_fail, 0, sizeof(args3_sip_fail));
    args3_sip_fail.iface.lpVtbl = &g_synth_perm_args3_base_vtbl;
    args3_sip_fail.iface3.lpVtbl = &g_synth_perm_args3_v3_vtbl;
    args3_sip_fail.ref_count = 1;
    args3_sip_fail.uri_w = scratch->origin_w;
    args3_sip_fail.kind = COREWEBVIEW2_PERMISSION_KIND_CAMERA;
    args3_sip_fail.state = COREWEBVIEW2_PERMISSION_STATE_DEFAULT;
    args3_sip_fail.saves_in_profile = TRUE;
    args3_sip_fail.saves_in_profile_set = 0;
    args3_sip_fail.put_saves_in_profile_hr = E_FAIL;
    (void)perm_invoke(&handler.iface, NULL, &args3_sip_fail.iface);
    bool ok_d = args3_sip_fail.state_set
             && args3_sip_fail.state == COREWEBVIEW2_PERMISSION_STATE_DENY
             && args3_sip_fail.saves_in_profile_set == 1
             && args3_sip_fail.saves_in_profile == TRUE
             && args3_sip_fail.ref_count == 1
             && scratch->media_delegate_granted_count == 0
             && scratch->media_delegate_denied_count == 1;

    free(scratch);
    ctx->perm_saves_in_profile_ok = (ok_a && ok_b && ok_c && ok_d) ? 1 : 0;
}

/* 6. ProcessFailedEventHandler */
typedef struct {
    ICoreWebView2ProcessFailedEventHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xProcessFailedHandler;

static HRESULT STDMETHODCALLTYPE proc_failed_qi(
    ICoreWebView2ProcessFailedEventHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2ProcessFailedEventHandler)) {
        *ppv = This;
        ICoreWebView2ProcessFailedEventHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE proc_failed_addref(ICoreWebView2ProcessFailedEventHandler *This)
{
    X0xProcessFailedHandler *self = (X0xProcessFailedHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE proc_failed_release(ICoreWebView2ProcessFailedEventHandler *This)
{
    X0xProcessFailedHandler *self = (X0xProcessFailedHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE proc_failed_invoke(
    ICoreWebView2ProcessFailedEventHandler *This,
    ICoreWebView2 *sender,
    ICoreWebView2ProcessFailedEventArgs *args)
{
    (void)sender;
    X0xProcessFailedHandler *self = (X0xProcessFailedHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (ctx == NULL || ctx->stopping || args == NULL) {
        return S_OK;
    }

    COREWEBVIEW2_PROCESS_FAILED_KIND kind = COREWEBVIEW2_PROCESS_FAILED_KIND_UNKNOWN_PROCESS_EXITED;
    (void)ICoreWebView2ProcessFailedEventArgs_get_ProcessFailedKind(args, &kind);

    if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED
        || kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED
        || kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_UNRESPONSIVE
        || kind == COREWEBVIEW2_PROCESS_FAILED_KIND_FRAME_RENDER_PROCESS_EXITED) {
        fprintf(stderr, "WASM_HOST_RENDERER_TERMINATED\n");
        fflush(stderr);
        ctx->renderer_crashed = 1;
        if (ctx->self_test) {
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "renderer crashed (kind=%d)", (int)kind);
            ctx->return_code = X0X_WASM_ERR_RENDERER_CRASHED;
            stop_host_loop(ctx);
        }
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2ProcessFailedEventHandlerVtbl g_proc_failed_vtbl = {
    proc_failed_qi,
    proc_failed_addref,
    proc_failed_release,
    proc_failed_invoke
};

/* 7. DownloadStartingEventHandler (ICoreWebView2_4, always cancel downloads) */
typedef struct {
    ICoreWebView2DownloadStartingEventHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xDownloadStartingHandler;

static HRESULT STDMETHODCALLTYPE dl_start_qi(
    ICoreWebView2DownloadStartingEventHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2DownloadStartingEventHandler)) {
        *ppv = This;
        ICoreWebView2DownloadStartingEventHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE dl_start_addref(ICoreWebView2DownloadStartingEventHandler *This)
{
    X0xDownloadStartingHandler *self = (X0xDownloadStartingHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE dl_start_release(ICoreWebView2DownloadStartingEventHandler *This)
{
    X0xDownloadStartingHandler *self = (X0xDownloadStartingHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE dl_start_invoke(
    ICoreWebView2DownloadStartingEventHandler *This,
    ICoreWebView2 *sender,
    ICoreWebView2DownloadStartingEventArgs *args)
{
    (void)sender;
    X0xDownloadStartingHandler *self = (X0xDownloadStartingHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (args == NULL) {
        if (ctx != NULL) {
            fail_closed_veto(ctx, "DownloadStarting.null_args", E_POINTER);
        }
        return E_POINTER;
    }
    HRESULT cancel_hr = ICoreWebView2DownloadStartingEventArgs_put_Cancel(args, TRUE);
    HRESULT handled_hr = ICoreWebView2DownloadStartingEventArgs_put_Handled(args, TRUE);
    if (FAILED(cancel_hr) || FAILED(handled_hr)) {
        HRESULT fail_hr = FAILED(cancel_hr) ? cancel_hr : handled_hr;
        const char *veto_name = FAILED(cancel_hr)
            ? "DownloadStarting.put_Cancel"
            : "DownloadStarting.put_Handled";
        if (ctx != NULL) {
            fail_closed_veto(ctx, veto_name, fail_hr);
        }
        return fail_hr;
    }
    if (ctx != NULL) {
        ctx->download_blocked_count++;
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2DownloadStartingEventHandlerVtbl g_dl_start_vtbl = {
    dl_start_qi,
    dl_start_addref,
    dl_start_release,
    dl_start_invoke
};

/* 7b. ScreenCaptureStartingEventHandler (ICoreWebView2_27, always cancel screen capture) */
typedef struct {
    ICoreWebView2ScreenCaptureStartingEventHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xScreenCaptureHandler;

static HRESULT STDMETHODCALLTYPE screen_cap_qi(
    ICoreWebView2ScreenCaptureStartingEventHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2ScreenCaptureStartingEventHandler)) {
        *ppv = This;
        ICoreWebView2ScreenCaptureStartingEventHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE screen_cap_addref(ICoreWebView2ScreenCaptureStartingEventHandler *This)
{
    X0xScreenCaptureHandler *self = (X0xScreenCaptureHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE screen_cap_release(ICoreWebView2ScreenCaptureStartingEventHandler *This)
{
    X0xScreenCaptureHandler *self = (X0xScreenCaptureHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE screen_cap_invoke(
    ICoreWebView2ScreenCaptureStartingEventHandler *This,
    ICoreWebView2 *sender,
    ICoreWebView2ScreenCaptureStartingEventArgs *args)
{
    (void)sender;
    X0xScreenCaptureHandler *self = (X0xScreenCaptureHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (args == NULL) {
        if (ctx != NULL) {
            fail_closed_veto(ctx, "ScreenCaptureStarting.null_args", E_POINTER);
        }
        return E_POINTER;
    }
    HRESULT cancel_hr = ICoreWebView2ScreenCaptureStartingEventArgs_put_Cancel(args, TRUE);
    HRESULT handled_hr = ICoreWebView2ScreenCaptureStartingEventArgs_put_Handled(args, TRUE);
    if (FAILED(cancel_hr) || FAILED(handled_hr)) {
        HRESULT fail_hr = FAILED(cancel_hr) ? cancel_hr : handled_hr;
        const char *veto_name = FAILED(cancel_hr)
            ? "ScreenCaptureStarting.put_Cancel"
            : "ScreenCaptureStarting.put_Handled";
        if (ctx != NULL) {
            fail_closed_veto(ctx, veto_name, fail_hr);
        }
        return fail_hr;
    }
    if (ctx != NULL) {
        ctx->display_delegate_denied_count++;
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2ScreenCaptureStartingEventHandlerVtbl g_screen_cap_vtbl = {
    screen_cap_qi,
    screen_cap_addref,
    screen_cap_release,
    screen_cap_invoke
};

/* 8. AddScriptToExecuteOnDocumentCreatedCompletedHandler -> Navigate */
typedef struct {
    ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xAddScriptHandler;

static HRESULT STDMETHODCALLTYPE add_script_qi(
    ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler)) {
        *ppv = This;
        ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE add_script_addref(
    ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler *This)
{
    X0xAddScriptHandler *self = (X0xAddScriptHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE add_script_release(
    ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler *This)
{
    X0xAddScriptHandler *self = (X0xAddScriptHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE add_script_invoke(
    ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler *This,
    HRESULT errorCode,
    LPCWSTR id)
{
    (void)id;
    X0xAddScriptHandler *self = (X0xAddScriptHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (ctx == NULL || ctx->stopping || ctx->webview == NULL) {
        return S_OK;
    }
    if (FAILED(errorCode)) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "add_script_failed:hr=0x%08lX", (unsigned long)errorCode);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    ctx->display_script_installed = 1;
    ctx->display_native_deny = ctx->has_tok_screen_cap ? 1 : 0;

    HRESULT nav_hr = ICoreWebView2_Navigate(ctx->webview, ctx->origin_w);
    if (FAILED(nav_hr)) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "navigate_failed:hr=0x%08lX", (unsigned long)nav_hr);
        ctx->load_failed = 1;
        if (ctx->self_test) {
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_LOAD_FAILED;
            stop_host_loop(ctx);
        }
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandlerVtbl g_add_script_vtbl = {
    add_script_qi,
    add_script_addref,
    add_script_release,
    add_script_invoke
};

/* 9. CreateCoreWebView2ControllerCompletedHandler */
typedef struct {
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xCtrlCompletedHandler;

static HRESULT STDMETHODCALLTYPE ctrl_comp_qi(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler)) {
        *ppv = This;
        ICoreWebView2CreateCoreWebView2ControllerCompletedHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE ctrl_comp_addref(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *This)
{
    X0xCtrlCompletedHandler *self = (X0xCtrlCompletedHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE ctrl_comp_release(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *This)
{
    X0xCtrlCompletedHandler *self = (X0xCtrlCompletedHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE ctrl_comp_invoke(
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler *This,
    HRESULT errorCode,
    ICoreWebView2Controller *controller)
{
    X0xCtrlCompletedHandler *self = (X0xCtrlCompletedHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (ctx == NULL || ctx->stopping) {
        if (controller != NULL) {
            ICoreWebView2Controller_Close(controller);
        }
        return S_OK;
    }
    if (FAILED(errorCode) || controller == NULL) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "controller_create_failed:hr=0x%08lX", (unsigned long)errorCode);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    ICoreWebView2Controller_AddRef(controller);
    ctx->controller = controller;

    RECT rc;
    if (ctx->hwnd != NULL && GetClientRect(ctx->hwnd, &rc)) {
        ICoreWebView2Controller_put_Bounds(controller, rc);
    }
    ICoreWebView2Controller_put_IsVisible(controller, TRUE);

    ICoreWebView2 *wv = NULL;
    HRESULT hr = ICoreWebView2Controller_get_CoreWebView2(controller, &wv);
    if (FAILED(hr) || wv == NULL) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "get_CoreWebView2_failed:hr=0x%08lX", (unsigned long)hr);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }
    ctx->webview = wv;
    UINT32 bpid = 0u;
    if (SUCCEEDED(ICoreWebView2_get_BrowserProcessId(wv, &bpid))) {
        ctx->browser_pid = bpid;
        if (bpid != 0u && bpid != (UINT32)GetCurrentProcessId()) {
            if (ctx->browser_proc != NULL) {
                CloseHandle(ctx->browser_proc);
                ctx->browser_proc = NULL;
            }
            ctx->browser_proc = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, (DWORD)bpid);
        }
    }

    /* Hardened ICoreWebView2Settings (zero JS bridge, no DevTools, no script dialogs) */
    ICoreWebView2Settings *settings = NULL;
    hr = ICoreWebView2_get_Settings(wv, &settings);
    if (FAILED(hr) || settings == NULL) {
        if (settings != NULL) {
            ICoreWebView2Settings_Release(settings);
        }
        snprintf(ctx->load_err, sizeof(ctx->load_err), "get_Settings_failed:hr=0x%08lX", (unsigned long)hr);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }
    const char *failed_setting = NULL;
    hr = ICoreWebView2Settings_put_IsScriptEnabled(settings, TRUE);
    if (FAILED(hr)) { failed_setting = "IsScriptEnabled"; }
    if (failed_setting == NULL) {
        hr = ICoreWebView2Settings_put_AreDevToolsEnabled(settings, FALSE);
        if (FAILED(hr)) { failed_setting = "AreDevToolsEnabled"; }
    }
    if (failed_setting == NULL) {
        hr = ICoreWebView2Settings_put_IsStatusBarEnabled(settings, FALSE);
        if (FAILED(hr)) { failed_setting = "IsStatusBarEnabled"; }
    }
    if (failed_setting == NULL) {
        hr = ICoreWebView2Settings_put_IsWebMessageEnabled(settings, FALSE);
        if (FAILED(hr)) { failed_setting = "IsWebMessageEnabled"; }
    }
    if (failed_setting == NULL) {
        hr = ICoreWebView2Settings_put_AreDefaultScriptDialogsEnabled(settings, FALSE);
        if (FAILED(hr)) { failed_setting = "AreDefaultScriptDialogsEnabled"; }
    }
    if (failed_setting == NULL) {
        hr = ICoreWebView2Settings_put_AreDefaultContextMenusEnabled(settings, FALSE);
        if (FAILED(hr)) { failed_setting = "AreDefaultContextMenusEnabled"; }
    }
    if (failed_setting == NULL) {
        hr = ICoreWebView2Settings_put_AreHostObjectsAllowed(settings, FALSE);
        if (FAILED(hr)) { failed_setting = "AreHostObjectsAllowed"; }
    }
    if (failed_setting == NULL) {
        hr = ICoreWebView2Settings_put_IsBuiltInErrorPageEnabled(settings, FALSE);
        if (FAILED(hr)) { failed_setting = "IsBuiltInErrorPageEnabled"; }
    }
    if (failed_setting == NULL) {
        BOOL wm_enabled = TRUE;
        hr = ICoreWebView2Settings_get_IsWebMessageEnabled(settings, &wm_enabled);
        if (FAILED(hr) || wm_enabled != FALSE) {
            failed_setting = "IsWebMessageEnabled_verify";
        }
    }
    if (failed_setting == NULL) {
        BOOL ho_allowed = TRUE;
        hr = ICoreWebView2Settings_get_AreHostObjectsAllowed(settings, &ho_allowed);
        if (FAILED(hr) || ho_allowed != FALSE) {
            failed_setting = "AreHostObjectsAllowed_verify";
        }
    }
    ICoreWebView2Settings_Release(settings);
    if (failed_setting != NULL) {
        snprintf(
            ctx->load_err, sizeof(ctx->load_err),
            "put_%s_failed:hr=0x%08lX",
            failed_setting, (unsigned long)hr);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }
    ctx->settings_bridge_disabled = 1;

    /* Wire core event handlers */
    X0xNavStartingHandler *h_nav = (X0xNavStartingHandler *)calloc(1u, sizeof(X0xNavStartingHandler));
    X0xNavStartingHandler *h_fnav = (X0xNavStartingHandler *)calloc(1u, sizeof(X0xNavStartingHandler));
    X0xNavCompletedHandler *h_comp = (X0xNavCompletedHandler *)calloc(1u, sizeof(X0xNavCompletedHandler));
    X0xNewWindowHandler *h_nwin = (X0xNewWindowHandler *)calloc(1u, sizeof(X0xNewWindowHandler));
    X0xPermissionHandler *h_perm = (X0xPermissionHandler *)calloc(1u, sizeof(X0xPermissionHandler));
    X0xProcessFailedHandler *h_pf = (X0xProcessFailedHandler *)calloc(1u, sizeof(X0xProcessFailedHandler));

    if (!h_nav || !h_fnav || !h_comp || !h_nwin || !h_perm || !h_pf) {
        free(h_nav);
        free(h_fnav);
        free(h_comp);
        free(h_nwin);
        free(h_perm);
        free(h_pf);
        snprintf(ctx->load_err, sizeof(ctx->load_err), "oom_allocating_handlers");
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    h_nav->iface.lpVtbl = &g_nav_start_vtbl;
    h_nav->ref_count = 1;
    h_nav->slot = ctx->slot;
    h_nav->is_main_frame = 1u;
    slot_retain(ctx->slot);

    h_fnav->iface.lpVtbl = &g_nav_start_vtbl;
    h_fnav->ref_count = 1;
    h_fnav->slot = ctx->slot;
    h_fnav->is_main_frame = 0u;
    slot_retain(ctx->slot);

    h_comp->iface.lpVtbl = &g_nav_comp_vtbl;
    h_comp->ref_count = 1;
    h_comp->slot = ctx->slot;
    slot_retain(ctx->slot);

    h_nwin->iface.lpVtbl = &g_new_win_vtbl;
    h_nwin->ref_count = 1;
    h_nwin->slot = ctx->slot;
    slot_retain(ctx->slot);

    h_perm->iface.lpVtbl = &g_perm_vtbl;
    h_perm->ref_count = 1;
    h_perm->slot = ctx->slot;
    slot_retain(ctx->slot);

    h_pf->iface.lpVtbl = &g_proc_failed_vtbl;
    h_pf->ref_count = 1;
    h_pf->slot = ctx->slot;
    slot_retain(ctx->slot);

    bool wired_ok = true;
    if (SUCCEEDED(ICoreWebView2_add_NavigationStarting(wv, &h_nav->iface, &ctx->tok_nav_start))) {
        ctx->has_tok_nav_start = true;
    } else {
        wired_ok = false;
    }
    if (SUCCEEDED(ICoreWebView2_add_FrameNavigationStarting(wv, &h_fnav->iface, &ctx->tok_frame_nav_start))) {
        ctx->has_tok_frame_nav_start = true;
    } else {
        wired_ok = false;
    }
    if (SUCCEEDED(ICoreWebView2_add_NavigationCompleted(wv, &h_comp->iface, &ctx->tok_nav_complete))) {
        ctx->has_tok_nav_complete = true;
    } else {
        wired_ok = false;
    }
    if (SUCCEEDED(ICoreWebView2_add_NewWindowRequested(wv, &h_nwin->iface, &ctx->tok_new_window))) {
        ctx->has_tok_new_window = true;
    } else {
        wired_ok = false;
    }
    if (SUCCEEDED(ICoreWebView2_add_PermissionRequested(wv, &h_perm->iface, &ctx->tok_perm))) {
        ctx->has_tok_perm = true;
    } else {
        wired_ok = false;
    }
    if (SUCCEEDED(ICoreWebView2_add_ProcessFailed(wv, &h_pf->iface, &ctx->tok_proc_failed))) {
        ctx->has_tok_proc_failed = true;
    } else {
        wired_ok = false;
    }

    ICoreWebView2NavigationStartingEventHandler_Release(&h_nav->iface);
    ICoreWebView2NavigationStartingEventHandler_Release(&h_fnav->iface);
    ICoreWebView2NavigationCompletedEventHandler_Release(&h_comp->iface);
    ICoreWebView2NewWindowRequestedEventHandler_Release(&h_nwin->iface);
    ICoreWebView2PermissionRequestedEventHandler_Release(&h_perm->iface);
    ICoreWebView2ProcessFailedEventHandler_Release(&h_pf->iface);

    if (!wired_ok) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "failed_wiring_core_event_handlers");
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    /* Wire DownloadStarting via ICoreWebView2_4 (mandatory; fail closed) */
    ICoreWebView2_4 *wv4 = NULL;
    if (SUCCEEDED(ICoreWebView2_QueryInterface(wv, &IID_ICoreWebView2_4, (void **)&wv4)) && wv4 != NULL) {
        ctx->webview4 = wv4;
        X0xDownloadStartingHandler *h_dl =
            (X0xDownloadStartingHandler *)calloc(1u, sizeof(X0xDownloadStartingHandler));
        if (h_dl != NULL) {
            h_dl->iface.lpVtbl = &g_dl_start_vtbl;
            h_dl->ref_count = 1;
            h_dl->slot = ctx->slot;
            slot_retain(ctx->slot);
            if (SUCCEEDED(ICoreWebView2_4_add_DownloadStarting(wv4, &h_dl->iface, &ctx->tok_download))) {
                ctx->has_tok_download = true;
            }
            ICoreWebView2DownloadStartingEventHandler_Release(&h_dl->iface);
        }
    }
    if (!ctx->has_tok_download) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "failed_wiring_download_starting_handler");
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    /* Wire ScreenCaptureStarting via ICoreWebView2_27 (mandatory; fail closed) */
    ICoreWebView2_27 *wv27 = NULL;
    if (SUCCEEDED(ICoreWebView2_QueryInterface(wv, &IID_ICoreWebView2_27, (void **)&wv27)) && wv27 != NULL) {
        ctx->webview27 = wv27;
        X0xScreenCaptureHandler *h_sc =
            (X0xScreenCaptureHandler *)calloc(1u, sizeof(X0xScreenCaptureHandler));
        if (h_sc != NULL) {
            h_sc->iface.lpVtbl = &g_screen_cap_vtbl;
            h_sc->ref_count = 1;
            h_sc->slot = ctx->slot;
            slot_retain(ctx->slot);
            if (SUCCEEDED(ICoreWebView2_27_add_ScreenCaptureStarting(wv27, &h_sc->iface, &ctx->tok_screen_cap))) {
                ctx->has_tok_screen_cap = true;
            }
            ICoreWebView2ScreenCaptureStartingEventHandler_Release(&h_sc->iface);
        }
    }
    if (!ctx->has_tok_screen_cap) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "failed_wiring_screen_capture_starting_handler");
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    /* Install document-start defence-in-depth getDisplayMedia lockdown BEFORE navigating */
    X0xAddScriptHandler *h_add = (X0xAddScriptHandler *)calloc(1u, sizeof(X0xAddScriptHandler));
    if (h_add == NULL) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "oom_allocating_add_script_handler");
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }
    h_add->iface.lpVtbl = &g_add_script_vtbl;
    h_add->ref_count = 1;
    h_add->slot = ctx->slot;
    slot_retain(ctx->slot);
    static const WCHAR kDenyDisplayMediaJsW[] =
        L"(function(){"
        L"var P=Promise,DE=DOMException,dp=Object.defineProperty;"
        L"var deny=function(){return P.reject(new DE('Screen capture denied by x0x host','NotAllowedError'));};"
        L"try{"
        L"if(typeof MediaDevices!=='undefined'&&MediaDevices.prototype&&'getDisplayMedia' in MediaDevices.prototype){"
        L"dp(MediaDevices.prototype,'getDisplayMedia',{value:deny,writable:false,configurable:false});"
        L"}"
        L"}catch(_e){}"
        L"try{"
        L"if(navigator&&navigator.mediaDevices&&'getDisplayMedia' in navigator.mediaDevices){"
        L"dp(navigator.mediaDevices,'getDisplayMedia',{value:deny,writable:false,configurable:false});"
        L"}"
        L"}catch(_e){}"
        L"})();";

    HRESULT add_hr = ICoreWebView2_AddScriptToExecuteOnDocumentCreated(wv, kDenyDisplayMediaJsW, &h_add->iface);
    ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler_Release(&h_add->iface);
    if (FAILED(add_hr)) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "add_script_call_failed:hr=0x%08lX", (unsigned long)add_hr);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2CreateCoreWebView2ControllerCompletedHandlerVtbl g_ctrl_comp_vtbl = {
    ctrl_comp_qi,
    ctrl_comp_addref,
    ctrl_comp_release,
    ctrl_comp_invoke
};

/* 9b. BrowserProcessExitedEventHandler (ICoreWebView2Environment5) */
typedef struct {
    ICoreWebView2BrowserProcessExitedEventHandler iface;
    LONG ref_count;
    X0xBrowserExitSignal *signal;
} X0xBrowserProcessExitedHandler;

static HRESULT STDMETHODCALLTYPE browser_exited_qi(
    ICoreWebView2BrowserProcessExitedEventHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2BrowserProcessExitedEventHandler)) {
        *ppv = This;
        ICoreWebView2BrowserProcessExitedEventHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE browser_exited_addref(
    ICoreWebView2BrowserProcessExitedEventHandler *This)
{
    X0xBrowserProcessExitedHandler *self = (X0xBrowserProcessExitedHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE browser_exited_release(
    ICoreWebView2BrowserProcessExitedEventHandler *This)
{
    X0xBrowserProcessExitedHandler *self = (X0xBrowserProcessExitedHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        browser_exit_signal_release(self->signal);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE browser_exited_invoke(
    ICoreWebView2BrowserProcessExitedEventHandler *This,
    ICoreWebView2Environment *sender,
    ICoreWebView2BrowserProcessExitedEventArgs *args)
{
    (void)sender;
    (void)args;
    X0xBrowserProcessExitedHandler *self = (X0xBrowserProcessExitedHandler *)This;
    if (self->signal != NULL && self->signal->event != NULL) {
        (void)SetEvent(self->signal->event);
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2BrowserProcessExitedEventHandlerVtbl g_browser_exited_vtbl = {
    browser_exited_qi,
    browser_exited_addref,
    browser_exited_release,
    browser_exited_invoke
};

/* 9c. Standalone refcounted Win32-event teardown barriers (independent of ctx/slot) */
typedef struct {
    ICoreWebView2ExecuteScriptCompletedHandler iface;
    LONG ref_count;
    X0xBrowserExitSignal *signal;
} X0xTeardownExecScriptHandler;

static HRESULT STDMETHODCALLTYPE teardown_exec_script_qi(
    ICoreWebView2ExecuteScriptCompletedHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &X0X_IID_ICoreWebView2ExecuteScriptCompletedHandler)) {
        *ppv = This;
        ICoreWebView2ExecuteScriptCompletedHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE teardown_exec_script_addref(
    ICoreWebView2ExecuteScriptCompletedHandler *This)
{
    X0xTeardownExecScriptHandler *self = (X0xTeardownExecScriptHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE teardown_exec_script_release(
    ICoreWebView2ExecuteScriptCompletedHandler *This)
{
    X0xTeardownExecScriptHandler *self = (X0xTeardownExecScriptHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        browser_exit_signal_release(self->signal);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE teardown_exec_script_invoke(
    ICoreWebView2ExecuteScriptCompletedHandler *This,
    HRESULT errorCode,
    LPCWSTR resultObjectAsJson)
{
    (void)errorCode;
    (void)resultObjectAsJson;
    X0xTeardownExecScriptHandler *self = (X0xTeardownExecScriptHandler *)This;
    if (self->signal != NULL && self->signal->event != NULL) {
        (void)SetEvent(self->signal->event);
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2ExecuteScriptCompletedHandlerVtbl g_teardown_exec_script_vtbl = {
    teardown_exec_script_qi,
    teardown_exec_script_addref,
    teardown_exec_script_release,
    teardown_exec_script_invoke
};

typedef struct {
    ICoreWebView2TrySuspendCompletedHandler iface;
    LONG ref_count;
    X0xBrowserExitSignal *signal;
} X0xTeardownSuspendHandler;

static HRESULT STDMETHODCALLTYPE teardown_suspend_qi(
    ICoreWebView2TrySuspendCompletedHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &X0X_IID_ICoreWebView2TrySuspendCompletedHandler)) {
        *ppv = This;
        ICoreWebView2TrySuspendCompletedHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE teardown_suspend_addref(
    ICoreWebView2TrySuspendCompletedHandler *This)
{
    X0xTeardownSuspendHandler *self = (X0xTeardownSuspendHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE teardown_suspend_release(
    ICoreWebView2TrySuspendCompletedHandler *This)
{
    X0xTeardownSuspendHandler *self = (X0xTeardownSuspendHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        browser_exit_signal_release(self->signal);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE teardown_suspend_invoke(
    ICoreWebView2TrySuspendCompletedHandler *This,
    HRESULT errorCode,
    BOOL isSuccessful)
{
    if (FAILED(errorCode) || !isSuccessful) {
        fprintf(
            stderr,
            "WASM_HOST_TEARDOWN_SUSPEND_FAILED hr=0x%08lX ok=%d\n",
            (unsigned long)errorCode,
            isSuccessful ? 1 : 0);
        fflush(stderr);
    }
    X0xTeardownSuspendHandler *self = (X0xTeardownSuspendHandler *)This;
    if (self->signal != NULL && self->signal->event != NULL) {
        (void)SetEvent(self->signal->event);
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2TrySuspendCompletedHandlerVtbl g_teardown_suspend_vtbl = {
    teardown_suspend_qi,
    teardown_suspend_addref,
    teardown_suspend_release,
    teardown_suspend_invoke
};

static void teardown_barrier_execute_script(ICoreWebView2 *webview, DWORD max_ms)
{
    if (webview == NULL || max_ms == 0u) {
        return;
    }
    X0xBrowserExitSignal *sig = browser_exit_signal_create();
    if (sig == NULL) {
        return;
    }
    X0xTeardownExecScriptHandler *h =
        (X0xTeardownExecScriptHandler *)calloc(1u, sizeof(X0xTeardownExecScriptHandler));
    if (h == NULL) {
        browser_exit_signal_release(sig);
        return;
    }
    h->iface.lpVtbl = &g_teardown_exec_script_vtbl;
    h->ref_count = 1;
    h->signal = sig;
    browser_exit_signal_retain(sig);

    HRESULT hr = ICoreWebView2_ExecuteScript(webview, L"void 0", &h->iface);
    ICoreWebView2ExecuteScriptCompletedHandler_Release(&h->iface);
    if (SUCCEEDED(hr)) {
        if (!pump_sta_wait_handle(sig->event, max_ms)) {
            fprintf(
                stderr,
                "WASM_HOST_TEARDOWN_FLUSH_TIMEOUT step=exec_script budget_ms=%lu\n",
                (unsigned long)max_ms);
            fflush(stderr);
        }
    }
    browser_exit_signal_release(sig);
}

static void teardown_barrier_try_suspend(ICoreWebView2 *webview, DWORD max_ms)
{
    if (webview == NULL || max_ms == 0u) {
        return;
    }
    ICoreWebView2_3 *webview3 = NULL;
    HRESULT qi_hr = ICoreWebView2_QueryInterface(webview, &X0X_IID_ICoreWebView2_3, (void **)&webview3);
    if (FAILED(qi_hr) || webview3 == NULL) {
        fprintf(
            stderr,
            "WASM_HOST_TEARDOWN_SUSPEND_UNAVAILABLE hr=0x%08lX\n",
            (unsigned long)qi_hr);
        fflush(stderr);
        return;
    }
    X0xBrowserExitSignal *sig = browser_exit_signal_create();
    if (sig == NULL) {
        ICoreWebView2_3_Release(webview3);
        return;
    }
    X0xTeardownSuspendHandler *h =
        (X0xTeardownSuspendHandler *)calloc(1u, sizeof(X0xTeardownSuspendHandler));
    if (h == NULL) {
        browser_exit_signal_release(sig);
        ICoreWebView2_3_Release(webview3);
        return;
    }
    h->iface.lpVtbl = &g_teardown_suspend_vtbl;
    h->ref_count = 1;
    h->signal = sig;
    browser_exit_signal_retain(sig);

    HRESULT hr = ICoreWebView2_3_TrySuspend(webview3, &h->iface);
    ICoreWebView2TrySuspendCompletedHandler_Release(&h->iface);
    if (SUCCEEDED(hr)) {
        if (!pump_sta_wait_handle(sig->event, max_ms)) {
            fprintf(
                stderr,
                "WASM_HOST_TEARDOWN_FLUSH_TIMEOUT step=try_suspend budget_ms=%lu\n",
                (unsigned long)max_ms);
            fflush(stderr);
        }
    } else {
        fprintf(
            stderr,
            "WASM_HOST_TEARDOWN_SUSPEND_FAILED hr=0x%08lX ok=0\n",
            (unsigned long)hr);
        fflush(stderr);
    }
    browser_exit_signal_release(sig);
    ICoreWebView2_3_Release(webview3);
}

/* 10. CreateCoreWebView2EnvironmentCompletedHandler */
typedef struct {
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler iface;
    LONG ref_count;
    X0xHostSlot *slot;
} X0xEnvCompletedHandler;

static HRESULT STDMETHODCALLTYPE env_comp_qi(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *This, REFIID riid, void **ppv)
{
    if (ppv == NULL) return E_POINTER;
    if (guid_eq(riid, &X0X_IID_IUnknown)
        || guid_eq(riid, &IID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler)) {
        *ppv = This;
        ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler_AddRef(This);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE env_comp_addref(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *This)
{
    X0xEnvCompletedHandler *self = (X0xEnvCompletedHandler *)This;
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE env_comp_release(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *This)
{
    X0xEnvCompletedHandler *self = (X0xEnvCompletedHandler *)This;
    ULONG r = (ULONG)InterlockedDecrement(&self->ref_count);
    if (r == 0u) {
        slot_release(self->slot);
        free(self);
    }
    return r;
}

static HRESULT STDMETHODCALLTYPE env_comp_invoke(
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler *This,
    HRESULT errorCode,
    ICoreWebView2Environment *env)
{
    X0xEnvCompletedHandler *self = (X0xEnvCompletedHandler *)This;
    X0xHostContext *ctx = self->slot ? self->slot->ctx : NULL;
    if (ctx == NULL || ctx->stopping) {
        return S_OK;
    }
    if (FAILED(errorCode) || env == NULL) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "env_create_failed:hr=0x%08lX", (unsigned long)errorCode);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_STORE_FAILED;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    ICoreWebView2Environment_AddRef(env);
    ctx->env = env;

    /* Verify WebView2 bound strictly to the expected per-ant_id userDataFolder. */
    ICoreWebView2Environment7 *env7 = NULL;
    HRESULT env7_hr = ICoreWebView2Environment_QueryInterface(
        env, &IID_ICoreWebView2Environment7, (void **)&env7);
    if (FAILED(env7_hr) || env7 == NULL) {
        snprintf(
            ctx->load_err, sizeof(ctx->load_err),
            "env7_qi_failed:hr=0x%08lX", (unsigned long)env7_hr);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_STORE_FAILED;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    LPWSTR actual_dir = NULL;
    HRESULT udf_hr = ICoreWebView2Environment7_get_UserDataFolder(env7, &actual_dir);
    ICoreWebView2Environment7_Release(env7);
    if (FAILED(udf_hr) || actual_dir == NULL || actual_dir[0] == L'\0') {
        if (actual_dir != NULL) {
            CoTaskMemFree(actual_dir);
        }
        snprintf(
            ctx->load_err, sizeof(ctx->load_err),
            "get_UserDataFolder_failed:hr=0x%08lX", (unsigned long)udf_hr);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_STORE_FAILED;
            stop_host_loop(ctx);
        }
        return S_OK;
    }

    WCHAR norm_expected[X0X_MAX_PATH_WCHARS];
    WCHAR norm_actual[X0X_MAX_PATH_WCHARS];
    bool dir_ok = normalize_store_dir_w(
                      ctx->expected_store_dir,
                      norm_expected,
                      sizeof(norm_expected) / sizeof(norm_expected[0]))
               && normalize_store_dir_w(
                      actual_dir,
                      norm_actual,
                      sizeof(norm_actual) / sizeof(norm_actual[0]))
               && CompareStringOrdinal(norm_expected, -1, norm_actual, -1, TRUE) == CSTR_EQUAL;
    CoTaskMemFree(actual_dir);
    if (!dir_ok) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "user_data_folder_mismatch");
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_STORE_FAILED;
            stop_host_loop(ctx);
        }
        return S_OK;
    }
    ctx->store_id_match = 1;
    if (wcslen(norm_actual) > 190u) {
        fprintf(
            stderr,
            "WASM_HOST_DIAG udf_path_len=%lu win_max_path_headroom_low=1\n",
            (unsigned long)wcslen(norm_actual));
        fflush(stderr);
    }

    /* Register BrowserProcessExited on ICoreWebView2Environment5 so cleanup can
     * pump the STA loop and wait for Chromium to flush storage and exit cleanly. */
    ICoreWebView2Environment5 *env5 = NULL;
    if (SUCCEEDED(ICoreWebView2Environment_QueryInterface(
            env, &IID_ICoreWebView2Environment5, (void **)&env5))
        && env5 != NULL) {
        X0xBrowserExitSignal *sig = browser_exit_signal_create();
        X0xBrowserProcessExitedHandler *h_bpe = (sig != NULL)
            ? (X0xBrowserProcessExitedHandler *)calloc(1u, sizeof(X0xBrowserProcessExitedHandler))
            : NULL;
        if (h_bpe != NULL) {
            h_bpe->iface.lpVtbl = &g_browser_exited_vtbl;
            h_bpe->ref_count = 1;
            h_bpe->signal = sig;
            browser_exit_signal_retain(sig);
            HRESULT bpe_hr = ICoreWebView2Environment5_add_BrowserProcessExited(
                env5, &h_bpe->iface, &ctx->tok_browser_exited);
            ICoreWebView2BrowserProcessExitedEventHandler_Release(&h_bpe->iface);
            if (SUCCEEDED(bpe_hr)) {
                ctx->env5 = env5;
                ctx->browser_exit_signal = sig;
                ctx->has_tok_browser_exited = true;
            } else {
                browser_exit_signal_release(sig);
                ICoreWebView2Environment5_Release(env5);
            }
        } else {
            browser_exit_signal_release(sig);
            ICoreWebView2Environment5_Release(env5);
        }
    }

    X0xCtrlCompletedHandler *h_ctrl = (X0xCtrlCompletedHandler *)calloc(1u, sizeof(X0xCtrlCompletedHandler));
    if (h_ctrl == NULL) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "oom_controller_handler");
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
        return S_OK;
    }
    h_ctrl->iface.lpVtbl = &g_ctrl_comp_vtbl;
    h_ctrl->ref_count = 1;
    h_ctrl->slot = ctx->slot;
    slot_retain(ctx->slot);

    HRESULT hr = ICoreWebView2Environment_CreateCoreWebView2Controller(env, ctx->hwnd, &h_ctrl->iface);
    ICoreWebView2CreateCoreWebView2ControllerCompletedHandler_Release(&h_ctrl->iface);
    if (FAILED(hr)) {
        snprintf(ctx->load_err, sizeof(ctx->load_err), "controller_call_failed:hr=0x%08lX", (unsigned long)hr);
        if (ctx->self_test) {
            ctx->load_failed = 1;
            finalize_self_test(ctx);
        } else {
            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
            ctx->return_code = X0X_WASM_ERR_INTERNAL;
            stop_host_loop(ctx);
        }
    }
    return S_OK;
}

static CONST_VTBL ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandlerVtbl g_env_comp_vtbl = {
    env_comp_qi,
    env_comp_addref,
    env_comp_release,
    env_comp_invoke
};

/* ========================================================================= */
/* Stdin EOF / QUIT parent-death watcher thread (normal mode)                */
/* ========================================================================= */

static void stdin_state_release(X0xStdinWatcherState *st)
{
    if (st != NULL && InterlockedDecrement(&st->ref_count) == 0) {
        free(st);
    }
}

static DWORD WINAPI stdin_watcher_thread(LPVOID param)
{
    X0xStdinWatcherState *st = (X0xStdinWatcherState *)param;
    HANDLE hIn = GetStdHandle(STD_INPUT_HANDLE);
    if (hIn == NULL || hIn == INVALID_HANDLE_VALUE) {
        if (InterlockedCompareExchange(&st->stopping, 0, 0) == 0 && st->hwnd != NULL) {
            PostMessageW(st->hwnd, WM_X0X_STOP, 0, 0);
        }
        stdin_state_release(st);
        return 0u;
    }

    char line[128];
    size_t line_len = 0u;
    char buf[64];

    for (;;) {
        if (InterlockedCompareExchange(&st->stopping, 0, 0) != 0) {
            break;
        }
        DWORD bytes_read = 0u;
        BOOL ok = ReadFile(hIn, buf, (DWORD)sizeof(buf), &bytes_read, NULL);
        if (InterlockedCompareExchange(&st->stopping, 0, 0) != 0) {
            break;
        }
        if (!ok || bytes_read == 0u) {
            /* Stdin EOF or broken pipe (parent died or closed control pipe) */
            if (InterlockedCompareExchange(&st->stopping, 0, 0) == 0 && st->hwnd != NULL) {
                PostMessageW(st->hwnd, WM_X0X_STOP, 0, 0);
            }
            break;
        }
        for (DWORD i = 0u; i < bytes_read; ++i) {
            char c = buf[i];
            if (c == '\n' || c == '\r') {
                line[line_len] = '\0';
                if (strcmp(line, "QUIT") == 0 || strcmp(line, "SHUTDOWN") == 0) {
                    if (InterlockedCompareExchange(&st->stopping, 0, 0) == 0 && st->hwnd != NULL) {
                        PostMessageW(st->hwnd, WM_X0X_STOP, 0, 0);
                    }
                    stdin_state_release(st);
                    return 0u;
                }
                line_len = 0u;
            } else if (line_len + 1u < sizeof(line)) {
                line[line_len++] = c;
            }
        }
    }

    stdin_state_release(st);
    return 0u;
}

/* ========================================================================= */
/* Win32 host window procedure                                               */
/* ========================================================================= */

static LRESULT CALLBACK host_wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCCREATE) {
        CREATESTRUCTW *cs = (CREATESTRUCTW *)lParam;
        if (cs != NULL && cs->lpCreateParams != NULL) {
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    X0xHostContext *ctx = (X0xHostContext *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    if (msg == WM_SIZE) {
        if (ctx != NULL && ctx->controller != NULL) {
            RECT rc;
            if (GetClientRect(hwnd, &rc)) {
                ICoreWebView2Controller_put_Bounds(ctx->controller, rc);
            }
        }
        return 0;
    }

    if (msg == WM_TIMER) {
        if (ctx != NULL && !ctx->stopping) {
            if (wParam == TIMER_DEADLINE) {
                KillTimer(hwnd, TIMER_DEADLINE);
                ctx->timed_out = 1;
                if (ctx->self_test) {
                    finalize_self_test(ctx);
                } else {
                    ctx->return_code = X0X_WASM_ERR_TIMEOUT;
                    stop_host_loop(ctx);
                }
                return 0;
            }
            if (wParam == TIMER_SELFTEST) {
                KillTimer(hwnd, TIMER_SELFTEST);
                run_current_stage_eval(ctx);
                return 0;
            }
            if (wParam == TIMER_NAV_RETRY) {
                KillTimer(hwnd, TIMER_NAV_RETRY);
                ctx->nav_retry_pending = 0;
                if (!ctx->stopping
                    && !ctx->load_finished
                    && !ctx->initial_load_succeeded
                    && !ctx->renderer_crashed
                    && ctx->webview != NULL) {
                    HRESULT nav_hr = ICoreWebView2_Navigate(ctx->webview, ctx->origin_w);
                    if (FAILED(nav_hr)) {
                        ctx->load_failed = 1;
                        snprintf(
                            ctx->load_err, sizeof(ctx->load_err),
                            "nav_retry_failed:0x%08lx",
                            (unsigned long)nav_hr);
                        if (ctx->self_test) {
                            finalize_self_test(ctx);
                        } else {
                            snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
                            ctx->return_code = X0X_WASM_ERR_LOAD_FAILED;
                            stop_host_loop(ctx);
                        }
                    }
                }
                return 0;
            }
        }
        return 0;
    }

    if (msg == WM_X0X_STOP) {
        if (ctx != NULL && !ctx->stopping) {
            ctx->return_code = X0X_WASM_OK;
            stop_host_loop(ctx);
        }
        return 0;
    }

    if (msg == WM_CLOSE) {
        if (ctx != NULL && !ctx->stopping) {
            ctx->return_code = X0X_WASM_OK;
            stop_host_loop(ctx);
        } else if (ctx == NULL) {
            KillTimer(hwnd, TIMER_DEADLINE);
            KillTimer(hwnd, TIMER_SELFTEST);
            KillTimer(hwnd, TIMER_NAV_RETRY);
            ShowWindow(hwnd, SW_HIDE);
            PostQuitMessage(0);
        }
        return 0;
    }

    if (msg == WM_DESTROY) {
        if (ctx != NULL) {
            ctx->hwnd = NULL;
            if (!ctx->stopping) {
                PostQuitMessage(0);
            }
        } else {
            PostQuitMessage(0);
        }
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

/* ========================================================================= */
/* Shared Win32 UDF WebView2 process inspection & teardown drain helpers     */
/* ========================================================================= */

typedef struct {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} X0xUnicodeString;

typedef LONG (WINAPI *PFN_NtQueryInformationProcess)(
    HANDLE ProcessHandle,
    ULONG ProcessInformationClass,
    PVOID ProcessInformation,
    ULONG ProcessInformationLength,
    PULONG ReturnLength);

#define X0X_PROC_CMDLINE_INFO_CLASS        60u
#define X0X_STATUS_INFO_LENGTH_MISMATCH    ((LONG)0xC0000004u)
#define X0X_STATUS_BUFFER_TOO_SMALL        ((LONG)0xC0000023u)
#define X0X_STATUS_PROCESS_IS_TERMINATING  ((LONG)0xC000010Au)
#define X0X_MAX_CMDLINE_QUERY_BYTES        262144u

static WCHAR wcs_ascii_lower(WCHAR c)
{
    return (c >= L'A' && c <= L'Z') ? (WCHAR)(c + (L'a' - L'A')) : c;
}

static int wcs_eq_ci(const WCHAR *a, const WCHAR *b)
{
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != L'\0' && *b != L'\0') {
        if (wcs_ascii_lower(*a) != wcs_ascii_lower(*b)) {
            return 0;
        }
        ++a;
        ++b;
    }
    return (*a == L'\0' && *b == L'\0') ? 1 : 0;
}

static int wcs_contains_ci(const WCHAR *haystack, size_t hay_len, const WCHAR *needle)
{
    if (haystack == NULL || needle == NULL) {
        return 0;
    }
    size_t nlen = wcslen(needle);
    if (nlen == 0u || nlen > hay_len) {
        return 0;
    }
    size_t limit = hay_len - nlen;
    for (size_t i = 0u; i <= limit; ++i) {
        size_t j = 0u;
        while (j < nlen && wcs_ascii_lower(haystack[i + j]) == wcs_ascii_lower(needle[j])) {
            ++j;
        }
        if (j == nlen) {
            return 1;
        }
    }
    return 0;
}

static void normalize_slashes_and_trim_w(WCHAR *path)
{
    if (path == NULL) {
        return;
    }
    size_t len = wcslen(path);
    for (size_t i = 0u; i < len; ++i) {
        if (path[i] == L'/') {
            path[i] = L'\\';
        }
    }
    while (len > 3u && path[len - 1u] == L'\\') {
        path[--len] = L'\0';
    }
}

static PFN_NtQueryInformationProcess resolve_nt_query_info_process(void)
{
    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    FARPROC pNtQuery = (hNtdll != NULL) ? GetProcAddress(hNtdll, "NtQueryInformationProcess") : NULL;
    if (pNtQuery == NULL) {
        return NULL;
    }
    PFN_NtQueryInformationProcess fn_nt_query = NULL;
    memcpy(&fn_nt_query, &pNtQuery, sizeof(fn_nt_query));
    return fn_nt_query;
}

typedef struct {
    WCHAR full_udf[X0X_MAX_PATH_WCHARS];
    WCHAR long_udf[X0X_MAX_PATH_WCHARS];
    WCHAR needle_bs[192];
    WCHAR needle_fs[192];
    const WCHAR *needles[4];
    size_t needle_count;
} X0xUdfMatchNeedles;

static void build_udf_match_needles(
    const WCHAR *udf_w,
    const WCHAR *uuid_w,
    X0xUdfMatchNeedles *out)
{
    memset(out, 0, sizeof(*out));
    if (udf_w != NULL && udf_w[0] != L'\0') {
        DWORD full_len = GetFullPathNameW(
            udf_w, (DWORD)(sizeof(out->full_udf) / sizeof(out->full_udf[0])), out->full_udf, NULL);
        if (full_len == 0u || full_len >= (DWORD)(sizeof(out->full_udf) / sizeof(out->full_udf[0]))) {
            size_t ulen = wcslen(udf_w);
            if (ulen < (sizeof(out->full_udf) / sizeof(out->full_udf[0]))) {
                memcpy(out->full_udf, udf_w, (ulen + 1u) * sizeof(WCHAR));
            }
        } else {
            out->full_udf[full_len] = L'\0';
        }
        normalize_slashes_and_trim_w(out->full_udf);

        if (out->full_udf[0] != L'\0') {
            DWORD long_len = GetLongPathNameW(
                out->full_udf, out->long_udf, (DWORD)(sizeof(out->long_udf) / sizeof(out->long_udf[0])));
            if (long_len > 0u && long_len < (DWORD)(sizeof(out->long_udf) / sizeof(out->long_udf[0]))) {
                out->long_udf[long_len] = L'\0';
                normalize_slashes_and_trim_w(out->long_udf);
                if (wcs_eq_ci(out->long_udf, out->full_udf)) {
                    out->long_udf[0] = L'\0';
                }
            } else {
                out->long_udf[0] = L'\0';
            }
        }
    }

    if (uuid_w != NULL && uuid_w[0] != L'\0') {
        static const WCHAR kPrefixBs[] = L"wasm-webview2\\";
        static const WCHAR kPrefixFs[] = L"wasm-webview2/";
        size_t pfx_len = (sizeof(kPrefixBs) / sizeof(kPrefixBs[0])) - 1u;
        size_t uuid_wlen = wcslen(uuid_w);
        if (pfx_len + uuid_wlen + 1u <= (sizeof(out->needle_bs) / sizeof(out->needle_bs[0]))) {
            memcpy(out->needle_bs, kPrefixBs, pfx_len * sizeof(WCHAR));
            memcpy(out->needle_bs + pfx_len, uuid_w, (uuid_wlen + 1u) * sizeof(WCHAR));
            memcpy(out->needle_fs, kPrefixFs, pfx_len * sizeof(WCHAR));
            memcpy(out->needle_fs + pfx_len, uuid_w, (uuid_wlen + 1u) * sizeof(WCHAR));
        }
    }

    if (out->full_udf[0] != L'\0') out->needles[out->needle_count++] = out->full_udf;
    if (out->long_udf[0] != L'\0') out->needles[out->needle_count++] = out->long_udf;
    if (out->needle_bs[0] != L'\0') out->needles[out->needle_count++] = out->needle_bs;
    if (out->needle_fs[0] != L'\0') out->needles[out->needle_count++] = out->needle_fs;
}

static void query_proc_cmdline_match(
    PFN_NtQueryInformationProcess fn_nt_query,
    HANDLE hProc,
    const WCHAR *const *needles,
    size_t needle_count,
    bool always_capture_snippet,
    bool *out_matched,
    bool *out_draining,
    bool *out_has_other_udf,
    char *out_snip,
    size_t out_snip_cap)
{
    *out_matched = false;
    *out_draining = false;
    if (out_has_other_udf != NULL) {
        *out_has_other_udf = false;
    }
    if (out_snip != NULL && out_snip_cap > 0u) {
        out_snip[0] = '\0';
    }

    uint64_t stack_buf[512]; /* 4096 bytes, 8-byte aligned */
    void *buf = stack_buf;
    void *heap_buf = NULL;
    ULONG cap = (ULONG)sizeof(stack_buf);
    ULONG ret_len = 0u;

    LONG status = fn_nt_query(hProc, X0X_PROC_CMDLINE_INFO_CLASS, buf, cap, &ret_len);
    if ((status == X0X_STATUS_INFO_LENGTH_MISMATCH || status == X0X_STATUS_BUFFER_TOO_SMALL)
        && ret_len > cap && ret_len <= X0X_MAX_CMDLINE_QUERY_BYTES) {
        heap_buf = calloc(1u, (size_t)ret_len);
        if (heap_buf != NULL) {
            buf = heap_buf;
            cap = ret_len;
            ret_len = 0u;
            status = fn_nt_query(hProc, X0X_PROC_CMDLINE_INFO_CLASS, buf, cap, &ret_len);
        }
    }

    if (status == X0X_STATUS_PROCESS_IS_TERMINATING) {
        *out_draining = true;
        free(heap_buf);
        return;
    }

    if (status >= 0 && (size_t)cap >= sizeof(X0xUnicodeString)) {
        X0xUnicodeString us;
        memcpy(&us, buf, sizeof(us));
        if (us.Buffer != NULL && us.Length > 0u && (us.Length % sizeof(WCHAR)) == 0u) {
            uintptr_t base_addr = (uintptr_t)buf;
            uintptr_t end_addr = base_addr + (uintptr_t)((ret_len > 0u && ret_len <= cap) ? ret_len : cap);
            uintptr_t str_addr = (uintptr_t)us.Buffer;
            size_t byte_len = (size_t)us.Length;
            if (str_addr >= base_addr + sizeof(X0xUnicodeString)
                && (str_addr % sizeof(WCHAR)) == 0u
                && str_addr <= end_addr
                && byte_len <= (size_t)(end_addr - str_addr)) {
                size_t wchars = byte_len / sizeof(WCHAR);
                const WCHAR *cmd_w = (const WCHAR *)us.Buffer;
                bool matched = false;
                for (size_t k = 0u; k < needle_count; ++k) {
                    if (needles[k] != NULL && needles[k][0] != L'\0'
                        && wcs_contains_ci(cmd_w, wchars, needles[k])) {
                        matched = true;
                        break;
                    }
                }
                *out_matched = matched;
                if (!matched && out_has_other_udf != NULL) {
                    if (wcs_contains_ci(cmd_w, wchars, L"--user-data-dir=")
                        || wcs_contains_ci(cmd_w, wchars, L"wasm-webview2\\")
                        || wcs_contains_ci(cmd_w, wchars, L"wasm-webview2/")) {
                        *out_has_other_udf = true;
                    }
                }
                if ((matched || always_capture_snippet) && out_snip != NULL && out_snip_cap > 0u) {
                    WCHAR snip_w[84];
                    size_t copy_w = (wchars > 80u) ? 80u : wchars;
                    memcpy(snip_w, cmd_w, copy_w * sizeof(WCHAR));
                    snip_w[copy_w] = L'\0';
                    (void)wide_to_utf8_buf(snip_w, out_snip, out_snip_cap);
                }
            }
        }
    }

    free(heap_buf);
}

static void inspect_webview2_proc_entry(
    PFN_NtQueryInformationProcess fn_nt_query,
    const PROCESSENTRY32W *pe,
    DWORD self_pid,
    uint64_t expected_web_pid,
    const X0xUdfMatchNeedles *needles,
    bool require_sync,
    bool capture_expected_snippet,
    bool *out_matched,
    bool *out_draining,
    bool *out_is_child_of_expected,
    HANDLE *out_sync_handle,
    char *out_snip,
    size_t out_snip_cap)
{
    *out_matched = false;
    *out_draining = false;
    if (out_is_child_of_expected != NULL) {
        *out_is_child_of_expected = false;
    }
    if (out_sync_handle != NULL) {
        *out_sync_handle = NULL;
    }
    if (out_snip != NULL && out_snip_cap > 0u) {
        out_snip[0] = '\0';
    }
    if (pe == NULL || pe->th32ProcessID == self_pid || pe->th32ProcessID == 0u) {
        return;
    }
    if (wcs_eq_ci(pe->szExeFile, L"msedgewebview2.exe") == 0) {
        return;
    }

    bool is_expected_pid = (expected_web_pid != 0ull
                            && (uint64_t)pe->th32ProcessID == expected_web_pid);
    bool is_child_of_expected = (expected_web_pid != 0ull
                                 && (uint64_t)pe->th32ParentProcessID == expected_web_pid);
    if (out_is_child_of_expected != NULL) {
        *out_is_child_of_expected = is_child_of_expected;
    }

    bool cmd_matched = false;
    bool proc_draining = false;
    bool has_other_udf = false;

    bool has_sync = true;
    HANDLE hProc = OpenProcess(
        PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
        FALSE,
        pe->th32ProcessID);
    if (hProc == NULL) {
        has_sync = false;
        if (require_sync) {
            return;
        }
        hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe->th32ProcessID);
    }
    if (hProc != NULL) {
        if (has_sync && WaitForSingleObject(hProc, 0u) == WAIT_OBJECT_0) {
            CloseHandle(hProc);
            return;
        }
        query_proc_cmdline_match(
            fn_nt_query,
            hProc,
            needles->needles,
            needles->needle_count,
            capture_expected_snippet && (is_expected_pid || is_child_of_expected),
            &cmd_matched,
            &proc_draining,
            &has_other_udf,
            out_snip,
            out_snip_cap);
        if ((is_expected_pid || is_child_of_expected) && has_other_udf) {
            CloseHandle(hProc);
            return;
        }
    }

    bool matched = (is_expected_pid || is_child_of_expected || cmd_matched);
    *out_matched = matched;
    *out_draining = proc_draining;
    if (hProc != NULL) {
        if (matched && has_sync && out_sync_handle != NULL) {
            *out_sync_handle = hProc;
        } else {
            CloseHandle(hProc);
        }
    }
}

/* Event-driven kernel wait for any surviving msedgewebview2.exe child processes
 * bound to our isolated UDF (e.g. out-of-process StorageService utility process
 * flushing LevelDB) before returning and closing g_process_job. */
static void drain_udf_webview2_processes(
    const WCHAR *udf_w,
    const char *uuid_utf8,
    DWORD browser_pid,
    ULONGLONG deadline)
{
    if (udf_w == NULL || udf_w[0] == L'\0' || remaining_ms_until(deadline) == 0u) {
        return;
    }
    PFN_NtQueryInformationProcess fn_nt_query = resolve_nt_query_info_process();
    if (fn_nt_query == NULL) {
        return;
    }

    WCHAR uuid_w[128];
    uuid_w[0] = L'\0';
    if (uuid_utf8 != NULL && uuid_utf8[0] != '\0') {
        (void)utf8_to_wide_buf(uuid_utf8, uuid_w, sizeof(uuid_w) / sizeof(uuid_w[0]));
    }

    X0xUdfMatchNeedles needles;
    build_udf_match_needles(udf_w, uuid_w, &needles);
    DWORD self_pid = GetCurrentProcessId();

    for (;;) {
        DWORD rem = remaining_ms_until(deadline);
        if (rem == 0u) {
            break;
        }
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0u);
        if (snap == INVALID_HANDLE_VALUE) {
            break;
        }

        HANDLE wait_handles[MAXIMUM_WAIT_OBJECTS];
        DWORD wait_count = 0u;
        bool truncated = false;

        PROCESSENTRY32W pe;
        memset(&pe, 0, sizeof(pe));
        pe.dwSize = (DWORD)sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                bool matched = false;
                bool proc_draining = false;
                HANDLE hSync = NULL;
                inspect_webview2_proc_entry(
                    fn_nt_query,
                    &pe,
                    self_pid,
                    (uint64_t)browser_pid,
                    &needles,
                    true,
                    false,
                    &matched,
                    &proc_draining,
                    NULL,
                    &hSync,
                    NULL,
                    0u);
                if (matched && hSync != NULL) {
                    if (wait_count < MAXIMUM_WAIT_OBJECTS) {
                        wait_handles[wait_count++] = hSync;
                    } else {
                        CloseHandle(hSync);
                        truncated = true;
                    }
                } else if (hSync != NULL) {
                    CloseHandle(hSync);
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);

        if (wait_count == 0u) {
            break;
        }

        rem = remaining_ms_until(deadline);
        DWORD wait_rc = (rem > 0u)
            ? WaitForMultipleObjects(wait_count, wait_handles, TRUE, rem)
            : WAIT_TIMEOUT;
        for (DWORD i = 0u; i < wait_count; ++i) {
            CloseHandle(wait_handles[i]);
        }
        if (wait_rc != WAIT_OBJECT_0 || !truncated) {
            break;
        }
    }
}

/* ========================================================================= */
/* Public ABI: Run Windows WebView2 host                                     */
/* ========================================================================= */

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
    ULONGLONG start_tick = GetTickCount64();

    if (report_written_ptr != NULL && report_written_len >= 1u) {
        report_written_ptr[0] = 0u;
    }

    if (origin_ptr == NULL || origin_len == 0u || origin_len >= 120u
        || label_ptr == NULL || label_len != 52u
        || port == 0u
        || ant_id_ptr == NULL || ant_id_len != 64u) {
        write_buf("invalid arguments to x0x_wasm_host_run", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }

    /* Validate origin matches expected label/port before loading WebView2. */
    if (x0x_wasm_host_check_navigation(
            label_ptr, label_len, port,
            origin_ptr, origin_len,
            1u, 0u, 0u, 0u) != X0X_WASM_NAV_ALLOW) {
        write_buf("origin failed strict validation", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }

    /* Load WebView2Loader.dll once from <exe_dir>, probe runtime version >= 134,
     * and reuse the loaded DLL handle for CreateCoreWebView2EnvironmentWithOptions. */
    X0xWebView2Loader loader;
    char loader_diag[320];
    if (!load_webview2_loader(&loader, loader_diag, sizeof(loader_diag))) {
        write_buf(loader_diag, report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_UNSUPPORTED;
    }
    uint32_t maj = 0u, min = 0u, pat = 0u;
    if (!query_webview2_version(&loader, &maj, &min, &pat, loader_diag, sizeof(loader_diag))) {
        unload_webview2_loader(&loader);
        write_buf(loader_diag, report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_UNSUPPORTED;
    }

    /* Derive deterministic RFC 4122 v5-style UUID from canonical ant_id. */
    uint8_t uuid_bytes[16];
    uint8_t uuid_str_buf[40];
    uint64_t uuid_str_len = 0u;
    if (x0x_wasm_host_derive_store_uuid(
            ant_id_ptr, ant_id_len,
            uuid_bytes, sizeof(uuid_bytes),
            uuid_str_buf, sizeof(uuid_str_buf),
            &uuid_str_len, 1u) != X0X_WASM_OK || uuid_str_len != 36u) {
        unload_webview2_loader(&loader);
        write_buf("failed to derive deterministic store UUID from ant_id", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }
    uuid_str_buf[36] = '\0';

    /* Initialize host context and validate UTF-16 origin BEFORE job assignment. */
    X0xHostContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.start_tick = start_tick;
    memcpy(ctx.origin, origin_ptr, origin_len);
    ctx.origin[origin_len] = '\0';
    if (!utf8_to_wide_buf(ctx.origin, ctx.origin_w, sizeof(ctx.origin_w) / sizeof(ctx.origin_w[0]))) {
        unload_webview2_loader(&loader);
        write_buf("failed to convert origin URL to UTF-16", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }

    /* Prepare and verify reparse-free per-ant_id userDataFolder. */
    X0xStorePaths store_paths;
    if (!build_store_paths((const char *)uuid_str_buf, &store_paths)) {
        unload_webview2_loader(&loader);
        write_buf("failed to resolve LOCALAPPDATA path for WebView2 userDataFolder", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    char store_err[256];
    if (!ensure_store_dirs(&store_paths, store_err, sizeof(store_err))) {
        unload_webview2_loader(&loader);
        write_buf(store_err, report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }

    /* Assign current process to a process-lifetime kill-on-close Job Object so child
     * msedgewebview2.exe processes never outlive this helper (never closed early). */
    DWORD job_err = ERROR_SUCCESS;
    if (!ensure_process_job_object(&job_err)) {
        unload_webview2_loader(&loader);
        char job_msg[192];
        snprintf(
            job_msg, sizeof(job_msg),
            "failed to assign process to kill-on-close Win32 Job Object (winerr=%lu)",
            (unsigned long)job_err);
        write_buf(job_msg, report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }
    ctx.job_assigned = 1;

    memcpy(ctx.expected_store_dir, store_paths.dir_store, sizeof(ctx.expected_store_dir));
    memcpy(ctx.label, label_ptr, label_len);
    ctx.label[label_len] = '\0';
    snprintf(ctx.expected_host, sizeof(ctx.expected_host), "%s.localhost", ctx.label);
    ctx.port = port;
    memcpy(ctx.ant_id, ant_id_ptr, ant_id_len);
    ctx.ant_id[ant_id_len] = '\0';
    memcpy(ctx.uuid_str, uuid_str_buf, 37u);
    ctx.wv2_major = maj;
    ctx.wv2_minor = min;
    ctx.wv2_patch = pat;
    ctx.flags = flags;
    ctx.self_test = (flags & X0X_WASM_FLAG_SELF_TEST) ? 1 : 0;
    ctx.allow_camera = (flags & X0X_WASM_FLAG_ALLOW_CAMERA) ? 1 : 0;
    ctx.allow_microphone = (flags & X0X_WASM_FLAG_ALLOW_MICROPHONE) ? 1 : 0;
    ctx.allow_about_blank = 1;
    ctx.store_id_match = 0;
    ctx.timeout_ms = timeout_ms;
    if (ctx.self_test) {
        if (ctx.timeout_ms == 0u) {
            ctx.timeout_ms = 12000u;
        } else if (ctx.timeout_ms > 25000u) {
            ctx.timeout_ms = 25000u;
        }
    }
    ctx.stage = ctx.self_test ? ST_WAIT_LOAD : ST_IDLE;
    ctx.return_code = X0X_WASM_OK;

    int fail_code = X0X_WASM_OK;
    const char *fail_msg = NULL;
    bool com_inited = false;
    bool env_create_called = false;
    HANDLE hStdinThread = NULL;
    X0xStdinWatcherState *stdin_state = NULL;

    HRESULT com_hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (SUCCEEDED(com_hr)) {
        com_inited = true;
    } else {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "CoInitializeEx(COINIT_APARTMENTTHREADED) failed (WebView2 requires STA)";
        goto cleanup;
    }

    ctx.slot = slot_create(&ctx);
    if (ctx.slot == NULL) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "failed to allocate WebView2 host context slot";
        goto cleanup;
    }

    HINSTANCE hInst = GetModuleHandleW(NULL);
    static const WCHAR kWndClass[] = L"X0xWasmHostWindowClass";
    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = host_wnd_proc;
    wc.hInstance = hInst;
    wc.lpszClassName = kWndClass;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "RegisterClassExW failed for WebView2 host window";
        goto cleanup;
    }

    DWORD ex_style = 0u;
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (ctx.self_test) {
        ex_style = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        style = WS_POPUP;
    } else if ((flags & X0X_WASM_FLAG_HEADLESS) != 0u) {
        ex_style = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        style = WS_POPUP;
    }

    int win_x = (style == WS_POPUP) ? 0 : CW_USEDEFAULT;
    int win_y = (style == WS_POPUP) ? 0 : CW_USEDEFAULT;

    HWND hwnd = CreateWindowExW(
        ex_style,
        kWndClass,
        L"x0x Wasm App",
        style,
        win_x, win_y,
        800, 600,
        NULL, NULL, hInst, &ctx);
    if (hwnd == NULL) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "CreateWindowExW failed for WebView2 host window";
        goto cleanup;
    }
    ctx.hwnd = hwnd;

    if (ctx.self_test) {
        SetLayeredWindowAttributes(hwnd, 0, 3, LWA_ALPHA);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    } else if ((flags & X0X_WASM_FLAG_HEADLESS) == 0u) {
        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);
    }

    /* Create isolated WebView2 environment bound strictly to store_paths.dir_store */
    X0xEnvCompletedHandler *h_env = (X0xEnvCompletedHandler *)calloc(1u, sizeof(X0xEnvCompletedHandler));
    if (h_env == NULL) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "out of memory allocating WebView2 environment handler";
        goto cleanup;
    }
    h_env->iface.lpVtbl = &g_env_comp_vtbl;
    h_env->ref_count = 1;
    h_env->slot = ctx.slot;
    slot_retain(ctx.slot);

    env_create_called = true;
    HRESULT env_hr = loader.create_env(NULL, store_paths.dir_store, NULL, &h_env->iface);
    ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler_Release(&h_env->iface);
    if (FAILED(env_hr)) {
        snprintf(ctx.report, sizeof(ctx.report), "CreateCoreWebView2EnvironmentWithOptions failed (hr=0x%08lX)", (unsigned long)env_hr);
        ctx.return_code = X0X_WASM_ERR_STORE_FAILED;
        goto cleanup;
    }
    if (ctx.stopping) {
        goto cleanup;
    }

    /* Start stdin watcher in normal mode (exits cleanly on stdin EOF or QUIT/SHUTDOWN). */
    if (!ctx.self_test) {
        stdin_state = (X0xStdinWatcherState *)calloc(1u, sizeof(X0xStdinWatcherState));
        if (stdin_state == NULL) {
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "failed to allocate stdin watcher state";
            goto cleanup;
        }
        stdin_state->ref_count = 2; /* 1 for main thread, 1 for watcher thread */
        stdin_state->stopping = 0;
        stdin_state->hwnd = hwnd;
        ctx.stdin_state = stdin_state;

        hStdinThread = CreateThread(NULL, 0u, stdin_watcher_thread, stdin_state, 0u, NULL);
        if (hStdinThread == NULL) {
            ctx.stdin_state = NULL;
            stdin_state_release(stdin_state);
            stdin_state_release(stdin_state);
            stdin_state = NULL;
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "failed to start stdin lifecycle watcher thread";
            goto cleanup;
        }

        if (!ctx.stopping) {
            fprintf(stdout, "WASM_HOST_READY uuid=%s origin=%s\n", ctx.uuid_str, ctx.origin);
            fflush(stdout);
        }
    }

    if (ctx.timeout_ms > 0u) {
        ULONGLONG elapsed_ms = GetTickCount64() - start_tick;
        UINT remaining_ms = 10u;
        if (elapsed_ms < (ULONGLONG)ctx.timeout_ms) {
            ULONGLONG rem = (ULONGLONG)ctx.timeout_ms - elapsed_ms;
            if (rem > 10ull) {
                remaining_ms = (rem > (ULONGLONG)UINT_MAX) ? UINT_MAX : (UINT)rem;
            }
        }
        SetTimer(hwnd, TIMER_DEADLINE, remaining_ms, NULL);
    }

    /* Run Win32 STA message loop until window closes, stdin EOF/QUIT, or self-test ends. */
    MSG msg;
    while (!ctx.stopping && GetMessageW(&msg, NULL, 0u, 0u) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        if (ctx.stopping) {
            break;
        }
    }

cleanup:
    ctx.stopping = 1;
    ULONGLONG cleanup_start = GetTickCount64();
    if (ctx.hwnd != NULL) {
        KillTimer(ctx.hwnd, TIMER_DEADLINE);
        KillTimer(ctx.hwnd, TIMER_SELFTEST);
        KillTimer(ctx.hwnd, TIMER_NAV_RETRY);
        ShowWindow(ctx.hwnd, SW_HIDE);
    }

    if (stdin_state != NULL) {
        InterlockedExchange(&stdin_state->stopping, 1);
    }
    if (hStdinThread != NULL) {
        for (int attempt = 0; attempt < 10; ++attempt) {
            (void)CancelSynchronousIo(hStdinThread);
            if (WaitForSingleObject(hStdinThread, 50u) != WAIT_TIMEOUT) {
                break;
            }
        }
        CloseHandle(hStdinThread);
        hStdinThread = NULL;
    }
    if (stdin_state != NULL) {
        ctx.stdin_state = NULL;
        stdin_state_release(stdin_state);
        stdin_state = NULL;
    }

    /* Drain any stray WM_QUIT messages from the STA thread queue before issuing
     * COM teardown calls (ExecuteScript, TrySuspend, Controller::Close), since
     * a pending WM_QUIT can prematurely abort ole32's internal STA modal loop
     * during synchronous cross-process RPC to msedgewebview2.exe. */
    {
        MSG quit_msg;
        while (PeekMessageW(&quit_msg, NULL, WM_QUIT, WM_QUIT, PM_REMOVE)) {
            /* discard */
        }
    }

    bool had_browser = (ctx.controller != NULL || ctx.browser_proc != NULL);
    bool clean_teardown = (fail_msg == NULL
                           && !ctx.timed_out
                           && !ctx.load_failed
                           && !ctx.renderer_crashed
                           && (ctx.return_code == X0X_WASM_OK
                               || (ctx.self_test && ctx.return_code == X0X_WASM_ERR_SELF_TEST_FAILED)));

    /* Sever slot->ctx before any teardown barriers, closing controller, or
     * detaching handlers so no late/queued COM callback can mutate ctx or log
     * veto failures during teardown. Teardown barrier handlers and
     * X0xBrowserProcessExitedHandler use their own retained signals. */
    if (ctx.slot != NULL) {
        ctx.slot->ctx = NULL;
    }

    /* Compute single overall graceful teardown budget anchored to cleanup_start
     * (so stdin-watcher join time is accounted for) and shared across pre-Close
     * storage barriers, BrowserProcessExited, browser_proc exit, and surviving
     * UDF child process drain. With up to 250 ms post-event browser_proc handle
     * drain (normal mode) and 200 ms fallback TerminateProcess wait, bounded
     * worst-case cleanup is <= 3950 ms inside the parent's 4500 ms
     * WINDOWS_HOST_GRACEFUL_SHUTDOWN_MS window. */
    DWORD graceful_wait_ms = 350u;
    if (clean_teardown) {
        graceful_wait_ms = 3500u;
        if (ctx.timeout_ms > 0u) {
            ULONGLONG elapsed_ms = cleanup_start - start_tick;
            ULONGLONG cap_end_ms = (ULONGLONG)ctx.timeout_ms + 750ull;
            if (elapsed_ms >= cap_end_ms) {
                graceful_wait_ms = 350u;
            } else {
                ULONGLONG budget_ms = cap_end_ms - elapsed_ms;
                if (budget_ms < 350ull) {
                    graceful_wait_ms = 350u;
                } else if (budget_ms < 3500ull) {
                    graceful_wait_ms = (DWORD)budget_ms;
                } else {
                    graceful_wait_ms = 3500u;
                }
            }
        }
    }
    ULONGLONG teardown_deadline = cleanup_start + (ULONGLONG)graceful_wait_ms;

    /* Pre-Close renderer-to-StorageService synchronization barrier on clean exit:
     * Step A: ExecuteScript("void 0") ensures any active JS turn finishes and
     *         queues its async StorageArea::Put IPC.
     * Step B: put_IsVisible(FALSE) + ICoreWebView2_3::TrySuspend triggers
     *         Chromium's WebContents::SetPageFrozen(true) to flush DOMStorage
     *         to StorageService before Controller::Close tears down the host. */
    if (clean_teardown && ctx.webview != NULL && ctx.controller != NULL) {
        DWORD step_a_rem = remaining_ms_until(teardown_deadline);
        if (step_a_rem > 0u) {
            DWORD step_a_ms = (step_a_rem > 400u) ? 400u : step_a_rem;
            teardown_barrier_execute_script(ctx.webview, step_a_ms);
        }
        (void)ICoreWebView2Controller_put_IsVisible(ctx.controller, FALSE);
        DWORD step_b_rem = remaining_ms_until(teardown_deadline);
        if (step_b_rem > 0u) {
            DWORD step_b_ms = (step_b_rem > 800u) ? 800u : step_b_rem;
            teardown_barrier_try_suspend(ctx.webview, step_b_ms);
        }
    }

    /* Step C: Close and release the controller BEFORE detaching WebView event
     * handlers (fail-closed teardown), while keeping env/env5/hwnd alive so
     * WebView2 delivers BrowserProcessExited on the STA thread once Chromium
     * finishes flushing isolated storage to disk. */
    if (ctx.controller != NULL) {
        ICoreWebView2Controller *ctrl = ctx.controller;
        ctx.controller = NULL;
        (void)ICoreWebView2Controller_Close(ctrl);
        ICoreWebView2Controller_Release(ctrl);
    }
    if (ctx.webview27 != NULL) {
        if (ctx.has_tok_screen_cap) {
            (void)ICoreWebView2_27_remove_ScreenCaptureStarting(ctx.webview27, ctx.tok_screen_cap);
        }
        ICoreWebView2_27_Release(ctx.webview27);
        ctx.webview27 = NULL;
    }
    if (ctx.webview4 != NULL) {
        if (ctx.has_tok_download) {
            (void)ICoreWebView2_4_remove_DownloadStarting(ctx.webview4, ctx.tok_download);
        }
        ICoreWebView2_4_Release(ctx.webview4);
        ctx.webview4 = NULL;
    }
    if (ctx.webview != NULL) {
        if (ctx.has_tok_nav_start) (void)ICoreWebView2_remove_NavigationStarting(ctx.webview, ctx.tok_nav_start);
        if (ctx.has_tok_frame_nav_start) (void)ICoreWebView2_remove_FrameNavigationStarting(ctx.webview, ctx.tok_frame_nav_start);
        if (ctx.has_tok_nav_complete) (void)ICoreWebView2_remove_NavigationCompleted(ctx.webview, ctx.tok_nav_complete);
        if (ctx.has_tok_new_window) (void)ICoreWebView2_remove_NewWindowRequested(ctx.webview, ctx.tok_new_window);
        if (ctx.has_tok_perm) (void)ICoreWebView2_remove_PermissionRequested(ctx.webview, ctx.tok_perm);
        if (ctx.has_tok_proc_failed) (void)ICoreWebView2_remove_ProcessFailed(ctx.webview, ctx.tok_proc_failed);
        ICoreWebView2_Release(ctx.webview);
        ctx.webview = NULL;
    }

    /* Pump the STA loop while waiting for BrowserProcessExited (or browser_proc
     * fallback) so Chromium flushes isolated localStorage cleanly before exit. */
    if (had_browser) {
        HANDLE wait_h = (ctx.has_tok_browser_exited
                         && ctx.browser_exit_signal != NULL
                         && ctx.browser_exit_signal->event != NULL)
            ? ctx.browser_exit_signal->event
            : ctx.browser_proc;
        DWORD wait_ms = remaining_ms_until(teardown_deadline);
        bool exited_cleanly = (wait_h == NULL)
            ? true
            : ((wait_ms > 0u)
                ? pump_sta_wait_handle(wait_h, wait_ms)
                : (WaitForSingleObject(wait_h, 0u) == WAIT_OBJECT_0));
        if (exited_cleanly && ctx.browser_proc != NULL && wait_h != ctx.browser_proc) {
            DWORD proc_rem = remaining_ms_until(teardown_deadline);
            /* In normal mode (ctx.timeout_ms == 0), allow up to 250 ms after
             * BrowserProcessExited for the kernel process handle to signal so we
             * don't unnecessarily TerminateProcess an already-exiting browser.
             * Under explicit --timeout-ms, stay strictly inside teardown_deadline. */
            if (clean_teardown && ctx.timeout_ms == 0u && proc_rem < 250u) {
                proc_rem = 250u;
            }
            if (proc_rem > 0u) {
                (void)pump_sta_wait_handle(ctx.browser_proc, proc_rem);
            }
        }
        if (ctx.browser_proc != NULL) {
            if (WaitForSingleObject(ctx.browser_proc, 0u) == WAIT_TIMEOUT) {
                fprintf(
                    stderr,
                    "WASM_HOST_TEARDOWN_FORCED_TERMINATE uuid=%s pid=%lu\n",
                    ctx.uuid_str,
                    (unsigned long)ctx.browser_pid);
                fflush(stderr);
                (void)TerminateProcess(ctx.browser_proc, 0u);
                (void)WaitForSingleObject(ctx.browser_proc, 200u);
            }
        }
    }

    if (ctx.env5 != NULL) {
        if (ctx.has_tok_browser_exited) {
            (void)ICoreWebView2Environment5_remove_BrowserProcessExited(ctx.env5, ctx.tok_browser_exited);
        }
        ICoreWebView2Environment5_Release(ctx.env5);
        ctx.env5 = NULL;
    }
    if (ctx.env != NULL) {
        ICoreWebView2Environment_Release(ctx.env);
        ctx.env = NULL;
    }
    if (ctx.hwnd != NULL) {
        DestroyWindow(ctx.hwnd);
        ctx.hwnd = NULL;
    }
    if (ctx.slot != NULL) {
        slot_release(ctx.slot);
        ctx.slot = NULL;
    }

    /* Wait for surviving msedgewebview2.exe child processes bound to our UDF
     * (such as out-of-process StorageService utility processes flushing LevelDB)
     * BEFORE closing ctx.browser_proc (preserving PID uniqueness) and BEFORE
     * returning to close g_process_job (JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE). */
    if (had_browser && clean_teardown && remaining_ms_until(teardown_deadline) > 0u) {
        drain_udf_webview2_processes(
            store_paths.dir_store,
            ctx.uuid_str,
            (DWORD)ctx.browser_pid,
            teardown_deadline);
    }

    if (ctx.browser_proc != NULL) {
        CloseHandle(ctx.browser_proc);
        ctx.browser_proc = NULL;
    }
    if (ctx.browser_exit_signal != NULL) {
        browser_exit_signal_release(ctx.browser_exit_signal);
        ctx.browser_exit_signal = NULL;
    }

    if (com_inited) {
        CoUninitialize();
    }
    /* Pin WebView2Loader.dll once async CreateCoreWebView2EnvironmentWithOptions
     * has been invoked to avoid loader-lock stalls or UAF during early EOF or
     * timeout teardown; the helper process exits immediately afterward. */
    if (!env_create_called) {
        unload_webview2_loader(&loader);
    }

    if (fail_msg != NULL) {
        write_buf(fail_msg, report_ptr, report_len, report_written_ptr, report_written_len);
        return fail_code;
    }
    if (ctx.report[0] == '\0') {
        snprintf(ctx.report, sizeof(ctx.report), "WASM_HOST_EXITED uuid=%s code=%d", ctx.uuid_str, ctx.return_code);
    }
    write_buf(ctx.report, report_ptr, report_len, report_written_ptr, report_written_len);
    return ctx.return_code;
}

/* ========================================================================= */
/* Public ABI: Native Win32 orphan WebView2 process verifier (Issue #4b)     */
/* ========================================================================= */

int32_t x0x_wasm_host_wait_no_orphans(
    const uint8_t *udf_dir_ptr, size_t udf_dir_len,
    const uint8_t *store_uuid_ptr, size_t store_uuid_len,
    uint64_t expected_web_pid,
    uint32_t timeout_ms,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    if (diag_written_ptr != NULL && diag_written_len >= 1u) {
        diag_written_ptr[0] = 0u;
    }

    if (udf_dir_ptr == NULL || udf_dir_len == 0u || udf_dir_len >= 4096u
        || store_uuid_ptr == NULL || store_uuid_len == 0u || store_uuid_len >= 128u
        || memchr(udf_dir_ptr, 0, udf_dir_len) != NULL
        || memchr(store_uuid_ptr, 0, store_uuid_len) != NULL) {
        write_buf("invalid arguments to x0x_wasm_host_wait_no_orphans", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }

    char udf_utf8[4096];
    char uuid_utf8[128];
    memcpy(udf_utf8, udf_dir_ptr, udf_dir_len);
    udf_utf8[udf_dir_len] = '\0';
    memcpy(uuid_utf8, store_uuid_ptr, store_uuid_len);
    uuid_utf8[store_uuid_len] = '\0';

    WCHAR udf_w[X0X_MAX_PATH_WCHARS];
    WCHAR uuid_w[128];
    if (!utf8_to_wide_buf(udf_utf8, udf_w, sizeof(udf_w) / sizeof(udf_w[0]))
        || !utf8_to_wide_buf(uuid_utf8, uuid_w, sizeof(uuid_w) / sizeof(uuid_w[0]))) {
        write_buf("failed to decode UTF-8 arguments for orphan check", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }

    PFN_NtQueryInformationProcess fn_nt_query = resolve_nt_query_info_process();
    if (fn_nt_query == NULL) {
        write_buf("failed to resolve ntdll!NtQueryInformationProcess", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }

    X0xUdfMatchNeedles needles;
    build_udf_match_needles(udf_w, uuid_w, &needles);

    DWORD self_pid = GetCurrentProcessId();
    ULONGLONG start_tick = GetTickCount64();

    for (;;) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0u);
        if (snap == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            char emsg[160];
            snprintf(emsg, sizeof(emsg), "CreateToolhelp32Snapshot failed (winerr=%lu)", (unsigned long)e);
            write_buf(emsg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WASM_ERR_INTERNAL;
        }

        bool found_orphan = false;
        bool saw_draining = false;
        DWORD orphan_pid = 0u;
        DWORD draining_pid = 0u;
        DWORD draining_ppid = 0u;
        char orphan_cmd[256];
        orphan_cmd[0] = '\0';

        PROCESSENTRY32W pe;
        memset(&pe, 0, sizeof(pe));
        pe.dwSize = (DWORD)sizeof(pe);
        if (!Process32FirstW(snap, &pe)) {
            DWORD e = GetLastError();
            CloseHandle(snap);
            char emsg[160];
            snprintf(emsg, sizeof(emsg), "Process32FirstW failed (winerr=%lu)", (unsigned long)e);
            write_buf(emsg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WASM_ERR_INTERNAL;
        }

        do {
            bool matched = false;
            bool proc_draining = false;
            bool is_child_of_expected = false;
            char cmd_snip[256];
            cmd_snip[0] = '\0';

            inspect_webview2_proc_entry(
                fn_nt_query,
                &pe,
                self_pid,
                expected_web_pid,
                &needles,
                false,
                true,
                &matched,
                &proc_draining,
                &is_child_of_expected,
                NULL,
                cmd_snip,
                sizeof(cmd_snip));

            if (matched) {
                found_orphan = true;
                orphan_pid = pe.th32ProcessID;
                if (cmd_snip[0] != '\0') {
                    sanitize_token(cmd_snip, orphan_cmd, sizeof(orphan_cmd));
                } else if (is_child_of_expected) {
                    snprintf(orphan_cmd, sizeof(orphan_cmd), "child_of_expected_web_pid");
                } else {
                    char exe_utf8[128];
                    if (wide_to_utf8_buf(pe.szExeFile, exe_utf8, sizeof(exe_utf8))
                        && exe_utf8[0] != '\0') {
                        sanitize_token(exe_utf8, orphan_cmd, sizeof(orphan_cmd));
                    } else {
                        snprintf(orphan_cmd, sizeof(orphan_cmd), "expected_web_pid");
                    }
                }
                break;
            }
            if (proc_draining) {
                if (!saw_draining) {
                    draining_pid = pe.th32ProcessID;
                    draining_ppid = pe.th32ParentProcessID;
                }
                saw_draining = true;
            }
        } while (Process32NextW(snap, &pe));
        CloseHandle(snap);

        if (!found_orphan && !saw_draining) {
            write_buf("ok", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WASM_OK;
        }

        if ((GetTickCount64() - start_tick) >= (ULONGLONG)timeout_ms) {
            char msg[384];
            if (found_orphan) {
                snprintf(
                    msg, sizeof(msg),
                    "ORPHAN pid=%lu cmd=%s",
                    (unsigned long)orphan_pid,
                    orphan_cmd[0] != '\0' ? orphan_cmd : "unknown");
            } else {
                snprintf(
                    msg, sizeof(msg),
                    "DRAINING_WEBVIEW2_TIMEOUT pid=%lu ppid=%lu",
                    (unsigned long)draining_pid,
                    (unsigned long)draining_ppid);
            }
            write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WASM_ERR_TIMEOUT;
        }

        Sleep(50u);
    }
}
