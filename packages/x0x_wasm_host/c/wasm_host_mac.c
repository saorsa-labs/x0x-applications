/* Plain C11 runtime-probed macOS WKWebView host shim (`packages/x0x_wasm_host`).
 *
 * Design invariants (WASM-IN-APP-SPEC D1-D5, D9):
 * - Plain C11 (not Objective-C / .m).
 * - Zero link-time dependency on WebKit.framework or AppKit.framework.
 *   Loads Foundation, AppKit, and WebKit at runtime via `dlopen` and invokes
 *   all methods through `libobjc` (`objc_getClass`, `sel_registerName`,
 *   strictly typed `objc_msgSend` function pointer casts, and runtime delegate
 *   classes created via `objc_allocateClassPair` + `class_addMethod`).
 * - Zero calls to `objc_msgSend_stret` (no struct-returning ObjC methods are
 *   invoked; OS version is read via `sysctlbyname("kern.osproductversion")`).
 * - Runtime probe succeeds ONLY when macOS >= 14.0, WebKit/AppKit load,
 *   `WKWebView` exists, and `WKWebsiteDataStore` responds to class selector
 *   `+dataStoreForIdentifier:`.
 * - Isolated per-`ant_id` persistent storage ONLY via
 *   `+[WKWebsiteDataStore dataStoreForIdentifier:]` using the deterministic
 *   RFC 4122 v5-style UUID from `x0x_wasm_host_derive_store_uuid`. NEVER falls
 *   back to `defaultDataStore` or `nonPersistentDataStore`.
 * - Navigation, download, popup, and media permission policies delegate
 *   directly to the shared C11 checkers in `wasm_host_policy.c`.
 * - Deny-by-default permissions on WKUIDelegate:
 *   - `webView:requestMediaCapturePermissionForOrigin:initiatedByFrame:type:decisionHandler:`
 *     (macOS 12+ public): grants ONLY on exact origin + explicit flag(s); else Deny.
 *   - `webView:requestGeolocationPermissionForOrigin:initiatedByFrame:decisionHandler:`
 *     (macOS 27+ public): ALWAYS Deny.
 *   - `webView:requestDeviceOrientationAndMotionPermissionForOrigin:initiatedByFrame:decisionHandler:`
 *     (iOS-only in SDK; registered defensively): ALWAYS Deny.
 *   - Screen capture (`getDisplayMedia`): denied natively via
 *     `WKPreferences._setScreenCaptureEnabled:NO` (requiring both setter and
 *     `_screenCaptureEnabled` getter and failing closed before creating the
 *     `WKWebView` in both normal and self-test launches if missing or non-zero)
 *     and `WKUIDelegatePrivate._webView:requestDisplayCapturePermissionForOrigin:initiatedByFrame:withSystemAudio:decisionHandler:`
 *     (plus 4-arg fallback) returning `WKDisplayCapturePermissionDecisionDeny` (`0`),
 *     backed by a mandatory document-start `WKUserScript` defence-in-depth patch.
 *   - Notifications: no public macOS `WKUIDelegate` grant path; denied by default.
 * - Process-local `*.localhost` host mapping on macOS 14+:
 *   macOS 15's system resolver (`mDNSResponder`) does not synthesize loopback
 *   records for arbitrary `*.localhost` subdomains (returning `NSURLErrorDomain -1003`).
 *   Using only public macOS 14+ APIs (`WKWebsiteDataStore.proxyConfigurations` and
 *   `dlopen`'d `Network.framework` `nw_proxy_config_create_socksv5` with
 *   `nw_proxy_config_add_match_domain` scoped strictly to `<52-char-label>.localhost`,
 *   `nw_proxy_config_set_failover_allowed(false)`, and per-launch `arc4random_buf`
 *   RFC 1929 credentials), the host maps ONLY the exact validated `<label>.localhost:<port>`
 *   to loopback inside its own process without changing the URL/origin or editing `/etc/hosts`.
 * - Zero JS bridge (`WKUserContentController` has no script message handlers),
 *   zero `WKURLSchemeHandler`, `javaScriptCanOpenWindowsAutomatically = NO`,
 *   `inspectable = NO` (macOS 13.3+), and disables developer extras via
 *   `_setDeveloperExtrasEnabled:` (plus `setDeveloperExtrasEnabled:` if present).
 * - Runtime-probed private WebKit lifecycle/storage teardown selectors (all
 *   guarded by `respondsToSelector:`):
 *   - `-[WKWebView _webProcessIdentifier]`: reports the WebContent PID for
 *     test/lifecycle observation (omitted if absent).
 *   - `-[WKWebView _close]`: deterministically tears down the WebContent
 *     process during Step B before releasing the view (skipped if absent).
 *   - `-[WKWebsiteDataStore _sendNetworkProcessPrepareToSuspend:]` (primary)
 *     and `-[WKWebsiteDataStore _closeDatabases:]` (secondary): flushes and
 *     checkpoints `SQLiteStorageArea`'s open SQLite WAL transaction during
 *     Step C. `_sendNetworkProcessPrepareToSuspend:` is intentionally NOT
 *     paired with a resume call; this is safe only because the helper process
 *     exits immediately afterwards.
 *   - Public fallback: if neither private store selector is present, Step C
 *     falls back to `-[WKWebsiteDataStore fetchDataRecordsOfTypes:completionHandler:]`
 *     (which orders behind queued storage IPCs without guaranteeing an immediate
 *     WAL checkpoint) and emits a `WASM_HOST_TEARDOWN_FALLBACK_FETCH_RECORDS`
 *     diagnostic to `stderr`.
 *   - Signature-drift trade-off: `respondsToSelector:` prevents unrecognized-
 *     selector crashes if Apple removes a private selector in a future macOS
 *     release, but cannot detect a future Objective-C method signature change
 *     under the same selector name; the chosen selectors take minimal, stable
 *     signatures (zero-arg `_close` and single void-completion-block flush).
 */
#define _DARWIN_C_SOURCE 1

#include "wasm_host_abi.h"

#include <arpa/inet.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>

extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

/* ========================================================================= */
/* Apple Block ABI (plain C11, no -fblocks required)                         */
/* ========================================================================= */

struct x0x_block_descriptor_1 {
    unsigned long reserved;
    unsigned long size;
};

struct x0x_block_descriptor_cd {
    struct x0x_block_descriptor_1 base;
    void (*copy_helper)(void *dst, const void *src);
    void (*dispose_helper)(void *src);
};

struct x0x_block_header {
    void *isa;
    int flags;
    int reserved;
    void (*invoke)(void *, ...);
    struct x0x_block_descriptor_1 *descriptor;
};

/* Apple Block flags */
#define X0X_BLOCK_HAS_COPY_DISPOSE (1 << 25)
#define X0X_BLOCK_IS_GLOBAL        (1 << 28)

typedef void (*x0x_block_void_fn)(void *block);
typedef void (*x0x_block_bool_fn)(void *block, signed char val);
typedef void (*x0x_block_id_fn)(void *block, id val);
typedef void (*x0x_block_long_fn)(void *block, long val);

/* ========================================================================= */
/* Geometry structs (matching CGRect / NSRect on 64-bit macOS)               */
/* ========================================================================= */

typedef struct {
    double x;
    double y;
} X0xPoint;

typedef struct {
    double width;
    double height;
} X0xSize;

typedef struct {
    X0xPoint origin;
    X0xSize size;
} X0xRect;

/* WebKit / AppKit enum constants */
#define X0X_WK_NAV_ACTION_CANCEL   0L
#define X0X_WK_NAV_ACTION_ALLOW    1L
#define X0X_WK_NAV_RESPONSE_CANCEL 0L
#define X0X_WK_NAV_RESPONSE_ALLOW  1L
#define X0X_WK_PERM_PROMPT         0L
#define X0X_WK_PERM_GRANT          1L
#define X0X_WK_PERM_DENY           2L

/* WKDisplayCapturePermissionDecisionDeny = 0 (first enumerator in WKUIDelegatePrivate) */
#define X0X_WK_DISPLAY_PERM_DENY   0L

/* WKInactiveSchedulingPolicyNone = 2 (macOS 14+) */
#define X0X_WK_INACTIVE_SCHED_NONE 2L

/* NSApplicationActivationPolicy */
#define X0X_NS_APP_POLICY_REGULAR   0L
#define X0X_NS_APP_POLICY_ACCESSORY 1L

/* NSWindowStyleMask: Titled(1) | Closable(2) | Miniaturizable(4) | Resizable(8) */
#define X0X_NS_WIN_STYLE_DEFAULT 15UL
/* NSBackingStoreBuffered = 2 */
#define X0X_NS_BACKING_BUFFERED  2UL
/* NSEventTypeApplicationDefined = 15 */
#define X0X_NS_EVENT_APP_DEFINED 15UL

/* ========================================================================= */
/* Strictly typed objc_msgSend wrappers (arm64 + x86_64 safe)                */
/* ========================================================================= */

static inline id msg_id(id obj, SEL s)
{
    return ((id (*)(id, SEL))objc_msgSend)(obj, s);
}

static inline id msg_id_id(id obj, SEL s, id a)
{
    return ((id (*)(id, SEL, id))objc_msgSend)(obj, s, a);
}

static inline id msg_id_cstr(id obj, SEL s, const char *c)
{
    return ((id (*)(id, SEL, const char *))objc_msgSend)(obj, s, c);
}

static inline id msg_id_bytes(id obj, SEL s, const unsigned char *b)
{
    return ((id (*)(id, SEL, const unsigned char *))objc_msgSend)(obj, s, b);
}

static inline id msg_id_double(id obj, SEL s, double v)
{
    return ((id (*)(id, SEL, double))objc_msgSend)(obj, s, v);
}

static inline signed char msg_bool_id_id(id obj, SEL s, id a, id b)
{
    return ((signed char (*)(id, SEL, id, id))objc_msgSend)(obj, s, a, b);
}

static inline void msg_void(id obj, SEL s)
{
    ((void (*)(id, SEL))objc_msgSend)(obj, s);
}

static inline void msg_void_id(id obj, SEL s, id a)
{
    ((void (*)(id, SEL, id))objc_msgSend)(obj, s, a);
}

static inline void msg_void_ptr(id obj, SEL s, void *a)
{
    ((void (*)(id, SEL, void *))objc_msgSend)(obj, s, a);
}

static inline void msg_void_id_ptr(id obj, SEL s, id a, void *b)
{
    ((void (*)(id, SEL, id, void *))objc_msgSend)(obj, s, a, b);
}

static inline void msg_void_id_id_id_id_ptr(id obj, SEL s, id a, id b, id c, id d, void *e)
{
    ((void (*)(id, SEL, id, id, id, id, void *))objc_msgSend)(obj, s, a, b, c, d, e);
}

static inline void msg_void_bool(id obj, SEL s, signed char b)
{
    ((void (*)(id, SEL, signed char))objc_msgSend)(obj, s, b);
}

static inline void msg_void_double(id obj, SEL s, double v)
{
    ((void (*)(id, SEL, double))objc_msgSend)(obj, s, v);
}

static inline void msg_void_long(id obj, SEL s, long v)
{
    ((void (*)(id, SEL, long))objc_msgSend)(obj, s, v);
}

static inline signed char msg_bool(id obj, SEL s)
{
    return ((signed char (*)(id, SEL))objc_msgSend)(obj, s);
}

static inline signed char msg_bool_sel(id obj, SEL s, SEL arg)
{
    return ((signed char (*)(id, SEL, SEL))objc_msgSend)(obj, s, arg);
}

static inline signed char msg_bool_long(id obj, SEL s, long v)
{
    return ((signed char (*)(id, SEL, long))objc_msgSend)(obj, s, v);
}

static inline int msg_int(id obj, SEL s)
{
    return ((int (*)(id, SEL))objc_msgSend)(obj, s);
}

static inline long msg_long(id obj, SEL s)
{
    return ((long (*)(id, SEL))objc_msgSend)(obj, s);
}

static inline unsigned long msg_ulong(id obj, SEL s)
{
    return ((unsigned long (*)(id, SEL))objc_msgSend)(obj, s);
}

static inline const char *msg_cstr(id obj, SEL s)
{
    return ((const char *(*)(id, SEL))objc_msgSend)(obj, s);
}

static inline void msg_void_media_perm(
    id obj, SEL s, id webView, id origin, id frame, long captureType, void *decisionHandler)
{
    ((void (*)(id, SEL, id, id, id, long, void *))objc_msgSend)(
        obj, s, webView, origin, frame, captureType, decisionHandler);
}

static inline id msg_init_user_script(id obj, SEL s, id source, long injection_time, signed char main_frame_only)
{
    return ((id (*)(id, SEL, id, long, signed char))objc_msgSend)(obj, s, source, injection_time, main_frame_only);
}

static inline id msg_init_window(
    id obj, SEL s, X0xRect r, unsigned long style, unsigned long backing, signed char defer)
{
    return ((id (*)(id, SEL, X0xRect, unsigned long, unsigned long, signed char))objc_msgSend)(
        obj, s, r, style, backing, defer);
}

static inline id msg_init_webview(id obj, SEL s, X0xRect r, id cfg)
{
    return ((id (*)(id, SEL, X0xRect, id))objc_msgSend)(obj, s, r, cfg);
}

static inline void msg_post_event(id app, SEL s, id ev, signed char at_start)
{
    ((void (*)(id, SEL, id, signed char))objc_msgSend)(app, s, ev, at_start);
}

static inline id msg_other_event(
    id cls, SEL s, unsigned long type, X0xPoint pt, unsigned long flags,
    double ts, long win_num, id ctx, short subtype, long d1, long d2)
{
    return ((id (*)(id, SEL, unsigned long, X0xPoint, unsigned long, double, long, id, short, long, long))objc_msgSend)(
        cls, s, type, pt, flags, ts, win_num, ctx, subtype, d1, d2);
}

/* ========================================================================= */
/* Runtime framework loading and macOS version probe                         */
/* ========================================================================= */

static pthread_mutex_t g_init_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_frameworks_tried = 0;
static int g_frameworks_loaded = 0;
static int g_classes_registered = 0;

/* Runtime-resolved public macOS 14+ Network.framework symbols (zero link-time dep) */
typedef void *(*x0x_nw_endpoint_create_host_fn)(const char *hostname, const char *port);
typedef void *(*x0x_nw_proxy_config_create_socksv5_fn)(void *proxy_endpoint);
typedef void (*x0x_nw_proxy_config_set_user_pass_fn)(void *proxy_config, const char *username, const char *password);
typedef void (*x0x_nw_proxy_config_add_match_domain_fn)(void *proxy_config, const char *match_domain);
typedef void (*x0x_nw_proxy_config_set_failover_fn)(void *proxy_config, _Bool failover_allowed);
typedef void (*x0x_nw_release_fn)(void *obj);

static x0x_nw_endpoint_create_host_fn g_nw_endpoint_create_host = NULL;
static x0x_nw_proxy_config_create_socksv5_fn g_nw_proxy_config_create_socksv5 = NULL;
static x0x_nw_proxy_config_set_user_pass_fn g_nw_proxy_config_set_user_pass = NULL;
static x0x_nw_proxy_config_add_match_domain_fn g_nw_proxy_config_add_match_domain = NULL;
static x0x_nw_proxy_config_set_failover_fn g_nw_proxy_config_set_failover = NULL;
static x0x_nw_release_fn g_nw_release = NULL;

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

static uint64_t monotonic_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0u;
    }
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
}

static int read_macos_version(uint32_t *out_maj, uint32_t *out_min, uint32_t *out_pat)
{
    *out_maj = 0u;
    *out_min = 0u;
    *out_pat = 0u;

    char ver[64];
    size_t len = sizeof(ver) - 1u;
    if (sysctlbyname("kern.osproductversion", ver, &len, NULL, 0) != 0 || len == 0u) {
        return 0;
    }
    ver[len] = '\0';

    unsigned long maj = 0, min = 0, pat = 0;
    char *p = ver;
    char *end = NULL;
    maj = strtoul(p, &end, 10);
    if (end == p) {
        return 0;
    }
    if (*end == '.') {
        p = end + 1;
        min = strtoul(p, &end, 10);
        if (*end == '.') {
            p = end + 1;
            pat = strtoul(p, &end, 10);
        }
    }
    *out_maj = (uint32_t)maj;
    *out_min = (uint32_t)min;
    *out_pat = (uint32_t)pat;
    return 1;
}

static int ensure_frameworks_loaded(void)
{
    pthread_mutex_lock(&g_init_mu);
    if (!g_frameworks_tried) {
        g_frameworks_tried = 1;
        void *f = dlopen("/System/Library/Frameworks/Foundation.framework/Foundation", RTLD_LAZY | RTLD_GLOBAL);
        void *a = dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_LAZY | RTLD_GLOBAL);
        void *w = dlopen("/System/Library/Frameworks/WebKit.framework/WebKit", RTLD_LAZY | RTLD_GLOBAL);
        void *n = dlopen("/System/Library/Frameworks/Network.framework/Network", RTLD_LAZY | RTLD_GLOBAL);
        if (f != NULL && a != NULL && w != NULL && n != NULL) {
            g_nw_endpoint_create_host = (x0x_nw_endpoint_create_host_fn)dlsym(n, "nw_endpoint_create_host");
            g_nw_proxy_config_create_socksv5 = (x0x_nw_proxy_config_create_socksv5_fn)dlsym(n, "nw_proxy_config_create_socksv5");
            g_nw_proxy_config_set_user_pass = (x0x_nw_proxy_config_set_user_pass_fn)dlsym(n, "nw_proxy_config_set_username_and_password");
            g_nw_proxy_config_add_match_domain = (x0x_nw_proxy_config_add_match_domain_fn)dlsym(n, "nw_proxy_config_add_match_domain");
            g_nw_proxy_config_set_failover = (x0x_nw_proxy_config_set_failover_fn)dlsym(n, "nw_proxy_config_set_failover_allowed");
            g_nw_release = (x0x_nw_release_fn)dlsym(n, "nw_release");
            if (g_nw_endpoint_create_host != NULL
                && g_nw_proxy_config_create_socksv5 != NULL
                && g_nw_proxy_config_set_user_pass != NULL
                && g_nw_proxy_config_add_match_domain != NULL
                && g_nw_proxy_config_set_failover != NULL
                && g_nw_release != NULL) {
                g_frameworks_loaded = 1;
            }
        }
    }
    int loaded = g_frameworks_loaded;
    pthread_mutex_unlock(&g_init_mu);
    return loaded;
}

int32_t x0x_wasm_host_probe(
    uint32_t *out_major_ptr, size_t out_major_len,
    uint32_t *out_minor_ptr, size_t out_minor_len,
    uint32_t *out_patch_ptr, size_t out_patch_len,
    uint8_t *diag_ptr, size_t diag_len,
    uint64_t *diag_written_ptr, size_t diag_written_len)
{
    uint32_t maj = 0u, min = 0u, pat = 0u;
    int ver_ok = read_macos_version(&maj, &min, &pat);
    if (out_major_ptr != NULL && out_major_len >= 1u) {
        out_major_ptr[0] = maj;
    }
    if (out_minor_ptr != NULL && out_minor_len >= 1u) {
        out_minor_ptr[0] = min;
    }
    if (out_patch_ptr != NULL && out_patch_len >= 1u) {
        out_patch_ptr[0] = pat;
    }

    char msg[256];
    if (!ver_ok) {
        snprintf(msg, sizeof(msg), "unsupported: unable to read macOS version via kern.osproductversion");
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_PROBE_UNSUPPORTED;
    }
    if (maj < 14u) {
        snprintf(
            msg, sizeof(msg),
            "unsupported: macOS %u.%u.%u is older than required macOS 14.0 for WKWebsiteDataStore.dataStoreForIdentifier:",
            maj, min, pat);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_PROBE_UNSUPPORTED;
    }
    if (!ensure_frameworks_loaded()) {
        snprintf(
            msg, sizeof(msg),
            "unsupported: dlopen failed for Foundation/AppKit/WebKit/Network.framework on macOS %u.%u.%u",
            maj, min, pat);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_PROBE_UNSUPPORTED;
    }

    Class cls_wv = objc_getClass("WKWebView");
    Class cls_cfg = objc_getClass("WKWebViewConfiguration");
    Class cls_ds = objc_getClass("WKWebsiteDataStore");
    Class cls_uuid = objc_getClass("NSUUID");
    Class cls_app = objc_getClass("NSApplication");
    Class cls_win = objc_getClass("NSWindow");
    if (!cls_wv || !cls_cfg || !cls_ds || !cls_uuid || !cls_app || !cls_win) {
        snprintf(
            msg, sizeof(msg),
            "unsupported: required WebKit/AppKit ObjC classes missing on macOS %u.%u.%u",
            maj, min, pat);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_PROBE_UNSUPPORTED;
    }

    Class ds_meta = object_getClass((id)cls_ds);
    SEL sel_ds = sel_registerName("dataStoreForIdentifier:");
    if (!ds_meta || !class_respondsToSelector(ds_meta, sel_ds)) {
        snprintf(
            msg, sizeof(msg),
            "unsupported: WKWebsiteDataStore does not respond to +dataStoreForIdentifier: on macOS %u.%u.%u",
            maj, min, pat);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_PROBE_UNSUPPORTED;
    }

    SEL sel_proxy = sel_registerName("setProxyConfigurations:");
    if (!class_respondsToSelector(cls_ds, sel_proxy)) {
        snprintf(
            msg, sizeof(msg),
            "unsupported: WKWebsiteDataStore does not respond to -setProxyConfigurations: on macOS %u.%u.%u",
            maj, min, pat);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_PROBE_UNSUPPORTED;
    }

    snprintf(
        msg, sizeof(msg),
        "supported: macOS %u.%u.%u, WKWebView, Network.framework, and +[WKWebsiteDataStore dataStoreForIdentifier:] available",
        maj, min, pat);
    write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return X0X_WASM_PROBE_SUPPORTED;
}

uint32_t x0x_wasm_host_is_supported(void)
{
    return (x0x_wasm_host_probe(NULL, 0, NULL, 0, NULL, 0, NULL, 0, NULL, 0) == X0X_WASM_PROBE_SUPPORTED)
        ? 1u
        : 0u;
}

/* ========================================================================= */
/* Active host session state & self-test state machine                       */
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

#define X0X_MAC_INITIAL_NAV_MAX_RETRIES 2

/* Heap-allocated, refcounted handle passed to main-queue GCD callbacks instead of a raw
 * pointer to the stack-allocated X0xHostContext (see X0xCtxSlot below). */
typedef struct X0xCtxSlot X0xCtxSlot;

typedef struct {
    char origin[128];
    char label[64];
    char expected_host[80];
    uint16_t port;
    char ant_id[72];
    char uuid_str[40];
    uint32_t macos_major;
    uint32_t macos_minor;
    uint32_t macos_patch;
    uint32_t flags;
    uint32_t timeout_ms;
    uint64_t start_monotonic_ms;
    int self_test;
    int allow_camera;
    int allow_microphone;
    int allow_about_blank;

    id app;
    id window;
    id webview;
    id target_navigation;

    int stopping;
    int return_code;
    int timed_out;
    int renderer_crashed;
    int store_id_match;
    int load_finished;
    int initial_load_succeeded;
    int load_failed;
    int nav_retry_pending;
    int initial_nav_retry_count;
    char load_err[192];

    /* Policy counters */
    int ext_nav_blocked_count;
    int nav_denied_count;
    int media_delegate_denied_count;
    int media_delegate_granted_count;
    int media_delegate_via_webkit;
    int media_delegate_via_hook;
    int in_native_perm_hook;
    int perm_probe_called;
    long perm_probe_decision;
    int geo_delegate_denied_count;
    int display_delegate_denied_count;
    int display_native_deny;
    int display_script_installed;
    int popup_delegate_denied_count;

    /* Captured live WebKit frame/origin for explicit self-test delegate probe */
    id captured_frame;
    id captured_origin;

    /* Self-test observations */
    X0xSelfTestStage stage;
    int poll_count;
    char observed_host[128];
    char observed_origin[128];
    char visibility_state[32];
    int secure_context;
    int cross_origin_isolated;
    int wasm_ready;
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

    char report[1024];

    /* In-process loopback SOCKS5 forwarder for exact <label>.localhost:<port> */
    int socks_listen_fd;
    uint16_t socks_port;
    int socks_wake_pipe[2];
    pthread_t socks_thread;
    int socks_thread_started;
    void *socks_conns;
    _Atomic int socks_hits;
    char socks_user[8];
    char socks_pass[36];

    /* Stdin watcher wakeup self-pipe */
    int wake_pipe[2];
    pthread_t stdin_thread;
    int stdin_thread_started;

    /* Refcounted GCD callback slot + per-run generation (main thread only). */
    X0xCtxSlot *slot;
    uint64_t generation;
} X0xHostContext;

static X0xHostContext *g_ctx = NULL;

/* Every dispatch_after_f / dispatch_async_f onto the main queue that targets the host context
 * carries its OWN reference to a heap X0xCtxSlot rather than `&ctx` (a stack address inside
 * x0x_wasm_host_run). Before x0x_wasm_host_run returns it severs `slot->ctx = NULL` and drops
 * its reference, so a timer that fires after return (or during a later run whose stack frame
 * reuses the same address) resolves to NULL instead of a dangling or ABA-aliased context. The
 * slot is freed only when the last pending callback releases it. `ctx` and `generation` are
 * read and written on the main thread only; `refs` is atomic because the stdin watcher thread
 * retains the slot when posting a stop request. */
struct X0xCtxSlot {
    _Atomic uint32_t refs;
    X0xHostContext *ctx;
    uint64_t generation;
};

/* Main thread only: monotonically increasing per-run generation counter. */
static uint64_t g_ctx_generation = 0u;

static X0xCtxSlot *ctx_slot_create(X0xHostContext *ctx, uint64_t generation)
{
    X0xCtxSlot *slot = (X0xCtxSlot *)calloc(1u, sizeof(X0xCtxSlot));
    if (!slot) {
        return NULL;
    }
    atomic_init(&slot->refs, 1u);
    slot->ctx = ctx;
    slot->generation = generation;
    return slot;
}

static X0xCtxSlot *ctx_slot_retain(X0xCtxSlot *slot)
{
    atomic_fetch_add_explicit(&slot->refs, 1u, memory_order_relaxed);
    return slot;
}

static void ctx_slot_release(X0xCtxSlot *slot)
{
    if (slot && atomic_fetch_sub_explicit(&slot->refs, 1u, memory_order_acq_rel) == 1u) {
        free(slot);
    }
}

/* Main thread only: resolves a slot to its live context, or NULL once severed / superseded. */
static X0xHostContext *ctx_slot_resolve(X0xCtxSlot *slot)
{
    if (!slot) {
        return NULL;
    }
    X0xHostContext *ctx = slot->ctx;
    if (!ctx || ctx != g_ctx || ctx->slot != slot
        || ctx->generation != slot->generation || slot->generation != g_ctx_generation) {
        return NULL;
    }
    return ctx;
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
    for (size_t i = 0; in[i] != '\0' && j + 1u < out_cap; ++i) {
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

static const char *nsstring_utf8(id nsstr)
{
    if (nsstr == NULL) {
        return NULL;
    }
    return msg_cstr(nsstr, sel_registerName("UTF8String"));
}

static id nsstring_from_cstr(const char *s)
{
    Class cls = objc_getClass("NSString");
    if (!cls || !s) {
        return NULL;
    }
    return msg_id_cstr((id)cls, sel_registerName("stringWithUTF8String:"), s);
}

static int eq_str_ci(const char *a, const char *b)
{
    if (!a || !b) {
        return 0;
    }
    while (*a && *b) {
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

static int contains_ci(const char *haystack, const char *needle)
{
    if (!haystack || !needle || needle[0] == '\0') {
        return 0;
    }
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p != '\0'; ++p) {
        size_t i = 0u;
        while (i < nlen && p[i] != '\0') {
            unsigned char ca = (unsigned char)p[i];
            unsigned char cb = (unsigned char)needle[i];
            if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32u);
            if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32u);
            if (ca != cb) {
                break;
            }
            i++;
        }
        if (i == nlen) {
            return 1;
        }
    }
    return 0;
}

static void format_nserror(id error, const char *prefix, char *out, size_t out_cap)
{
    if (!out || out_cap == 0u) {
        return;
    }
    if (!error) {
        snprintf(out, out_cap, "%s:unknown", prefix ? prefix : "err");
        return;
    }
    id dom_ns = msg_id(error, sel_registerName("domain"));
    const char *dom = nsstring_utf8(dom_ns);
    long code = msg_long(error, sel_registerName("code"));
    id desc_ns = msg_id(error, sel_registerName("localizedDescription"));
    const char *desc = nsstring_utf8(desc_ns);
    if (prefix && prefix[0] != '\0') {
        snprintf(
            out, out_cap, "%s:%s:%ld:%s",
            prefix,
            dom ? dom : "unknown",
            code,
            desc ? desc : "none");
    } else {
        snprintf(
            out, out_cap, "%s:%ld:%s",
            dom ? dom : "unknown",
            code,
            desc ? desc : "none");
    }
}

static void stop_app_on_main(void *arg)
{
    X0xHostContext *ctx = (X0xHostContext *)arg;
    if (!ctx || ctx != g_ctx || ctx->stopping) {
        return;
    }
    ctx->stopping = 1;
    if (ctx->window != NULL) {
        msg_void_id(ctx->window, sel_registerName("orderOut:"), NULL);
    }
    if (ctx->app != NULL) {
        msg_void_id(ctx->app, sel_registerName("stop:"), NULL);
        Class cls_ev = objc_getClass("NSEvent");
        if (cls_ev) {
            X0xPoint pt = {0.0, 0.0};
            id ev = msg_other_event(
                (id)cls_ev,
                sel_registerName("otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:"),
                X0X_NS_EVENT_APP_DEFINED, pt, 0UL, 0.0, 0L, NULL, 0, 0L, 0L);
            if (ev) {
                msg_post_event(ctx->app, sel_registerName("postEvent:atStart:"), ev, 1);
            }
        }
    }
}

static void perm_probe_decision_cb(void *block, long decision)
{
    (void)block;
    X0xHostContext *ctx = g_ctx;
    if (!ctx) {
        return;
    }
    ctx->perm_probe_called = 1;
    ctx->perm_probe_decision = decision;
}

static struct x0x_block_descriptor_1 g_perm_probe_block_desc = {
    0UL,
    sizeof(struct x0x_block_header)
};

static struct x0x_block_header g_perm_probe_block = {
    NULL, /* initialized from dlsym(_NSConcreteGlobalBlock) at runtime */
    X0X_BLOCK_IS_GLOBAL,
    0,
    (void (*)(void *, ...))perm_probe_decision_cb,
    &g_perm_probe_block_desc
};

static void run_native_media_delegate_probe(X0xHostContext *ctx)
{
    if (!ctx || !ctx->self_test || ctx->allow_camera) {
        return;
    }
    /* Prefer real WebKit-driven delegate invocation when it already occurred. */
    if (ctx->media_delegate_denied_count > 0 && ctx->media_delegate_via_webkit) {
        return;
    }
    if (ctx->timed_out || ctx->load_failed || ctx->renderer_crashed || !ctx->webview) {
        return;
    }
    id live_ui_del = msg_id(ctx->webview, sel_registerName("UIDelegate"));
    SEL sel_media = sel_registerName("webView:requestMediaCapturePermissionForOrigin:initiatedByFrame:type:decisionHandler:");
    if (!live_ui_del
        || !ctx->captured_origin
        || !msg_bool_sel(live_ui_del, sel_registerName("respondsToSelector:"), sel_media)) {
        return;
    }
    ctx->perm_probe_called = 0;
    ctx->perm_probe_decision = -1L;
    ctx->in_native_perm_hook = 1;
    msg_void_media_perm(
        live_ui_del,
        sel_media,
        ctx->webview,
        ctx->captured_origin,
        ctx->captured_frame,
        (long)X0X_WASM_MEDIA_CAMERA,
        &g_perm_probe_block);
    ctx->in_native_perm_hook = 0;
    if (ctx->perm_probe_called && ctx->perm_probe_decision == X0X_WK_PERM_DENY && ctx->media_delegate_denied_count > 0) {
        ctx->media_delegate_via_hook = 1;
    }
}

static void finalize_self_test(X0xHostContext *ctx)
{
    if (!ctx || ctx->stage == ST_DONE) {
        return;
    }
    ctx->stage = ST_DONE;

    char expected_host_port[96];
    snprintf(expected_host_port, sizeof(expected_host_port), "%s.localhost:%u", ctx->label, (unsigned)ctx->port);

    int host_match = eq_str_ci(ctx->observed_host, expected_host_port);
    int final_host_match = eq_str_ci(ctx->final_host, expected_host_port);
    int ext_blocked = (ctx->ext_nav_blocked_count >= 1 && final_host_match) ? 1 : 0;
    int cam_delegate_denied = (ctx->media_delegate_denied_count > 0
                               && ctx->media_delegate_granted_count == 0
                               && (ctx->media_delegate_via_webkit
                                   || (ctx->media_delegate_via_hook
                                       && ctx->perm_probe_called
                                       && ctx->perm_probe_decision == X0X_WK_PERM_DENY))) ? 1 : 0;
    const char *delegate_via = ctx->media_delegate_via_webkit
        ? "webkit"
        : (ctx->media_delegate_via_hook ? "native_hook" : "none");
    int cam_ok = ctx->allow_camera ? 1 : ((ctx->camera_denied && cam_delegate_denied) ? 1 : 0);
    int headless_media_absent_ok = (ctx->secure_context == 1
                                    && ctx->display_native_deny == 1
                                    && strcmp(ctx->camera_err, "Unavailable") == 0) ? 1 : 0;
    int display_main_ok = (strcmp(ctx->display_err, "Unavailable") == 0
                           || (headless_media_absent_ok
                               && strcmp(ctx->display_err, "UnavailableHeadless") == 0)) ? 1 : 0;
    int display_iframe_ok = (strcmp(ctx->display_iframe_err, "Unavailable") == 0
                             || (headless_media_absent_ok
                                 && strcmp(ctx->display_iframe_err, "UnavailableHeadless") == 0)) ? 1 : 0;
    int display_native_unavailable = (display_main_ok && display_iframe_ok) ? 1 : 0;
    int socks_hits_val = atomic_load_explicit(&ctx->socks_hits, memory_order_relaxed);

    int all_ok = (!ctx->timed_out
                  && !ctx->load_failed
                  && !ctx->renderer_crashed
                  && ctx->store_id_match
                  && ctx->load_finished
                  && host_match
                  && ctx->secure_context
                  && ctx->wasm_ready
                  && ctx->storage_rw
                  && ext_blocked
                  && ctx->popup_blocked
                  && cam_ok
                  && ctx->display_native_deny
                  && ctx->display_script_installed
                  && ctx->display_denied
                  && ctx->display_denied_iframe
                  && display_native_unavailable
                  && socks_hits_val >= 1) ? 1 : 0;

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
        "WASM_HOST_SELFTEST ok=%d probe=supported macos=%u.%u.%u store_uuid=%s store_id_match=%d "
        "host=%s host_match=%d secure_context=%d cross_origin_isolated=%d wasm_ready=%d "
        "storage_rw=%d storage_prev=%s ext_nav_blocked=%d popup_blocked=%d "
        "camera_denied=%d camera_delegate_denied=%d camera_delegate_via=%s camera_err=%s "
        "display_native_deny=%d display_delegate_denied_count=%d display_denied=%d display_err=%s "
        "display_denied_iframe=%d display_iframe_err=%s proxy_hits=%d "
        "vis=%s timed_out=%d load_failed=%d load_err=%s status=%s",
        all_ok,
        ctx->macos_major, ctx->macos_minor, ctx->macos_patch,
        ctx->uuid_str,
        ctx->store_id_match,
        clean_host,
        host_match,
        ctx->secure_context,
        ctx->cross_origin_isolated,
        ctx->wasm_ready,
        ctx->storage_rw,
        clean_prev,
        ext_blocked,
        ctx->popup_blocked,
        ctx->camera_denied,
        cam_delegate_denied,
        delegate_via,
        clean_cam_err,
        ctx->display_native_deny,
        ctx->display_delegate_denied_count,
        ctx->display_denied,
        clean_disp_err,
        ctx->display_denied_iframe,
        clean_disp_ifr_err,
        socks_hits_val,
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
    stop_app_on_main(ctx);
}

/* Forward declarations for self-test JS evaluation */
static void schedule_next_eval(X0xHostContext *ctx, int delay_ms);
static void run_current_stage_eval(void *arg);

static void eval_js_completion(void *block, id result, id error);

static struct x0x_block_descriptor_1 g_eval_block_desc = {
    0UL,
    sizeof(struct x0x_block_header)
};

static struct x0x_block_header g_eval_block = {
    NULL, /* initialized from dlsym(_NSConcreteGlobalBlock) at runtime */
    X0X_BLOCK_IS_GLOBAL,
    0,
    (void (*)(void *, ...))eval_js_completion,
    &g_eval_block_desc
};

static void evaluate_js(X0xHostContext *ctx, const char *js)
{
    if (!ctx || !ctx->webview || ctx->stopping) {
        return;
    }
    id nsjs = nsstring_from_cstr(js);
    if (!nsjs) {
        finalize_self_test(ctx);
        return;
    }
    msg_void_id_ptr(
        ctx->webview,
        sel_registerName("evaluateJavaScript:completionHandler:"),
        nsjs,
        &g_eval_block);
}

static void split_tab_field(const char *s, int field_idx, char *out, size_t out_cap)
{
    if (out_cap == 0u) {
        return;
    }
    out[0] = '\0';
    if (!s) {
        return;
    }
    int cur = 0;
    const char *p = s;
    while (*p && cur < field_idx) {
        if (*p == '\t') {
            cur++;
        }
        p++;
    }
    if (cur != field_idx) {
        return;
    }
    size_t j = 0u;
    while (*p && *p != '\t' && j + 1u < out_cap) {
        out[j++] = *p++;
    }
    out[j] = '\0';
}

static void eval_js_completion(void *block, id result, id error)
{
    (void)block;
    X0xHostContext *ctx = g_ctx;
    if (!ctx || ctx->stopping || !ctx->self_test || ctx->stage == ST_DONE) {
        return;
    }
    if (error != NULL && ctx->stage != ST_POPUP_AND_EXT_NAV) {
        /* Keep going only if waiting; otherwise record JS eval error and fail cleanly. */
        if (ctx->stage == ST_POLL_WASM && ctx->poll_count < 40) {
            ctx->poll_count++;
            schedule_next_eval(ctx, 50);
            return;
        }
        if (ctx->load_err[0] == '\0') {
            char stage_tag[24];
            snprintf(stage_tag, sizeof(stage_tag), "js_s%d", (int)ctx->stage);
            format_nserror(error, stage_tag, ctx->load_err, sizeof(ctx->load_err));
        }
        finalize_self_test(ctx);
        return;
    }

    const char *res_str = NULL;
    if (result != NULL) {
        id desc = msg_id(result, sel_registerName("description"));
        res_str = nsstring_utf8(desc);
    }

    if (ctx->stage == ST_POLL_WASM) {
        if (res_str && strncmp(res_str, "READY\t", 6) == 0) {
            char f_sec[16], f_iso[16], f_wasm[16];
            split_tab_field(res_str, 1, ctx->observed_host, sizeof(ctx->observed_host));
            split_tab_field(res_str, 2, ctx->observed_origin, sizeof(ctx->observed_origin));
            split_tab_field(res_str, 3, f_sec, sizeof(f_sec));
            split_tab_field(res_str, 4, f_iso, sizeof(f_iso));
            split_tab_field(res_str, 5, f_wasm, sizeof(f_wasm));
            split_tab_field(res_str, 6, ctx->status_text, sizeof(ctx->status_text));
            split_tab_field(res_str, 7, ctx->visibility_state, sizeof(ctx->visibility_state));
            ctx->secure_context = (f_sec[0] == '1') ? 1 : 0;
            ctx->cross_origin_isolated = (f_iso[0] == '1') ? 1 : 0;
            ctx->wasm_ready = (f_wasm[0] == '1') ? 1 : 0;
            ctx->stage = ST_STORAGE;
            ctx->poll_count = 0;
            schedule_next_eval(ctx, 10);
            return;
        }
        ctx->poll_count++;
        if (ctx->poll_count < 80) {
            schedule_next_eval(ctx, 50);
            return;
        }
        /* Timed out waiting for __x0xWasmToyReady; finalize with whatever we have */
        finalize_self_test(ctx);
        return;
    }

    if (ctx->stage == ST_STORAGE) {
        if (res_str && strncmp(res_str, "STORAGE\t", 8) == 0) {
            char f_rw[16];
            split_tab_field(res_str, 1, f_rw, sizeof(f_rw));
            split_tab_field(res_str, 2, ctx->storage_prev, sizeof(ctx->storage_prev));
            ctx->storage_rw = (f_rw[0] == '1') ? 1 : 0;
        }
        ctx->stage = ST_MEDIA_START;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 10);
        return;
    }

    if (ctx->stage == ST_MEDIA_START) {
        ctx->stage = ST_MEDIA_POLL;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 50);
        return;
    }

    if (ctx->stage == ST_MEDIA_POLL) {
        if (res_str && strncmp(res_str, "MEDIA\t", 6) == 0) {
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
                schedule_next_eval(ctx, 10);
                return;
            }
            if (ctx->poll_count >= 40) {
                /* If getUserMedia stayed deferred solely because document.visibilityState is
                 * strictly 'hidden' (headless/occluded CI display where W3C Page Visibility
                 * forbids granting capture), record DeferredHidden explicitly; any other state
                 * ('visible', 'unknown', empty, etc.) fails closed. */
                if (f_cam_done[0] != '1') {
                    if (eq_str_ci(ctx->visibility_state, "hidden")) {
                        ctx->camera_denied = 1;
                        snprintf(ctx->camera_err, sizeof(ctx->camera_err), "DeferredHidden");
                    } else if (eq_str_ci(ctx->visibility_state, "visible")) {
                        ctx->camera_denied = 0;
                        snprintf(ctx->camera_err, sizeof(ctx->camera_err), "TimeoutVisible");
                    } else {
                        ctx->camera_denied = 0;
                        snprintf(ctx->camera_err, sizeof(ctx->camera_err), "TimeoutUnexpectedVis");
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
                schedule_next_eval(ctx, 10);
                return;
            }
        }
        ctx->poll_count++;
        if (ctx->poll_count < 45) {
            schedule_next_eval(ctx, 50);
            return;
        }
        ctx->stage = ST_POPUP_AND_EXT_NAV;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 10);
        return;
    }

    if (ctx->stage == ST_POPUP_AND_EXT_NAV) {
        if (res_str && strncmp(res_str, "POPUP\t", 6) == 0) {
            char f_pop[16];
            split_tab_field(res_str, 1, f_pop, sizeof(f_pop));
            ctx->popup_blocked = (f_pop[0] == '1') ? 1 : 0;
        }
        ctx->stage = ST_WAIT_EXT_NAV;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 100);
        return;
    }

    if (ctx->stage == ST_VERIFY_FINAL_HOST) {
        if (res_str) {
            snprintf(ctx->final_host, sizeof(ctx->final_host), "%s", res_str);
        }
        run_native_media_delegate_probe(ctx);
        finalize_self_test(ctx);
        return;
    }
}

static void run_current_stage_eval(void *arg)
{
    X0xHostContext *ctx = (X0xHostContext *)arg;
    if (!ctx || ctx != g_ctx || ctx->stopping || ctx->stage == ST_DONE) {
        return;
    }

    if (ctx->stage == ST_POLL_WASM) {
        evaluate_js(
            ctx,
            "(function(){"
            "if(typeof window.__x0xWasmToyReady==='undefined')return 'PENDING';"
            "var st=document.getElementById('status');"
            "return 'READY\\t'+location.host+'\\t'+location.origin+'\\t'"
            "+(window.isSecureContext?'1':'0')+'\\t'"
            "+(self.crossOriginIsolated?'1':'0')+'\\t'"
            "+(window.__x0xWasmToyReady?'1':'0')+'\\t'"
            "+(st?st.textContent:'')+'\\t'"
            "+String(document.visibilityState||'unknown');"
            "})()");
        return;
    }

    if (ctx->stage == ST_STORAGE) {
        char js[512];
        snprintf(
            js, sizeof(js),
            "(function(){"
            "try{"
            "var prev=localStorage.getItem('__x0x_store_probe');"
            "if(prev===null)prev='none';"
            "var val='store:%s';"
            "localStorage.setItem('__x0x_store_probe',val);"
            "var got=localStorage.getItem('__x0x_store_probe');"
            "return 'STORAGE\\t'+(got===val?'1':'0')+'\\t'+prev;"
            "}catch(e){"
            "return 'STORAGE\\t0\\tERR:'+String(e&&e.name?e.name:e);"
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
            "}else if(typeof navigator.mediaDevices.getUserMedia!=='function'){"
            "window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=0;window.__x0xMediaResult.dispErr='NoGetUserMedia';"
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
            "}else if(typeof imd.getUserMedia!=='function'){"
            "window.__x0xMediaResult.ifrDone=true;window.__x0xMediaResult.ifrDenied=0;window.__x0xMediaResult.ifrErr='NoGetUserMedia';"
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
            "var blocked=(w===null||typeof w==='undefined')?'1':'0';"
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
        schedule_next_eval(ctx, 50);
        return;
    }
}

/* GCD trampolines: each consumes exactly one slot reference. */
static void run_current_stage_eval_slot(void *arg)
{
    X0xCtxSlot *slot = (X0xCtxSlot *)arg;
    X0xHostContext *ctx = ctx_slot_resolve(slot);
    if (ctx) {
        run_current_stage_eval(ctx);
    }
    ctx_slot_release(slot);
}

static void stop_app_slot(void *arg)
{
    X0xCtxSlot *slot = (X0xCtxSlot *)arg;
    X0xHostContext *ctx = ctx_slot_resolve(slot);
    if (ctx) {
        stop_app_on_main(ctx);
    }
    ctx_slot_release(slot);
}

static void schedule_next_eval(X0xHostContext *ctx, int delay_ms)
{
    if (!ctx || !ctx->slot) {
        return;
    }
    dispatch_time_t when = dispatch_time(DISPATCH_TIME_NOW, (int64_t)delay_ms * NSEC_PER_MSEC);
    dispatch_after_f(when, dispatch_get_main_queue(), ctx_slot_retain(ctx->slot), run_current_stage_eval_slot);
}

static void timeout_fired_on_main(void *arg)
{
    X0xHostContext *ctx = (X0xHostContext *)arg;
    if (!ctx || ctx != g_ctx || ctx->stopping) {
        return;
    }
    ctx->timed_out = 1;
    if (ctx->self_test) {
        finalize_self_test(ctx);
    } else {
        ctx->return_code = X0X_WASM_ERR_TIMEOUT;
        stop_app_on_main(ctx);
    }
}

static void timeout_fired_slot(void *arg)
{
    X0xCtxSlot *slot = (X0xCtxSlot *)arg;
    X0xHostContext *ctx = ctx_slot_resolve(slot);
    if (ctx) {
        timeout_fired_on_main(ctx);
    }
    ctx_slot_release(slot);
}

static void set_target_navigation(X0xHostContext *ctx, id nav)
{
    if (!ctx || nav == ctx->target_navigation) {
        return;
    }
    id old = ctx->target_navigation;
    ctx->target_navigation = nav ? msg_id(nav, sel_registerName("retain")) : NULL;
    if (old != NULL) {
        msg_void(old, sel_registerName("release"));
    }
}

static void retry_initial_nav_slot(void *arg)
{
    X0xCtxSlot *slot = (X0xCtxSlot *)arg;
    X0xHostContext *ctx = ctx_slot_resolve(slot);
    if (ctx && !ctx->stopping && !ctx->load_finished && !ctx->initial_load_succeeded
        && !ctx->load_failed && !ctx->timed_out && !ctx->renderer_crashed
        && ctx->nav_denied_count == 0
        && ctx->webview != NULL) {
        ctx->nav_retry_pending = 0;
        Class cls_url = objc_getClass("NSURL");
        Class cls_req = objc_getClass("NSURLRequest");
        id origin_ns = nsstring_from_cstr(ctx->origin);
        id nsurl = (cls_url && origin_ns)
            ? msg_id_id((id)cls_url, sel_registerName("URLWithString:"), origin_ns)
            : NULL;
        id nsreq = (nsurl && cls_req)
            ? msg_id_id((id)cls_req, sel_registerName("requestWithURL:"), nsurl)
            : NULL;
        if (nsreq != NULL) {
            id nav = msg_id_id(ctx->webview, sel_registerName("loadRequest:"), nsreq);
            set_target_navigation(ctx, nav);
        } else {
            ctx->load_failed = 1;
            snprintf(ctx->load_err, sizeof(ctx->load_err), "nav:retry_nsreq_failed");
            if (ctx->self_test) {
                finalize_self_test(ctx);
            } else {
                snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
                ctx->return_code = X0X_WASM_ERR_LOAD_FAILED;
                stop_app_on_main(ctx);
            }
        }
    } else if (ctx) {
        ctx->nav_retry_pending = 0;
    }
    ctx_slot_release(slot);
}

/* ========================================================================= */
/* Objective-C delegate implementations                                      */
/* ========================================================================= */

static void nav_decide_action(
    id self, SEL _cmd, id webView, id navAction, void *decisionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;

    long decision = X0X_WK_NAV_ACTION_CANCEL;
    X0xHostContext *ctx = g_ctx;
    if (ctx != NULL && navAction != NULL) {
        id req = msg_id(navAction, sel_registerName("request"));
        id url = req ? msg_id(req, sel_registerName("URL")) : NULL;
        id abs = url ? msg_id(url, sel_registerName("absoluteString")) : NULL;
        const char *url_str = nsstring_utf8(abs);

        id target_frame = msg_id(navAction, sel_registerName("targetFrame"));
        uint32_t is_target_nil = (target_frame == NULL) ? 1u : 0u;
        uint32_t is_main_frame = 1u;
        if (target_frame != NULL) {
            is_main_frame = msg_bool(target_frame, sel_registerName("isMainFrame")) ? 1u : 0u;
        }

        uint32_t is_download = 0u;
        SEL sel_dl = sel_registerName("shouldPerformDownload");
        if (msg_bool_sel(navAction, sel_registerName("respondsToSelector:"), sel_dl)) {
            if (msg_bool(navAction, sel_dl)) {
                is_download = 1u;
            }
        }

        int32_t verdict = x0x_wasm_host_check_navigation(
            (const uint8_t *)ctx->label, strlen(ctx->label),
            ctx->port,
            (const uint8_t *)(url_str ? url_str : ""),
            url_str ? strlen(url_str) : 0u,
            is_main_frame,
            is_target_nil,
            is_download,
            (uint32_t)ctx->allow_about_blank);

        if (ctx->self_test && ctx->captured_origin == NULL) {
            id src_frame = msg_id(navAction, sel_registerName("sourceFrame"));
            id src_origin = src_frame ? msg_id(src_frame, sel_registerName("securityOrigin")) : NULL;
            if (src_origin != NULL) {
                const char *sp = nsstring_utf8(msg_id(src_origin, sel_registerName("protocol")));
                const char *sh = nsstring_utf8(msg_id(src_origin, sel_registerName("host")));
                long sport = msg_long(src_origin, sel_registerName("port"));
                char expected_host[96];
                snprintf(expected_host, sizeof(expected_host), "%s.localhost", ctx->label);
                if (sp && sh && eq_str_ci(sp, "http") && eq_str_ci(sh, expected_host) && sport == (long)ctx->port) {
                    ctx->captured_frame = msg_id(src_frame, sel_registerName("retain"));
                    ctx->captured_origin = msg_id(src_origin, sel_registerName("retain"));
                }
            }
        }

        if (verdict == X0X_WASM_NAV_ALLOW) {
            decision = X0X_WK_NAV_ACTION_ALLOW;
        } else {
            ctx->nav_denied_count++;
            if (url_str && strncmp(url_str, "https://extnav-probe.example.invalid/", 37) == 0) {
                ctx->ext_nav_blocked_count++;
            }
        }
    }

    if (decisionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)decisionHandler;
        ((x0x_block_long_fn)blk->invoke)(decisionHandler, decision);
    }
}

static void nav_decide_response(
    id self, SEL _cmd, id webView, id navResponse, void *decisionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;

    long decision = X0X_WK_NAV_RESPONSE_CANCEL;
    X0xHostContext *ctx = g_ctx;
    if (ctx != NULL && navResponse != NULL) {
        uint32_t can_show = msg_bool(navResponse, sel_registerName("canShowMIMEType")) ? 1u : 0u;
        uint32_t is_main = msg_bool(navResponse, sel_registerName("isForMainFrame")) ? 1u : 0u;
        id resp = msg_id(navResponse, sel_registerName("response"));
        id url = resp ? msg_id(resp, sel_registerName("URL")) : NULL;
        id abs = url ? msg_id(url, sel_registerName("absoluteString")) : NULL;
        const char *url_str = nsstring_utf8(abs);

        uint32_t is_download = can_show ? 0u : 1u;
        if (resp != NULL && !is_download) {
            SEL sel_val = sel_registerName("valueForHTTPHeaderField:");
            if (msg_bool_sel(resp, sel_registerName("respondsToSelector:"), sel_val)) {
                id cd_ns = msg_id_id(resp, sel_val, nsstring_from_cstr("Content-Disposition"));
                const char *cd = nsstring_utf8(cd_ns);
                if (cd && contains_ci(cd, "attachment")) {
                    is_download = 1u;
                }
            }
        }

        int32_t verdict = x0x_wasm_host_check_navigation(
            (const uint8_t *)ctx->label, strlen(ctx->label),
            ctx->port,
            (const uint8_t *)(url_str ? url_str : ""),
            url_str ? strlen(url_str) : 0u,
            is_main,
            0u,
            is_download,
            (uint32_t)ctx->allow_about_blank);

        if (verdict == X0X_WASM_NAV_ALLOW) {
            decision = X0X_WK_NAV_RESPONSE_ALLOW;
        } else {
            ctx->nav_denied_count++;
        }
    }

    if (decisionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)decisionHandler;
        ((x0x_block_long_fn)blk->invoke)(decisionHandler, decision);
    }
}

static void nav_did_finish(id self, SEL _cmd, id webView, id navigation)
{
    (void)self;
    (void)_cmd;
    (void)navigation;

    X0xHostContext *ctx = g_ctx;
    if (!ctx || ctx->stopping) {
        return;
    }
    /* Ignore any initial about:blank completion; wait for the target origin. */
    id url = webView ? msg_id(webView, sel_registerName("URL")) : NULL;
    id abs = url ? msg_id(url, sel_registerName("absoluteString")) : NULL;
    const char *url_str = nsstring_utf8(abs);
    if (!url_str
        || x0x_wasm_host_check_navigation(
               (const uint8_t *)ctx->label, strlen(ctx->label),
               ctx->port,
               (const uint8_t *)url_str, strlen(url_str),
               1u, 0u, 0u, 0u) != X0X_WASM_NAV_ALLOW) {
        return;
    }

    ctx->nav_retry_pending = 0;
    ctx->load_finished = 1;
    ctx->allow_about_blank = 0;
    if (!ctx->self_test && !ctx->initial_load_succeeded) {
        ctx->initial_load_succeeded = 1;
        fprintf(stdout, "WASM_HOST_LOADED uuid=%s origin=%s\n", ctx->uuid_str, ctx->origin);
        fflush(stdout);
        if (webView) {
            SEL sel_wpid = sel_registerName("_webProcessIdentifier");
            if (msg_bool_sel(webView, sel_registerName("respondsToSelector:"), sel_wpid)) {
                int wpid = msg_int(webView, sel_wpid);
                if (wpid > 0 && wpid != (int)getpid()) {
                    fprintf(stdout, "WASM_HOST_WEB_PID pid=%d\n", wpid);
                    fflush(stdout);
                }
            }
        }
    }
    if (ctx->self_test && ctx->stage == ST_WAIT_LOAD) {
        ctx->stage = ST_POLL_WASM;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 20);
    }
}

static int is_nsurl_cancelled_error(id error)
{
    if (!error) {
        return 0;
    }
    id dom_ns = msg_id(error, sel_registerName("domain"));
    const char *dom = nsstring_utf8(dom_ns);
    long code = msg_long(error, sel_registerName("code"));
    return (dom && strcmp(dom, "NSURLErrorDomain") == 0 && code == -999L) ? 1 : 0;
}

static int is_nav_policy_cancel_error(id error)
{
    if (is_nsurl_cancelled_error(error)) {
        return 1;
    }
    if (!error) {
        return 0;
    }
    id dom_ns = msg_id(error, sel_registerName("domain"));
    const char *dom = nsstring_utf8(dom_ns);
    long code = msg_long(error, sel_registerName("code"));
    if (dom && strcmp(dom, "WebKitErrorDomain") == 0 && code == 102L) {
        return 1;
    }
    return 0;
}

static void nav_did_fail(id self, SEL _cmd, id webView, id navigation, id error)
{
    (void)self;
    (void)_cmd;
    (void)webView;

    X0xHostContext *ctx = g_ctx;
    if (!ctx || ctx->stopping) {
        return;
    }

    /* Before the target origin has loaded (and only when no navigation policy denial
     * has occurred — any policy-denied navigation always falls through and fails closed):
     * 1. Ignore stale failures while an initial-load retry timer is already pending.
     * 2. Ignore failures belonging to superseded/non-target navigations (e.g. initial
     *    about:blank or a superseded provisional navigation).
     * 3. Retry strictly bounded transient NSURLErrorDomain:-999 cancellations when
     *    the renderer has not crashed and enough timeout budget remains; every other
     *    error (including WebKitErrorDomain:102, -1003, -1004, or retries exhausted)
     *    fails closed immediately. */
    if (!ctx->load_finished && !ctx->initial_load_succeeded && ctx->nav_denied_count == 0) {
        if (ctx->nav_retry_pending) {
            return;
        }
        if (navigation != NULL && ctx->target_navigation != NULL && navigation != ctx->target_navigation) {
            return;
        }
        if (is_nsurl_cancelled_error(error)
            && !ctx->renderer_crashed
            && !ctx->stopping
            && (!ctx->self_test || ctx->stage == ST_WAIT_LOAD)
            && ctx->webview != NULL
            && ctx->slot != NULL
            && ctx->initial_nav_retry_count < X0X_MAC_INITIAL_NAV_MAX_RETRIES) {
            uint64_t backoff_ms = (ctx->initial_nav_retry_count == 0) ? 150u : 350u;
            int has_budget = 1;
            if (ctx->timeout_ms > 0u) {
                uint64_t now_ms = monotonic_ms();
                uint64_t elapsed_ms = (now_ms >= ctx->start_monotonic_ms)
                    ? (now_ms - ctx->start_monotonic_ms)
                    : 0u;
                if (elapsed_ms + backoff_ms + 1500u >= (uint64_t)ctx->timeout_ms) {
                    has_budget = 0;
                }
            }
            if (has_budget) {
                ctx->initial_nav_retry_count++;
                ctx->nav_retry_pending = 1;
                set_target_navigation(ctx, NULL);
                dispatch_time_t when = dispatch_time(
                    DISPATCH_TIME_NOW, (int64_t)backoff_ms * NSEC_PER_MSEC);
                dispatch_after_f(
                    when,
                    dispatch_get_main_queue(),
                    ctx_slot_retain(ctx->slot),
                    retry_initial_nav_slot);
                return;
            }
        }
    }

    if (ctx->self_test) {
        /* Ignore cancellation errors raised when our own policy cancels an external nav! */
        if (ctx->stage >= ST_POPUP_AND_EXT_NAV) {
            return;
        }
        if (!ctx->load_finished) {
            ctx->load_failed = 1;
            format_nserror(error, "nav", ctx->load_err, sizeof(ctx->load_err));
            finalize_self_test(ctx);
        }
        return;
    }

    /* Normal mode:
     * - Before initial load succeeds, ANY non-retried provisional or committed navigation
     *   error fails closed and stops the runloop with X0X_WASM_ERR_LOAD_FAILED.
     * - After initial load succeeded, ignore NSURLErrorCancelled (-999) and
     *   WebKitErrorFrameLoadInterruptedByPolicyChange (102) raised when our own
     *   navigation policy blocks an off-origin click or download. */
    if (ctx->initial_load_succeeded && is_nav_policy_cancel_error(error)) {
        return;
    }
    ctx->load_failed = 1;
    format_nserror(error, "nav", ctx->load_err, sizeof(ctx->load_err));
    snprintf(ctx->report, sizeof(ctx->report), "%s", ctx->load_err);
    ctx->return_code = X0X_WASM_ERR_LOAD_FAILED;
    stop_app_on_main(ctx);
}

static void nav_process_terminated(id self, SEL _cmd, id webView)
{
    (void)self;
    (void)_cmd;
    (void)webView;

    X0xHostContext *ctx = g_ctx;
    fprintf(stderr, "WASM_HOST_RENDERER_TERMINATED\n");
    fflush(stderr);
    if (ctx && !ctx->stopping) {
        ctx->renderer_crashed = 1;
        if (ctx->self_test) {
            finalize_self_test(ctx);
        } else {
            ctx->return_code = X0X_WASM_ERR_RENDERER_CRASHED;
            stop_app_on_main(ctx);
        }
    }
}

static id ui_create_webview(
    id self, SEL _cmd, id webView, id config, id navAction, id features)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)config;
    (void)navAction;
    (void)features;
    if (g_ctx) {
        g_ctx->popup_delegate_denied_count++;
    }
    return NULL;
}

static void ui_request_media_permission(
    id self, SEL _cmd, id webView, id origin, id frame, long captureType, void *decisionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)frame;

    long decision = X0X_WK_PERM_DENY;
    X0xHostContext *ctx = g_ctx;
    if (ctx != NULL && origin != NULL) {
        id proto_ns = msg_id(origin, sel_registerName("protocol"));
        id host_ns = msg_id(origin, sel_registerName("host"));
        long orig_port = msg_long(origin, sel_registerName("port"));
        const char *proto = nsstring_utf8(proto_ns);
        const char *host = nsstring_utf8(host_ns);

        int32_t verdict = x0x_wasm_host_check_media_permission(
            (const uint8_t *)ctx->label, strlen(ctx->label),
            ctx->port,
            (const uint8_t *)(proto ? proto : ""), proto ? strlen(proto) : 0u,
            (const uint8_t *)(host ? host : ""), host ? strlen(host) : 0u,
            (int64_t)orig_port,
            (uint32_t)captureType,
            (uint32_t)ctx->allow_camera,
            (uint32_t)ctx->allow_microphone);

        if (verdict == X0X_WASM_PERM_GRANT) {
            decision = X0X_WK_PERM_GRANT;
            ctx->media_delegate_granted_count++;
        } else {
            ctx->media_delegate_denied_count++;
            if (!ctx->in_native_perm_hook) {
                ctx->media_delegate_via_webkit = 1;
            }
        }
    }

    if (decisionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)decisionHandler;
        ((x0x_block_long_fn)blk->invoke)(decisionHandler, decision);
    }
}

static void ui_deny_permission_decision(
    id self, SEL _cmd, id webView, id origin, id frame, void *decisionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)origin;
    (void)frame;
    if (g_ctx) {
        g_ctx->geo_delegate_denied_count++;
    }
    if (decisionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)decisionHandler;
        ((x0x_block_long_fn)blk->invoke)(decisionHandler, X0X_WK_PERM_DENY);
    }
}

static void ui_deny_display_permission_audio(
    id self, SEL _cmd, id webView, id origin, id frame, _Bool withSystemAudio, void *decisionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)origin;
    (void)frame;
    (void)withSystemAudio;
    if (g_ctx) {
        g_ctx->display_delegate_denied_count++;
    }
    if (decisionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)decisionHandler;
        ((x0x_block_long_fn)blk->invoke)(decisionHandler, X0X_WK_DISPLAY_PERM_DENY);
    }
}

static void ui_deny_display_permission(
    id self, SEL _cmd, id webView, id origin, id frame, void *decisionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)origin;
    (void)frame;
    if (g_ctx) {
        g_ctx->display_delegate_denied_count++;
    }
    if (decisionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)decisionHandler;
        ((x0x_block_long_fn)blk->invoke)(decisionHandler, X0X_WK_DISPLAY_PERM_DENY);
    }
}

static void ui_deny_open_panel(
    id self, SEL _cmd, id webView, id params, id frame, void *completionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)params;
    (void)frame;
    if (completionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)completionHandler;
        ((x0x_block_id_fn)blk->invoke)(completionHandler, NULL);
    }
}

static void ui_js_alert(
    id self, SEL _cmd, id webView, id message, id frame, void *completionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)message;
    (void)frame;
    if (completionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)completionHandler;
        ((x0x_block_void_fn)blk->invoke)(completionHandler);
    }
}

static void ui_js_confirm(
    id self, SEL _cmd, id webView, id message, id frame, void *completionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)message;
    (void)frame;
    if (completionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)completionHandler;
        ((x0x_block_bool_fn)blk->invoke)(completionHandler, 0);
    }
}

static void ui_js_text_input(
    id self, SEL _cmd, id webView, id prompt, id defaultText, id frame, void *completionHandler)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)prompt;
    (void)defaultText;
    (void)frame;
    if (completionHandler != NULL) {
        struct x0x_block_header *blk = (struct x0x_block_header *)completionHandler;
        ((x0x_block_id_fn)blk->invoke)(completionHandler, NULL);
    }
}

static void win_will_close(id self, SEL _cmd, id notification)
{
    (void)self;
    (void)_cmd;
    (void)notification;
    if (g_ctx && !g_ctx->stopping) {
        g_ctx->return_code = X0X_WASM_OK;
        stop_app_on_main(g_ctx);
    }
}

static int ensure_delegate_classes_registered(void)
{
    pthread_mutex_lock(&g_init_mu);
    if (g_classes_registered) {
        pthread_mutex_unlock(&g_init_mu);
        return 1;
    }

    Class ns_object = objc_getClass("NSObject");
    if (!ns_object) {
        pthread_mutex_unlock(&g_init_mu);
        return 0;
    }

    Class nav_cls = objc_lookUpClass("X0xWasmHostNavDelegate");
    if (!nav_cls) {
        nav_cls = objc_allocateClassPair(ns_object, "X0xWasmHostNavDelegate", 0);
        if (!nav_cls) {
            pthread_mutex_unlock(&g_init_mu);
            return 0;
        }
        int ok = 1;
        ok = ok && class_addMethod(nav_cls, sel_registerName("webView:decidePolicyForNavigationAction:decisionHandler:"), (IMP)nav_decide_action, "v@:@@@");
        ok = ok && class_addMethod(nav_cls, sel_registerName("webView:decidePolicyForNavigationResponse:decisionHandler:"), (IMP)nav_decide_response, "v@:@@@");
        ok = ok && class_addMethod(nav_cls, sel_registerName("webView:didFinishNavigation:"), (IMP)nav_did_finish, "v@:@@");
        ok = ok && class_addMethod(nav_cls, sel_registerName("webView:didFailNavigation:withError:"), (IMP)nav_did_fail, "v@:@@@");
        ok = ok && class_addMethod(nav_cls, sel_registerName("webView:didFailProvisionalNavigation:withError:"), (IMP)nav_did_fail, "v@:@@@");
        ok = ok && class_addMethod(nav_cls, sel_registerName("webViewWebContentProcessDidTerminate:"), (IMP)nav_process_terminated, "v@:@");
        if (!ok) {
            objc_disposeClassPair(nav_cls);
            pthread_mutex_unlock(&g_init_mu);
            return 0;
        }
        objc_registerClassPair(nav_cls);
    }

    Class ui_cls = objc_lookUpClass("X0xWasmHostUIDelegate");
    if (!ui_cls) {
        ui_cls = objc_allocateClassPair(ns_object, "X0xWasmHostUIDelegate", 0);
        if (!ui_cls) {
            pthread_mutex_unlock(&g_init_mu);
            return 0;
        }
        int ok = 1;
        ok = ok && class_addMethod(ui_cls, sel_registerName("webView:createWebViewWithConfiguration:forNavigationAction:windowFeatures:"), (IMP)ui_create_webview, "@@:@@@@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("webView:requestMediaCapturePermissionForOrigin:initiatedByFrame:type:decisionHandler:"), (IMP)ui_request_media_permission, "v@:@@@q@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("webView:requestGeolocationPermissionForOrigin:initiatedByFrame:decisionHandler:"), (IMP)ui_deny_permission_decision, "v@:@@@@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("webView:requestDeviceOrientationAndMotionPermissionForOrigin:initiatedByFrame:decisionHandler:"), (IMP)ui_deny_permission_decision, "v@:@@@@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("_webView:requestDisplayCapturePermissionForOrigin:initiatedByFrame:withSystemAudio:decisionHandler:"), (IMP)ui_deny_display_permission_audio, "v@:@@@B@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("_webView:requestDisplayCapturePermissionForOrigin:initiatedByFrame:decisionHandler:"), (IMP)ui_deny_display_permission, "v@:@@@@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("webView:runOpenPanelWithParameters:initiatedByFrame:completionHandler:"), (IMP)ui_deny_open_panel, "v@:@@@@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("webView:runJavaScriptAlertPanelWithMessage:initiatedByFrame:completionHandler:"), (IMP)ui_js_alert, "v@:@@@@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("webView:runJavaScriptConfirmPanelWithMessage:initiatedByFrame:completionHandler:"), (IMP)ui_js_confirm, "v@:@@@@");
        ok = ok && class_addMethod(ui_cls, sel_registerName("webView:runJavaScriptTextInputPanelWithPrompt:defaultText:initiatedByFrame:completionHandler:"), (IMP)ui_js_text_input, "v@:@@@@@");
        if (!ok) {
            objc_disposeClassPair(ui_cls);
            pthread_mutex_unlock(&g_init_mu);
            return 0;
        }
        objc_registerClassPair(ui_cls);
    }

    Class win_cls = objc_lookUpClass("X0xWasmHostWindowDelegate");
    if (!win_cls) {
        win_cls = objc_allocateClassPair(ns_object, "X0xWasmHostWindowDelegate", 0);
        if (!win_cls) {
            pthread_mutex_unlock(&g_init_mu);
            return 0;
        }
        if (!class_addMethod(win_cls, sel_registerName("windowWillClose:"), (IMP)win_will_close, "v@:@")) {
            objc_disposeClassPair(win_cls);
            pthread_mutex_unlock(&g_init_mu);
            return 0;
        }
        objc_registerClassPair(win_cls);
    }

    g_classes_registered = 1;
    pthread_mutex_unlock(&g_init_mu);
    return 1;
}

/* ========================================================================= */
/* Process-local loopback SOCKS5 forwarder (exact <label>.localhost:<port>)  */
/*                                                                           */
/* Maps ONLY the exact validated `<52-char-label>.localhost:<port>` to       */
/* `127.0.0.1:<port>` (with `[::1]:<port>` fallback) via the public macOS    */
/* 14+ `WKWebsiteDataStore.proxyConfigurations` + `Network.framework`        */
/* SOCKS5 API so macOS 15 (whose `mDNSResponder` does not synthesize         */
/* loopback records for `*.localhost` subdomains) loads the exact D2 origin  */
/* without `-1003`, without editing `/etc/hosts`, and without touching any   */
/* other host. Requires per-launch 128-bit RFC 1929 credentials from         */
/* `arc4random_buf`, rejects non-loopback peers, rejects non-DOMAINNAME      */
/* targets, and rejects any host or port other than `<label>.localhost:port`.*/
/* ========================================================================= */

#define X0X_SOCKS_MAX_CONNS 64
#define X0X_SOCKS_BUF_CAP   8192u

typedef enum {
    SOCKS_FREE = 0,
    SOCKS_GREET,
    SOCKS_AUTH,
    SOCKS_REQ,
    SOCKS_CONNECTING,
    SOCKS_RELAY
} X0xSocksState;

typedef struct {
    X0xSocksState state;
    int cfd;
    int ufd;
    int tried_ipv6;
    time_t started_at;

    uint8_t c_in[600];
    size_t c_in_len;
    uint8_t c_out[64];
    size_t c_out_len;
    size_t c_out_off;
    int close_after_out;

    uint8_t c2u[X0X_SOCKS_BUF_CAP];
    size_t c2u_len;
    size_t c2u_off;
    uint8_t u2c[X0X_SOCKS_BUF_CAP];
    size_t u2c_len;
    size_t u2c_off;
    int c_eof;
    int u_eof;
    int c_shut_wr;
    int u_shut_wr;
} X0xSocksConn;

static int ct_eq_bytes(const uint8_t *a, size_t alen, const uint8_t *b, size_t blen)
{
    if (alen != blen) {
        return 0;
    }
    uint8_t diff = 0u;
    for (size_t i = 0u; i < alen; ++i) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0u;
}

static void set_fd_nonblock_cloexec(int fd, int is_sock)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    int fdflags = fcntl(fd, F_GETFD, 0);
    if (fdflags >= 0) {
        (void)fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC);
    }
    if (is_sock) {
        int one = 1;
        (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    }
}

static void socks_conn_close(X0xSocksConn *c)
{
    if (c->cfd >= 0) {
        close(c->cfd);
    }
    if (c->ufd >= 0) {
        close(c->ufd);
    }
    memset(c, 0, sizeof(*c));
    c->cfd = -1;
    c->ufd = -1;
    c->state = SOCKS_FREE;
}

static void socks_queue_reply(X0xSocksConn *c, const uint8_t *buf, size_t len, int close_after)
{
    if (c->c_out_off > 0u && c->c_out_off < c->c_out_len) {
        memmove(c->c_out, c->c_out + c->c_out_off, c->c_out_len - c->c_out_off);
        c->c_out_len -= c->c_out_off;
        c->c_out_off = 0u;
    } else if (c->c_out_off >= c->c_out_len) {
        c->c_out_off = 0u;
        c->c_out_len = 0u;
    }
    if (len > sizeof(c->c_out) - c->c_out_len) {
        socks_conn_close(c);
        return;
    }
    memcpy(c->c_out + c->c_out_len, buf, len);
    c->c_out_len += len;
    if (close_after) {
        c->close_after_out = 1;
    }
}

static void socks_consume_in(X0xSocksConn *c, size_t n)
{
    if (n >= c->c_in_len) {
        c->c_in_len = 0u;
        return;
    }
    memmove(c->c_in, c->c_in + n, c->c_in_len - n);
    c->c_in_len -= n;
}

static int socks_start_upstream(X0xSocksConn *c, uint16_t port, int use_ipv6)
{
    int fd = socket(use_ipv6 ? AF_INET6 : AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    set_fd_nonblock_cloexec(fd, 1);

    int rc;
    if (!use_ipv6) {
        struct sockaddr_in sa;
        memset(&sa, 0, sizeof(sa));
        sa.sin_family = AF_INET;
        sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        sa.sin_port = htons(port);
        rc = connect(fd, (const struct sockaddr *)&sa, sizeof(sa));
    } else {
        struct sockaddr_in6 sa6;
        memset(&sa6, 0, sizeof(sa6));
        sa6.sin6_family = AF_INET6;
        sa6.sin6_addr = in6addr_loopback;
        sa6.sin6_port = htons(port);
        rc = connect(fd, (const struct sockaddr *)&sa6, sizeof(sa6));
    }
    if (rc == 0 || errno == EINPROGRESS) {
        c->ufd = fd;
        c->tried_ipv6 = use_ipv6;
        c->state = SOCKS_CONNECTING;
        return 0;
    }
    close(fd);
    return -1;
}

static void socks_handle_handshake(X0xHostContext *ctx, X0xSocksConn *c)
{
    for (;;) {
        if (c->state == SOCKS_GREET) {
            if (c->c_in_len < 2u) {
                return;
            }
            if (c->c_in[0] != 0x05u) {
                socks_conn_close(c);
                return;
            }
            size_t nmethods = (size_t)c->c_in[1];
            if (c->c_in_len < 2u + nmethods) {
                return;
            }
            int has_userpass = 0;
            for (size_t i = 0u; i < nmethods; ++i) {
                if (c->c_in[2u + i] == 0x02u) {
                    has_userpass = 1;
                    break;
                }
            }
            socks_consume_in(c, 2u + nmethods);
            if (!has_userpass) {
                c->c_in_len = 0u;
                static const uint8_t kNoMethod[2] = {0x05u, 0xFFu};
                socks_queue_reply(c, kNoMethod, sizeof(kNoMethod), 1);
                return;
            }
            static const uint8_t kUseUserPass[2] = {0x05u, 0x02u};
            socks_queue_reply(c, kUseUserPass, sizeof(kUseUserPass), 0);
            if (c->state == SOCKS_FREE) {
                return;
            }
            c->state = SOCKS_AUTH;
            continue;
        }

        if (c->state == SOCKS_AUTH) {
            if (c->c_in_len < 2u) {
                return;
            }
            if (c->c_in[0] != 0x01u) {
                socks_conn_close(c);
                return;
            }
            size_t ulen = (size_t)c->c_in[1];
            if (c->c_in_len < 3u + ulen) {
                return;
            }
            size_t plen = (size_t)c->c_in[2u + ulen];
            if (c->c_in_len < 3u + ulen + plen) {
                return;
            }
            int user_ok = ct_eq_bytes(c->c_in + 2u, ulen, (const uint8_t *)ctx->socks_user, strlen(ctx->socks_user));
            int pass_ok = ct_eq_bytes(c->c_in + 3u + ulen, plen, (const uint8_t *)ctx->socks_pass, strlen(ctx->socks_pass));
            socks_consume_in(c, 3u + ulen + plen);
            if (!user_ok || !pass_ok) {
                c->c_in_len = 0u;
                static const uint8_t kAuthFail[2] = {0x01u, 0x01u};
                socks_queue_reply(c, kAuthFail, sizeof(kAuthFail), 1);
                return;
            }
            static const uint8_t kAuthOk[2] = {0x01u, 0x00u};
            socks_queue_reply(c, kAuthOk, sizeof(kAuthOk), 0);
            if (c->state == SOCKS_FREE) {
                return;
            }
            c->state = SOCKS_REQ;
            continue;
        }

        if (c->state == SOCKS_REQ) {
            if (c->c_in_len < 5u) {
                return;
            }
            uint8_t ver = c->c_in[0];
            uint8_t cmd = c->c_in[1];
            uint8_t rsv = c->c_in[2];
            uint8_t atyp = c->c_in[3];
            if (ver != 0x05u || cmd != 0x01u || rsv != 0x00u || atyp != 0x03u) {
                static const uint8_t kNotAllowed[10] = {0x05u, 0x02u, 0x00u, 0x01u, 0, 0, 0, 0, 0, 0};
                c->c_in_len = 0u;
                socks_queue_reply(c, kNotAllowed, sizeof(kNotAllowed), 1);
                return;
            }
            size_t dlen = (size_t)c->c_in[4];
            if (c->c_in_len < 5u + dlen + 2u) {
                return;
            }
            int has_nul = (memchr(c->c_in + 5u, '\0', dlen) != NULL);
            char req_host[260];
            memcpy(req_host, c->c_in + 5u, dlen);
            req_host[dlen] = '\0';
            uint16_t dport = (uint16_t)(((uint16_t)c->c_in[5u + dlen] << 8) | (uint16_t)c->c_in[6u + dlen]);
            socks_consume_in(c, 5u + dlen + 2u);

            /* Strictly enforce exact `<52-char-label>.localhost` (exact byte length, no embedded NUL)
             * and exact `<port>`. */
            size_t expected_len = strlen(ctx->expected_host);
            if (has_nul || dlen != expected_len || !eq_str_ci(req_host, ctx->expected_host) || dport != ctx->port) {
                c->c_in_len = 0u;
                static const uint8_t kNotAllowed[10] = {0x05u, 0x02u, 0x00u, 0x01u, 0, 0, 0, 0, 0, 0};
                socks_queue_reply(c, kNotAllowed, sizeof(kNotAllowed), 1);
                return;
            }

            /* Preserve any application bytes pipelined immediately after SOCKS5 CONNECT. */
            if (c->c_in_len > 0u) {
                if (c->c_in_len > X0X_SOCKS_BUF_CAP - c->c2u_len) {
                    socks_conn_close(c);
                    return;
                }
                memcpy(c->c2u + c->c2u_len, c->c_in, c->c_in_len);
                c->c2u_len += c->c_in_len;
                c->c_in_len = 0u;
            }

            atomic_fetch_add_explicit(&ctx->socks_hits, 1, memory_order_relaxed);
            if (socks_start_upstream(c, ctx->port, 0) != 0) {
                if (socks_start_upstream(c, ctx->port, 1) != 0) {
                    static const uint8_t kRefused[10] = {0x05u, 0x05u, 0x00u, 0x01u, 0, 0, 0, 0, 0, 0};
                    socks_queue_reply(c, kRefused, sizeof(kRefused), 1);
                }
            }
            return;
        }

        return;
    }
}

static void *socks_proxy_main(void *arg)
{
    X0xHostContext *ctx = (X0xHostContext *)arg;
    X0xSocksConn *conns = (X0xSocksConn *)ctx->socks_conns;
    if (!conns) {
        return NULL;
    }
    for (int i = 0; i < X0X_SOCKS_MAX_CONNS; ++i) {
        memset(&conns[i], 0, sizeof(conns[i]));
        conns[i].cfd = -1;
        conns[i].ufd = -1;
        conns[i].state = SOCKS_FREE;
    }

    struct pollfd pfds[2 + 2 * X0X_SOCKS_MAX_CONNS];
    int pfd_conn[2 + 2 * X0X_SOCKS_MAX_CONNS];
    int pfd_is_up[2 + 2 * X0X_SOCKS_MAX_CONNS];

    for (;;) {
        nfds_t nfds = 0;
        pfds[nfds].fd = ctx->socks_wake_pipe[0];
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        pfd_conn[nfds] = -1;
        pfd_is_up[nfds] = 0;
        nfds++;

        pfds[nfds].fd = ctx->socks_listen_fd;
        pfds[nfds].events = POLLIN;
        pfds[nfds].revents = 0;
        pfd_conn[nfds] = -1;
        pfd_is_up[nfds] = 0;
        nfds++;

        for (int i = 0; i < X0X_SOCKS_MAX_CONNS; ++i) {
            X0xSocksConn *c = &conns[i];
            if (c->state == SOCKS_FREE) {
                continue;
            }
            if (c->cfd >= 0) {
                short ev = 0;
                if (c->c_out_off < c->c_out_len) {
                    ev |= POLLOUT;
                } else if (c->state == SOCKS_GREET || c->state == SOCKS_AUTH || c->state == SOCKS_REQ) {
                    ev |= POLLIN;
                } else if (c->state == SOCKS_RELAY) {
                    if (!c->c_eof && c->c2u_len < X0X_SOCKS_BUF_CAP) {
                        ev |= POLLIN;
                    }
                    if (c->c_out_off == c->c_out_len && c->u2c_off < c->u2c_len) {
                        ev |= POLLOUT;
                    }
                }
                if (ev != 0) {
                    pfds[nfds].fd = c->cfd;
                    pfds[nfds].events = ev;
                    pfds[nfds].revents = 0;
                    pfd_conn[nfds] = i;
                    pfd_is_up[nfds] = 0;
                    nfds++;
                }
            }
            if (c->ufd >= 0) {
                short ev = 0;
                if (c->state == SOCKS_CONNECTING) {
                    ev |= POLLOUT;
                } else if (c->state == SOCKS_RELAY) {
                    if (!c->u_eof && c->u2c_len < X0X_SOCKS_BUF_CAP) {
                        ev |= POLLIN;
                    }
                    if (c->c2u_off < c->c2u_len) {
                        ev |= POLLOUT;
                    }
                }
                if (ev != 0) {
                    pfds[nfds].fd = c->ufd;
                    pfds[nfds].events = ev;
                    pfds[nfds].revents = 0;
                    pfd_conn[nfds] = i;
                    pfd_is_up[nfds] = 1;
                    nfds++;
                }
            }
        }

        int prc = poll(pfds, nfds, 250);
        if (prc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }

        if (pfds[0].revents != 0) {
            break;
        }

        /* Accept new loopback client connections. */
        if (pfds[1].revents & POLLIN) {
            for (;;) {
                struct sockaddr_in peer;
                socklen_t plen = sizeof(peer);
                int cfd = accept(ctx->socks_listen_fd, (struct sockaddr *)&peer, &plen);
                if (cfd < 0) {
                    break;
                }
                if (peer.sin_family != AF_INET || peer.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
                    close(cfd);
                    continue;
                }
                int slot = -1;
                for (int i = 0; i < X0X_SOCKS_MAX_CONNS; ++i) {
                    if (conns[i].state == SOCKS_FREE) {
                        slot = i;
                        break;
                    }
                }
                if (slot < 0) {
                    close(cfd);
                    continue;
                }
                set_fd_nonblock_cloexec(cfd, 1);
                conns[slot].state = SOCKS_GREET;
                conns[slot].cfd = cfd;
                conns[slot].ufd = -1;
                conns[slot].started_at = time(NULL);
            }
        }

        /* Process connection events. */
        for (nfds_t k = 2; k < nfds; ++k) {
            short rev = pfds[k].revents;
            if (rev == 0) {
                continue;
            }
            int idx = pfd_conn[k];
            if (idx < 0 || idx >= X0X_SOCKS_MAX_CONNS) {
                continue;
            }
            X0xSocksConn *c = &conns[idx];
            if (c->state == SOCKS_FREE) {
                continue;
            }

            if (!pfd_is_up[k]) {
                /* Client socket event */
                if (rev & (POLLERR | POLLNVAL)) {
                    socks_conn_close(c);
                    continue;
                }
                if ((rev & POLLOUT) && c->c_out_off < c->c_out_len) {
                    ssize_t w = write(c->cfd, c->c_out + c->c_out_off, c->c_out_len - c->c_out_off);
                    if (w > 0) {
                        c->c_out_off += (size_t)w;
                        if (c->c_out_off == c->c_out_len) {
                            c->c_out_off = 0u;
                            c->c_out_len = 0u;
                            if (c->close_after_out) {
                                socks_conn_close(c);
                                continue;
                            }
                        }
                    } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                        socks_conn_close(c);
                        continue;
                    }
                }
                if (c->state == SOCKS_GREET || c->state == SOCKS_AUTH || c->state == SOCKS_REQ) {
                    if (c->c_out_off == c->c_out_len && (rev & (POLLIN | POLLHUP))) {
                        size_t space = sizeof(c->c_in) - c->c_in_len;
                        if (space == 0u) {
                            socks_conn_close(c);
                            continue;
                        }
                        ssize_t r = read(c->cfd, c->c_in + c->c_in_len, space);
                        if (r > 0) {
                            c->c_in_len += (size_t)r;
                            socks_handle_handshake(ctx, c);
                        } else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                            socks_conn_close(c);
                            continue;
                        }
                    }
                } else if (c->state == SOCKS_RELAY) {
                    /* Strict ordering guard: never interleave upstream u2c bytes with a
                     * partially written SOCKS5 reply still draining from c_out. */
                    if ((rev & POLLOUT) && c->c_out_off == c->c_out_len && c->u2c_off < c->u2c_len) {
                        ssize_t w = write(c->cfd, c->u2c + c->u2c_off, c->u2c_len - c->u2c_off);
                        if (w > 0) {
                            c->u2c_off += (size_t)w;
                            if (c->u2c_off == c->u2c_len) {
                                c->u2c_off = 0u;
                                c->u2c_len = 0u;
                            }
                        } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                            socks_conn_close(c);
                            continue;
                        }
                    }
                    if ((rev & (POLLIN | POLLHUP)) && !c->c_eof && c->c2u_len < X0X_SOCKS_BUF_CAP) {
                        ssize_t r = read(c->cfd, c->c2u + c->c2u_len, X0X_SOCKS_BUF_CAP - c->c2u_len);
                        if (r > 0) {
                            c->c2u_len += (size_t)r;
                        } else if (r == 0) {
                            c->c_eof = 1;
                        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                            socks_conn_close(c);
                            continue;
                        }
                    }
                }
            } else {
                /* Upstream socket event */
                if (c->state == SOCKS_CONNECTING) {
                    int so_err = 0;
                    socklen_t sl = sizeof(so_err);
                    if (getsockopt(c->ufd, SOL_SOCKET, SO_ERROR, &so_err, &sl) != 0) {
                        so_err = ECONNREFUSED;
                    }
                    if (so_err != 0) {
                        close(c->ufd);
                        c->ufd = -1;
                        if (!c->tried_ipv6 && socks_start_upstream(c, ctx->port, 1) == 0) {
                            continue;
                        }
                        static const uint8_t kRefused[10] = {0x05u, 0x05u, 0x00u, 0x01u, 0, 0, 0, 0, 0, 0};
                        socks_queue_reply(c, kRefused, sizeof(kRefused), 1);
                        continue;
                    }
                    uint8_t okrep[10] = {
                        0x05u, 0x00u, 0x00u, 0x01u, 127u, 0u, 0u, 1u,
                        (uint8_t)(ctx->port >> 8), (uint8_t)(ctx->port & 0xFFu)
                    };
                    socks_queue_reply(c, okrep, sizeof(okrep), 0);
                    c->state = SOCKS_RELAY;
                    continue;
                }
                if (rev & (POLLERR | POLLNVAL)) {
                    socks_conn_close(c);
                    continue;
                }
                if (c->state == SOCKS_RELAY) {
                    if ((rev & POLLOUT) && c->c2u_off < c->c2u_len) {
                        ssize_t w = write(c->ufd, c->c2u + c->c2u_off, c->c2u_len - c->c2u_off);
                        if (w > 0) {
                            c->c2u_off += (size_t)w;
                            if (c->c2u_off == c->c2u_len) {
                                c->c2u_off = 0u;
                                c->c2u_len = 0u;
                            }
                        } else if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                            socks_conn_close(c);
                            continue;
                        }
                    }
                    if ((rev & (POLLIN | POLLHUP)) && !c->u_eof && c->u2c_len < X0X_SOCKS_BUF_CAP) {
                        ssize_t r = read(c->ufd, c->u2c + c->u2c_len, X0X_SOCKS_BUF_CAP - c->u2c_len);
                        if (r > 0) {
                            c->u2c_len += (size_t)r;
                        } else if (r == 0) {
                            c->u_eof = 1;
                        } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                            socks_conn_close(c);
                            continue;
                        }
                    }
                }
            }
        }

        /* Reap stale handshakes and propagate half-closes cleanly. */
        time_t now = time(NULL);
        for (int i = 0; i < X0X_SOCKS_MAX_CONNS; ++i) {
            X0xSocksConn *c = &conns[i];
            if (c->state == SOCKS_FREE) {
                continue;
            }
            if (c->state != SOCKS_RELAY && now - c->started_at >= 3) {
                socks_conn_close(c);
                continue;
            }
            if (c->state == SOCKS_RELAY) {
                if (c->c_eof && c->c2u_off == c->c2u_len && !c->u_shut_wr) {
                    (void)shutdown(c->ufd, SHUT_WR);
                    c->u_shut_wr = 1;
                }
                if (c->u_eof && c->u2c_off == c->u2c_len && c->c_out_off == c->c_out_len && !c->c_shut_wr) {
                    (void)shutdown(c->cfd, SHUT_WR);
                    c->c_shut_wr = 1;
                }
                if (c->u_shut_wr && c->c_shut_wr) {
                    socks_conn_close(c);
                }
            }
        }
    }

    for (int i = 0; i < X0X_SOCKS_MAX_CONNS; ++i) {
        if (conns[i].state != SOCKS_FREE) {
            socks_conn_close(&conns[i]);
        }
    }
    return NULL;
}

static int start_loopback_socks_proxy(X0xHostContext *ctx)
{
    uint8_t raw[16];
    arc4random_buf(raw, sizeof(raw));
    static const char kHex[] = "0123456789abcdef";
    snprintf(ctx->socks_user, sizeof(ctx->socks_user), "x0x");
    for (size_t i = 0u; i < sizeof(raw); ++i) {
        ctx->socks_pass[i * 2u] = kHex[(raw[i] >> 4) & 0x0Fu];
        ctx->socks_pass[i * 2u + 1u] = kHex[raw[i] & 0x0Fu];
    }
    ctx->socks_pass[sizeof(raw) * 2u] = '\0';

    if (pipe(ctx->socks_wake_pipe) != 0) {
        return 0;
    }
    set_fd_nonblock_cloexec(ctx->socks_wake_pipe[0], 0);
    set_fd_nonblock_cloexec(ctx->socks_wake_pipe[1], 0);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) {
        return 0;
    }
    set_fd_nonblock_cloexec(lfd, 1);

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port = 0;
    if (bind(lfd, (const struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(lfd, 64) != 0) {
        close(lfd);
        return 0;
    }
    socklen_t slen = sizeof(sa);
    if (getsockname(lfd, (struct sockaddr *)&sa, &slen) != 0 || sa.sin_port == 0) {
        close(lfd);
        return 0;
    }
    ctx->socks_listen_fd = lfd;
    ctx->socks_port = ntohs(sa.sin_port);

    ctx->socks_conns = calloc(X0X_SOCKS_MAX_CONNS, sizeof(X0xSocksConn));
    if (!ctx->socks_conns) {
        close(lfd);
        ctx->socks_listen_fd = -1;
        return 0;
    }

    if (pthread_create(&ctx->socks_thread, NULL, socks_proxy_main, ctx) != 0) {
        free(ctx->socks_conns);
        ctx->socks_conns = NULL;
        close(lfd);
        ctx->socks_listen_fd = -1;
        return 0;
    }
    ctx->socks_thread_started = 1;
    return 1;
}

static void stop_loopback_socks_proxy(X0xHostContext *ctx)
{
    if (ctx->socks_thread_started) {
        uint8_t b = 1u;
        (void)write(ctx->socks_wake_pipe[1], &b, 1u);
        pthread_join(ctx->socks_thread, NULL);
        ctx->socks_thread_started = 0;
    }
    if (ctx->socks_conns) {
        free(ctx->socks_conns);
        ctx->socks_conns = NULL;
    }
    if (ctx->socks_listen_fd >= 0) {
        close(ctx->socks_listen_fd);
        ctx->socks_listen_fd = -1;
    }
    if (ctx->socks_wake_pipe[0] >= 0) {
        close(ctx->socks_wake_pipe[0]);
        ctx->socks_wake_pipe[0] = -1;
    }
    if (ctx->socks_wake_pipe[1] >= 0) {
        close(ctx->socks_wake_pipe[1]);
        ctx->socks_wake_pipe[1] = -1;
    }
}

/* ========================================================================= */
/* Stdin EOF / QUIT watcher thread (normal mode parent-death exit)           */
/* ========================================================================= */

static void *stdin_watcher_main(void *arg)
{
    X0xHostContext *ctx = (X0xHostContext *)arg;
    char line[128];
    size_t line_len = 0u;

    struct pollfd fds[2];
    fds[0].fd = STDIN_FILENO;
    fds[0].events = POLLIN;
    fds[1].fd = ctx->wake_pipe[0];
    fds[1].events = POLLIN;

    for (;;) {
        int rc = poll(fds, 2, 250);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (fds[1].revents != 0) {
            break;
        }
        if (fds[0].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) {
            char buf[64];
            ssize_t n;
            do {
                n = read(STDIN_FILENO, buf, sizeof(buf));
            } while (n < 0 && errno == EINTR);
            if (n <= 0) {
                /* Stdin EOF (parent died or closed control pipe) -> exit cleanly */
                if (ctx->slot) {
                    dispatch_async_f(dispatch_get_main_queue(), ctx_slot_retain(ctx->slot), stop_app_slot);
                }
                break;
            }
            for (ssize_t i = 0; i < n; ++i) {
                char c = buf[i];
                if (c == '\n' || c == '\r') {
                    line[line_len] = '\0';
                    if (strcmp(line, "QUIT") == 0 || strcmp(line, "SHUTDOWN") == 0) {
                        if (ctx->slot) {
                            dispatch_async_f(dispatch_get_main_queue(), ctx_slot_retain(ctx->slot), stop_app_slot);
                        }
                        return NULL;
                    }
                    line_len = 0u;
                } else if (line_len + 1u < sizeof(line)) {
                    line[line_len++] = c;
                }
            }
        }
    }
    return NULL;
}

/* ========================================================================= */
/* Bounded event-driven WebKit storage flush/close synchronization on exit   */
/*                                                                           */
/* WebKit's SQLiteStorageArea buffers localStorage writes inside an          */
/* uncommitted SQLite WAL transaction (~500 ms commit timer). Before         */
/* exiting, drain the WebContent -> NetworkProcess NetworkStorageManager     */
/* FIFO queue via `callAsyncJavaScript:` in `defaultClientWorld`             */
/* (`navigator.storage.estimate()`, falling back to `evaluateJavaScript:`),  */
/* close WKWebView cleanly (`_close`), and flush/checkpoint the retained     */
/* WKWebsiteDataStore (`_sendNetworkProcessPrepareToSuspend:` with            */
/* `_closeDatabases:` and `fetchDataRecordsOfTypes:completionHandler:`       */
/* fallbacks). Every completion block is promoted to a heap-allocated,       */
/* refcounted `_NSConcreteMallocBlock` (`-[NSBlock copy]`) pointing ONLY to  */
/* a heap-allocated refcounted X0xTeardownBarrier, so a timed-out late       */
/* callback can never dereference freed stack memory or X0xHostContext.      */
/* ========================================================================= */

typedef struct {
    _Atomic uint32_t refs;
    _Atomic int done;
} X0xTeardownBarrier;

typedef struct {
    struct x0x_block_header hdr;
    X0xTeardownBarrier *barrier;
} X0xTeardownBarrierBlock;

static X0xTeardownBarrier *teardown_barrier_create(void)
{
    X0xTeardownBarrier *b = (X0xTeardownBarrier *)calloc(1u, sizeof(X0xTeardownBarrier));
    if (!b) {
        return NULL;
    }
    atomic_init(&b->refs, 1u);
    atomic_init(&b->done, 0);
    return b;
}

static void teardown_barrier_retain(X0xTeardownBarrier *b)
{
    if (b) {
        atomic_fetch_add_explicit(&b->refs, 1u, memory_order_relaxed);
    }
}

static void teardown_barrier_release(X0xTeardownBarrier *b)
{
    if (b && atomic_fetch_sub_explicit(&b->refs, 1u, memory_order_acq_rel) == 1u) {
        free(b);
    }
}

static void teardown_block_copy_helper(void *dst, const void *src)
{
    const X0xTeardownBarrierBlock *src_blk = (const X0xTeardownBarrierBlock *)src;
    X0xTeardownBarrierBlock *dst_blk = (X0xTeardownBarrierBlock *)dst;
    dst_blk->barrier = src_blk->barrier;
    teardown_barrier_retain(dst_blk->barrier);
}

static void teardown_block_dispose_helper(void *src)
{
    X0xTeardownBarrierBlock *blk = (X0xTeardownBarrierBlock *)src;
    if (blk->barrier != NULL) {
        teardown_barrier_release(blk->barrier);
        blk->barrier = NULL;
    }
}

static struct x0x_block_descriptor_cd g_teardown_block_desc = {
    { 0UL, sizeof(X0xTeardownBarrierBlock) },
    teardown_block_copy_helper,
    teardown_block_dispose_helper
};

static void teardown_void_completion(void *block)
{
    X0xTeardownBarrierBlock *blk = (X0xTeardownBarrierBlock *)block;
    if (blk && blk->barrier) {
        atomic_store_explicit(&blk->barrier->done, 1, memory_order_release);
    }
}

static void teardown_id_completion(void *block, id arg)
{
    (void)arg;
    teardown_void_completion(block);
}

static void teardown_eval_js_completion(void *block, id result, id error)
{
    (void)result;
    (void)error;
    teardown_void_completion(block);
}

static id teardown_block_make_heap_copy(
    void *stack_block_isa,
    void (*invoke)(void *, ...),
    X0xTeardownBarrier *barrier)
{
    if (!stack_block_isa || !invoke || !barrier) {
        return NULL;
    }
    X0xTeardownBarrierBlock stack_blk;
    stack_blk.hdr.isa = stack_block_isa;
    stack_blk.hdr.flags = X0X_BLOCK_HAS_COPY_DISPOSE;
    stack_blk.hdr.reserved = 0;
    stack_blk.hdr.invoke = invoke;
    stack_blk.hdr.descriptor = &g_teardown_block_desc.base;
    stack_blk.barrier = barrier;
    return msg_id((id)&stack_blk, sel_registerName("copy"));
}

static void teardown_sleep_bounded_ms(uint64_t rem_ms)
{
    uint64_t sleep_ms = (rem_ms < 10u) ? rem_ms : 10u;
    if (sleep_ms == 0u) {
        sleep_ms = 1u;
    }
    struct timespec slp;
    slp.tv_sec = 0;
    slp.tv_nsec = (long)(sleep_ms * 1000000u);
    nanosleep(&slp, NULL);
}

static int pump_runloop_until_barrier(X0xTeardownBarrier *barrier, uint64_t deadline_ms)
{
    if (!barrier) {
        return 0;
    }

    typedef int32_t (*x0x_cf_runloop_run_in_mode_fn)(
        const void *mode, double seconds, unsigned char return_after_source_handled);
    x0x_cf_runloop_run_in_mode_fn cf_run_in_mode = NULL;
    void *cf_run_sym = dlsym(RTLD_DEFAULT, "CFRunLoopRunInMode");
    if (cf_run_sym != NULL) {
        memcpy(&cf_run_in_mode, &cf_run_sym, sizeof(cf_run_in_mode));
    }
    const void *cf_default_mode = NULL;
    void *cf_mode_sym = dlsym(RTLD_DEFAULT, "kCFRunLoopDefaultMode");
    if (cf_mode_sym != NULL) {
        memcpy(&cf_default_mode, cf_mode_sym, sizeof(cf_default_mode));
    }

    Class cls_rl = NULL;
    Class cls_date = NULL;
    id rl = NULL;
    id rl_mode = NULL;
    if (!cf_run_in_mode || !cf_default_mode) {
        cls_rl = objc_getClass("NSRunLoop");
        cls_date = objc_getClass("NSDate");
        rl = cls_rl ? msg_id((id)cls_rl, sel_registerName("currentRunLoop")) : NULL;
        void *mode_sym = dlsym(RTLD_DEFAULT, "NSDefaultRunLoopMode");
        if (mode_sym != NULL) {
            rl_mode = *(id *)mode_sym;
        }
        if (!rl_mode) {
            rl_mode = nsstring_from_cstr("kCFRunLoopDefaultMode");
        }
    }

    for (;;) {
        if (atomic_load_explicit(&barrier->done, memory_order_acquire) != 0) {
            return 1;
        }
        uint64_t now_ms = monotonic_ms();
        if (now_ms >= deadline_ms) {
            break;
        }
        uint64_t rem_ms = deadline_ms - now_ms;
        double slice_s = (rem_ms < 10u) ? ((double)rem_ms / 1000.0) : 0.01;
        if (cf_run_in_mode != NULL && cf_default_mode != NULL) {
            void *iter_pool = objc_autoreleasePoolPush();
            int32_t rl_res = cf_run_in_mode(cf_default_mode, slice_s, 1u);
            objc_autoreleasePoolPop(iter_pool);
            /* 1 = kCFRunLoopRunFinished, 2 = kCFRunLoopRunStopped: do NOT abandon
             * an unfinished barrier while budget remains (e.g. after Step B closed
             * the window/webview or `[app stop:nil]` stopped the run loop). Sleep
             * briefly to avoid spinning while the XPC/GCD completion arrives. */
            if (rl_res == 1 || rl_res == 2) {
                if (atomic_load_explicit(&barrier->done, memory_order_acquire) != 0) {
                    return 1;
                }
                uint64_t after_ms = monotonic_ms();
                if (after_ms >= deadline_ms) {
                    break;
                }
                teardown_sleep_bounded_ms(deadline_ms - after_ms);
            }
        } else if (rl && cls_date && rl_mode) {
            void *iter_pool = objc_autoreleasePoolPush();
            id limit = msg_id_double((id)cls_date, sel_registerName("dateWithTimeIntervalSinceNow:"), slice_s);
            int ran = 0;
            if (limit) {
                ran = msg_bool_id_id(rl, sel_registerName("runMode:beforeDate:"), rl_mode, limit) ? 1 : 0;
            }
            objc_autoreleasePoolPop(iter_pool);
            if (!ran) {
                if (atomic_load_explicit(&barrier->done, memory_order_acquire) != 0) {
                    return 1;
                }
                uint64_t after_ms = monotonic_ms();
                if (after_ms >= deadline_ms) {
                    break;
                }
                teardown_sleep_bounded_ms(deadline_ms - after_ms);
            }
        } else {
            teardown_sleep_bounded_ms(rem_ms);
        }
    }
    return atomic_load_explicit(&barrier->done, memory_order_acquire) != 0 ? 1 : 0;
}

static void flush_and_close_store_on_main(
    X0xHostContext *ctx,
    id *cfg_ptr,
    id *window_ptr,
    id *webview_ptr,
    id store,
    void *stack_block_isa,
    int startup_failed,
    uint64_t cleanup_start_ms)
{
    int clean_exit = (!startup_failed
                      && !ctx->timed_out
                      && !ctx->load_failed
                      && !ctx->renderer_crashed) ? 1 : 0;
    uint64_t total_budget_ms = clean_exit
        ? (ctx->self_test ? 2000u : 750u)
        : 200u;
    uint64_t total_deadline_ms = cleanup_start_ms + total_budget_ms;

    /* Step A — Drain WebContent -> NetworkProcess FIFO NetworkStorageManager queue
     * in an isolated WKContentWorld (`defaultClientWorld`) so untrusted page scripts
     * cannot sabotage `navigator.storage.estimate()`, falling back to
     * `evaluateJavaScript:@"void 0"` only if `WKContentWorld` / `callAsyncJavaScript:`
     * is unavailable. */
    if (*webview_ptr != NULL && stack_block_isa != NULL && clean_exit && monotonic_ms() < total_deadline_ms) {
        uint64_t step_a_budget_ms = ctx->self_test ? 800u : 350u;
        uint64_t step_a_deadline_ms = monotonic_ms() + step_a_budget_ms;
        if (step_a_deadline_ms > total_deadline_ms) {
            step_a_deadline_ms = total_deadline_ms;
        }
        Class cls_cw = objc_getClass("WKContentWorld");
        Class cw_meta = cls_cw ? object_getClass((id)cls_cw) : NULL;
        SEL sel_dcw = sel_registerName("defaultClientWorld");
        id client_world = (cw_meta && class_respondsToSelector(cw_meta, sel_dcw))
            ? msg_id((id)cls_cw, sel_dcw)
            : NULL;
        SEL sel_call_async = sel_registerName(
            "callAsyncJavaScript:arguments:inFrame:inContentWorld:completionHandler:");
        int use_call_async = (client_world != NULL
                              && msg_bool_sel(*webview_ptr, sel_registerName("respondsToSelector:"), sel_call_async))
            ? 1
            : 0;
        id nsjs = use_call_async
            ? nsstring_from_cstr(
                  "if (navigator.storage && typeof navigator.storage.estimate === 'function') "
                  "{ await navigator.storage.estimate(); } return 1;")
            : nsstring_from_cstr("void 0");
        X0xTeardownBarrier *barrier = nsjs ? teardown_barrier_create() : NULL;
        id heap_blk = barrier
            ? teardown_block_make_heap_copy(
                  stack_block_isa,
                  (void (*)(void *, ...))teardown_eval_js_completion,
                  barrier)
            : NULL;
        if (heap_blk != NULL) {
            if (use_call_async) {
                msg_void_id_id_id_id_ptr(
                    *webview_ptr,
                    sel_call_async,
                    nsjs,
                    NULL,
                    NULL,
                    client_world,
                    heap_blk);
            } else {
                msg_void_id_ptr(
                    *webview_ptr,
                    sel_registerName("evaluateJavaScript:completionHandler:"),
                    nsjs,
                    heap_blk);
            }
            msg_void(heap_blk, sel_registerName("release"));
            if (!pump_runloop_until_barrier(barrier, step_a_deadline_ms)) {
                fprintf(
                    stderr,
                    "WASM_HOST_TEARDOWN_FLUSH_TIMEOUT uuid=%s step=js_drain budget_ms=%llu\n",
                    ctx->uuid_str,
                    (unsigned long long)step_a_budget_ms);
                fflush(stderr);
            }
        }
        teardown_barrier_release(barrier);
    }

    /* Step B — Detach delegates, cleanly close WKWebView (`_close`), and release UI objects. */
    if (*window_ptr != NULL) {
        msg_void_id(*window_ptr, sel_registerName("setDelegate:"), NULL);
        msg_void_id(*window_ptr, sel_registerName("setContentView:"), NULL);
    }
    if (*webview_ptr != NULL) {
        msg_void_id(*webview_ptr, sel_registerName("setNavigationDelegate:"), NULL);
        msg_void_id(*webview_ptr, sel_registerName("setUIDelegate:"), NULL);
        SEL sel_close = sel_registerName("_close");
        if (msg_bool_sel(*webview_ptr, sel_registerName("respondsToSelector:"), sel_close)) {
            msg_void(*webview_ptr, sel_close);
        }
    }
    if (*cfg_ptr != NULL) {
        msg_void(*cfg_ptr, sel_registerName("release"));
        *cfg_ptr = NULL;
    }
    if (*window_ptr != NULL) {
        msg_void(*window_ptr, sel_registerName("release"));
        *window_ptr = NULL;
    }
    ctx->window = NULL;
    if (*webview_ptr != NULL) {
        msg_void(*webview_ptr, sel_registerName("release"));
        *webview_ptr = NULL;
    }
    ctx->webview = NULL;

    /* Step C — Flush and checkpoint retained WKWebsiteDataStore SQLite WAL storage:
     * prefer `_sendNetworkProcessPrepareToSuspend:` (commits SQLiteStorageArea open WAL
     * transactions; intentionally not paired with a resume call because the helper
     * process exits immediately afterwards), falling back to `_closeDatabases:` and then
     * `fetchDataRecordsOfTypes:completionHandler:` only if unavailable. */
    if (store != NULL && stack_block_isa != NULL && !startup_failed) {
        if (monotonic_ms() >= total_deadline_ms) {
            fprintf(
                stderr,
                "WASM_HOST_TEARDOWN_FLUSH_TIMEOUT uuid=%s step=store_flush_skipped budget_ms=%llu\n",
                ctx->uuid_str,
                (unsigned long long)total_budget_ms);
            fflush(stderr);
        } else {
            SEL sel_prepare_suspend = sel_registerName("_sendNetworkProcessPrepareToSuspend:");
            SEL sel_close_dbs = sel_registerName("_closeDatabases:");
            SEL sel_void_flush = NULL;
            const char *flush_step_name = NULL;
            if (msg_bool_sel(store, sel_registerName("respondsToSelector:"), sel_prepare_suspend)) {
                sel_void_flush = sel_prepare_suspend;
                flush_step_name = "prepare_to_suspend";
            } else if (msg_bool_sel(store, sel_registerName("respondsToSelector:"), sel_close_dbs)) {
                sel_void_flush = sel_close_dbs;
                flush_step_name = "close_databases";
            }
            if (sel_void_flush != NULL) {
                X0xTeardownBarrier *barrier = teardown_barrier_create();
                id heap_blk = barrier
                    ? teardown_block_make_heap_copy(
                          stack_block_isa,
                          (void (*)(void *, ...))teardown_void_completion,
                          barrier)
                    : NULL;
                if (heap_blk != NULL) {
                    msg_void_ptr(store, sel_void_flush, heap_blk);
                    msg_void(heap_blk, sel_registerName("release"));
                    if (!pump_runloop_until_barrier(barrier, total_deadline_ms)) {
                        fprintf(
                            stderr,
                            "WASM_HOST_TEARDOWN_FLUSH_TIMEOUT uuid=%s step=%s budget_ms=%llu\n",
                            ctx->uuid_str,
                            flush_step_name,
                            (unsigned long long)total_budget_ms);
                        fflush(stderr);
                    }
                }
                teardown_barrier_release(barrier);
            } else {
                SEL sel_fetch = sel_registerName("fetchDataRecordsOfTypes:completionHandler:");
                Class cls_ds = objc_getClass("WKWebsiteDataStore");
                id all_types = cls_ds ? msg_id((id)cls_ds, sel_registerName("allWebsiteDataTypes")) : NULL;
                if (all_types != NULL && msg_bool_sel(store, sel_registerName("respondsToSelector:"), sel_fetch)) {
                    fprintf(
                        stderr,
                        "WASM_HOST_TEARDOWN_FALLBACK_FETCH_RECORDS uuid=%s\n",
                        ctx->uuid_str);
                    fflush(stderr);
                    X0xTeardownBarrier *barrier = teardown_barrier_create();
                    id heap_blk = barrier
                        ? teardown_block_make_heap_copy(
                              stack_block_isa,
                              (void (*)(void *, ...))teardown_id_completion,
                              barrier)
                        : NULL;
                    if (heap_blk != NULL) {
                        msg_void_id_ptr(store, sel_fetch, all_types, heap_blk);
                        msg_void(heap_blk, sel_registerName("release"));
                        if (!pump_runloop_until_barrier(barrier, total_deadline_ms)) {
                            fprintf(
                                stderr,
                                "WASM_HOST_TEARDOWN_FLUSH_TIMEOUT uuid=%s step=fetch_data_records budget_ms=%llu\n",
                                ctx->uuid_str,
                                (unsigned long long)total_budget_ms);
                            fflush(stderr);
                        }
                    }
                    teardown_barrier_release(barrier);
                } else {
                    fprintf(
                        stderr,
                        "WASM_HOST_TEARDOWN_FALLBACK_NONE uuid=%s\n",
                        ctx->uuid_str);
                    fflush(stderr);
                }
            }
        }
    }
}

/* ========================================================================= */
/* Public ABI: Run macOS WKWebView host                                      */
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
    if (report_written_ptr != NULL && report_written_len >= 1u) {
        report_written_ptr[0] = 0u;
    }

    if (pthread_main_np() == 0) {
        write_buf("x0x_wasm_host_run must be called on the main thread", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }

    if (!origin_ptr || origin_len == 0u || origin_len >= 120u
        || !label_ptr || label_len != 52u
        || port == 0u
        || !ant_id_ptr || ant_id_len != 64u) {
        write_buf("invalid arguments to x0x_wasm_host_run", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }

    /* Validate origin matches expected label/port before touching WebKit. */
    if (x0x_wasm_host_check_navigation(
            label_ptr, label_len, port,
            origin_ptr, origin_len,
            1u, 0u, 0u, 0u) != X0X_WASM_NAV_ALLOW) {
        write_buf("origin failed strict validation", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }

    /* Probe runtime first (fail closed if macOS < 14 or WebKit unavailable). */
    uint32_t maj = 0u, min = 0u, pat = 0u;
    uint8_t probe_diag[256];
    uint64_t probe_diag_len = 0u;
    if (x0x_wasm_host_probe(
            &maj, 1u, &min, 1u, &pat, 1u,
            probe_diag, sizeof(probe_diag) - 1u, &probe_diag_len, 1u) != X0X_WASM_PROBE_SUPPORTED) {
        probe_diag[probe_diag_len < sizeof(probe_diag) ? probe_diag_len : sizeof(probe_diag) - 1u] = '\0';
        write_buf((const char *)probe_diag, report_ptr, report_len, report_written_ptr, report_written_len);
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
        write_buf("failed to derive deterministic store UUID from ant_id", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }
    uuid_str_buf[36] = '\0';

    if (!ensure_delegate_classes_registered()) {
        write_buf("failed to register Objective-C delegate classes", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }

    void *global_block_isa = dlsym(RTLD_DEFAULT, "_NSConcreteGlobalBlock");
    if (!global_block_isa) {
        write_buf("failed to resolve _NSConcreteGlobalBlock", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }
    void *stack_block_isa = dlsym(RTLD_DEFAULT, "_NSConcreteStackBlock");
    if (!stack_block_isa) {
        write_buf("failed to resolve _NSConcreteStackBlock", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }
    g_eval_block.isa = global_block_isa;
    g_perm_probe_block.isa = global_block_isa;

    X0xHostContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    atomic_init(&ctx.socks_hits, 0);
    memcpy(ctx.origin, origin_ptr, origin_len);
    ctx.origin[origin_len] = '\0';
    memcpy(ctx.label, label_ptr, label_len);
    ctx.label[label_len] = '\0';
    snprintf(ctx.expected_host, sizeof(ctx.expected_host), "%s.localhost", ctx.label);
    ctx.port = port;
    memcpy(ctx.ant_id, ant_id_ptr, ant_id_len);
    ctx.ant_id[ant_id_len] = '\0';
    memcpy(ctx.uuid_str, uuid_str_buf, 37u);
    ctx.macos_major = maj;
    ctx.macos_minor = min;
    ctx.macos_patch = pat;
    ctx.flags = flags;
    ctx.self_test = (flags & X0X_WASM_FLAG_SELF_TEST) ? 1 : 0;
    ctx.allow_camera = (flags & X0X_WASM_FLAG_ALLOW_CAMERA) ? 1 : 0;
    ctx.allow_microphone = (flags & X0X_WASM_FLAG_ALLOW_MICROPHONE) ? 1 : 0;
    ctx.allow_about_blank = 1;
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
    ctx.socks_listen_fd = -1;
    ctx.socks_wake_pipe[0] = -1;
    ctx.socks_wake_pipe[1] = -1;
    ctx.wake_pipe[0] = -1;
    ctx.wake_pipe[1] = -1;
    ctx.generation = ++g_ctx_generation;
    X0xCtxSlot *slot = ctx_slot_create(&ctx, ctx.generation);
    if (!slot) {
        write_buf("failed to allocate host callback slot", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }
    ctx.slot = slot;

    void *pool = objc_autoreleasePoolPush();
    g_ctx = &ctx;

    id store = NULL;
    id cfg = NULL;
    id webview = NULL;
    id nav_del = NULL;
    id ui_del = NULL;
    id win_del = NULL;
    id window = NULL;
    int proxy_configured = 0;
    int fail_code = X0X_WASM_OK;
    const char *fail_msg = NULL;

    /* 1. Initialize NSApplication (Accessory in self-test/headless so CI never steals focus). */
    Class cls_app = objc_getClass("NSApplication");
    id app = msg_id((id)cls_app, sel_registerName("sharedApplication"));
    if (!app) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "NSApplication sharedApplication returned nil";
        goto cleanup;
    }
    ctx.app = app;
    long policy = (ctx.self_test || (flags & X0X_WASM_FLAG_HEADLESS))
        ? X0X_NS_APP_POLICY_ACCESSORY
        : X0X_NS_APP_POLICY_REGULAR;
    (void)msg_bool_long(app, sel_registerName("setActivationPolicy:"), policy);

    /* 2. Open isolated persistent WKWebsiteDataStore strictly via +dataStoreForIdentifier:.
     *    NEVER fall back to defaultDataStore or nonPersistentDataStore. */
    Class cls_uuid = objc_getClass("NSUUID");
    Class cls_ds = objc_getClass("WKWebsiteDataStore");
    id nsuuid_alloc = msg_id((id)cls_uuid, sel_registerName("alloc"));
    id nsuuid = msg_id_bytes(nsuuid_alloc, sel_registerName("initWithUUIDBytes:"), uuid_bytes);
    if (!nsuuid) {
        fail_code = X0X_WASM_ERR_STORE_FAILED;
        fail_msg = "NSUUID initWithUUIDBytes: returned nil";
        goto cleanup;
    }

    store = msg_id_id((id)cls_ds, sel_registerName("dataStoreForIdentifier:"), nsuuid);
    msg_void(nsuuid, sel_registerName("release"));
    if (!store) {
        fail_code = X0X_WASM_ERR_STORE_FAILED;
        fail_msg = "WKWebsiteDataStore dataStoreForIdentifier: returned nil";
        goto cleanup;
    }
    /* Retain explicitly so `store` stays alive across nested autorelease pools
     * throughout teardown flush/close synchronization. */
    store = msg_id(store, sel_registerName("retain"));

    signed char is_persistent = msg_bool(store, sel_registerName("isPersistent"));
    id got_uuid = msg_id(store, sel_registerName("identifier"));
    id got_uuid_nsstr = got_uuid ? msg_id(got_uuid, sel_registerName("UUIDString")) : NULL;
    const char *got_uuid_cstr = nsstring_utf8(got_uuid_nsstr);
    if (!is_persistent || !got_uuid_cstr || !eq_str_ci(got_uuid_cstr, ctx.uuid_str)) {
        fail_code = X0X_WASM_ERR_STORE_FAILED;
        fail_msg = "isolated WKWebsiteDataStore identifier verification failed";
        goto cleanup;
    }
    ctx.store_id_match = 1;

    /* 2b. Attach process-local loopback SOCKS5 mapping strictly for `<label>.localhost`
     *     via public macOS 14+ `WKWebsiteDataStore.proxyConfigurations` + `Network.framework`.
     *     This guarantees `<label>.localhost` resolves to loopback even on macOS 15 where
     *     `mDNSResponder` returns -1003 for `*.localhost` subdomains, without modifying the
     *     URL, origin, `/etc/hosts`, or routing for any other host. */
    if (!start_loopback_socks_proxy(&ctx)) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "failed to start process-local loopback SOCKS5 host mapper";
        goto cleanup;
    }
    {
        char socks_port_str[16];
        snprintf(socks_port_str, sizeof(socks_port_str), "%u", (unsigned)ctx.socks_port);
        void *proxy_ep = g_nw_endpoint_create_host("127.0.0.1", socks_port_str);
        void *proxy_cfg = proxy_ep ? g_nw_proxy_config_create_socksv5(proxy_ep) : NULL;
        if (!proxy_ep || !proxy_cfg) {
            if (proxy_cfg) g_nw_release(proxy_cfg);
            if (proxy_ep) g_nw_release(proxy_ep);
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "failed to construct Network.framework SOCKS5 proxy configuration";
            goto cleanup;
        }
        g_nw_proxy_config_set_user_pass(proxy_cfg, ctx.socks_user, ctx.socks_pass);
        g_nw_proxy_config_add_match_domain(proxy_cfg, ctx.expected_host);
        g_nw_proxy_config_set_failover(proxy_cfg, 0);

        Class cls_arr = objc_getClass("NSArray");
        id arr = cls_arr ? msg_id_id((id)cls_arr, sel_registerName("arrayWithObject:"), (id)proxy_cfg) : NULL;
        g_nw_release(proxy_cfg);
        g_nw_release(proxy_ep);
        if (!arr) {
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "failed to allocate NSArray for WKWebsiteDataStore.proxyConfigurations";
            goto cleanup;
        }
        msg_void_id(store, sel_registerName("setProxyConfigurations:"), arr);
        id got_proxies = msg_id(store, sel_registerName("proxyConfigurations"));
        if (!got_proxies || msg_ulong(got_proxies, sel_registerName("count")) != 1UL) {
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "WKWebsiteDataStore.proxyConfigurations readback verification failed";
            goto cleanup;
        }
        proxy_configured = 1;
    }

    /* 3. Build hardened WKWebViewConfiguration:
     *    - Isolated WKWebsiteDataStore (with exact-host loopback SOCKS5 proxyConfigurations)
     *    - Zero script message handlers (no JS-to-native bridge)
     *    - Native screen-capture denial via WKPreferences._setScreenCaptureEnabled:NO
     *      (guarded by respondsToSelector: and read back) + UI delegate deny handler
     *    - Mandatory document-start WKUserScript defence-in-depth locking down getDisplayMedia
     *      with captured Promise/DOMException/Object.defineProperty (fails closed if not installed)
     *    - Zero custom WKURLSchemeHandler
     *    - javaScriptCanOpenWindowsAutomatically = NO
     *    - developerExtrasEnabled = NO (where selector exists)
     *    - inactiveSchedulingPolicy = None (in self-test so offscreen window isn't suspended)
     */
    Class cls_cfg = objc_getClass("WKWebViewConfiguration");
    cfg = msg_id(msg_id((id)cls_cfg, sel_registerName("alloc")), sel_registerName("init"));
    if (!cfg) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "WKWebViewConfiguration init failed";
        goto cleanup;
    }
    msg_void_id(cfg, sel_registerName("setWebsiteDataStore:"), store);

    {
        id ucc = msg_id(cfg, sel_registerName("userContentController"));
        Class cls_uscript = objc_getClass("WKUserScript");
        static const char kDenyDisplayMediaJs[] =
            "(function(){"
            "var P=Promise,DE=DOMException,dp=Object.defineProperty;"
            "var deny=function(){return P.reject(new DE('Screen capture denied by x0x host','NotAllowedError'));};"
            "try{"
            "if(typeof MediaDevices!=='undefined'&&MediaDevices.prototype&&'getDisplayMedia' in MediaDevices.prototype){"
            "dp(MediaDevices.prototype,'getDisplayMedia',{value:deny,writable:false,configurable:false});"
            "}"
            "}catch(_e){}"
            "try{"
            "if(navigator&&navigator.mediaDevices&&'getDisplayMedia' in navigator.mediaDevices){"
            "dp(navigator.mediaDevices,'getDisplayMedia',{value:deny,writable:false,configurable:false});"
            "}"
            "}catch(_e){}"
            "})();";
        id src_ns = nsstring_from_cstr(kDenyDisplayMediaJs);
        id uscript = (ucc && cls_uscript && src_ns)
            ? msg_init_user_script(
                  msg_id((id)cls_uscript, sel_registerName("alloc")),
                  sel_registerName("initWithSource:injectionTime:forMainFrameOnly:"),
                  src_ns,
                  0L, /* WKUserScriptInjectionTimeAtDocumentStart */
                  0   /* forMainFrameOnly = NO (covers subframes too) */)
            : NULL;
        if (!ucc || !uscript) {
            if (uscript) msg_void(uscript, sel_registerName("release"));
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "failed to install mandatory getDisplayMedia defence-in-depth WKUserScript";
            goto cleanup;
        }
        msg_void_id(ucc, sel_registerName("addUserScript:"), uscript);
        msg_void(uscript, sel_registerName("release"));
        id scripts = msg_id(ucc, sel_registerName("userScripts"));
        if (!scripts || msg_ulong(scripts, sel_registerName("count")) < 1UL) {
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "WKUserContentController.userScripts readback verification failed";
            goto cleanup;
        }
        ctx.display_script_installed = 1;
    }

    id prefs = msg_id(cfg, sel_registerName("preferences"));
    if (!prefs) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "WKWebViewConfiguration.preferences returned nil";
        goto cleanup;
    }
    msg_void_bool(prefs, sel_registerName("setJavaScriptCanOpenWindowsAutomatically:"), 0);
    {
        SEL sel_sc_set = sel_registerName("_setScreenCaptureEnabled:");
        SEL sel_sc_get = sel_registerName("_screenCaptureEnabled");
        if (!msg_bool_sel(prefs, sel_registerName("respondsToSelector:"), sel_sc_set)
            || !msg_bool_sel(prefs, sel_registerName("respondsToSelector:"), sel_sc_get)) {
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "WKPreferences lacks required native screen-capture denial selectors (_setScreenCaptureEnabled:/_screenCaptureEnabled)";
            goto cleanup;
        }
        msg_void_bool(prefs, sel_sc_set, 0);
        if (msg_bool(prefs, sel_sc_get) != 0) {
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "WKPreferences._screenCaptureEnabled readback remained non-zero after disabling screen capture";
            goto cleanup;
        }
        ctx.display_native_deny = 1;
    }
    {
        SEL sel_dev = sel_registerName("_setDeveloperExtrasEnabled:");
        if (msg_bool_sel(prefs, sel_registerName("respondsToSelector:"), sel_dev)) {
            msg_void_bool(prefs, sel_dev, 0);
        }
        SEL sel_dev_pub = sel_registerName("setDeveloperExtrasEnabled:");
        if (msg_bool_sel(prefs, sel_registerName("respondsToSelector:"), sel_dev_pub)) {
            msg_void_bool(prefs, sel_dev_pub, 0);
        }
        if (ctx.self_test) {
            SEL sel_sched = sel_registerName("setInactiveSchedulingPolicy:");
            if (msg_bool_sel(prefs, sel_registerName("respondsToSelector:"), sel_sched)) {
                msg_void_long(prefs, sel_sched, X0X_WK_INACTIVE_SCHED_NONE);
            }
        }
    }

    /* 4. Create WKWebView and disable Web Inspector (`inspectable = NO`). */
    Class cls_wv = objc_getClass("WKWebView");
    X0xRect frame = { {0.0, 0.0}, {800.0, 600.0} };
    webview = msg_init_webview(
        msg_id((id)cls_wv, sel_registerName("alloc")),
        sel_registerName("initWithFrame:configuration:"),
        frame, cfg);
    msg_void(cfg, sel_registerName("release"));
    cfg = NULL;
    if (!webview) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "WKWebView initWithFrame:configuration: failed";
        goto cleanup;
    }
    ctx.webview = webview;

    /* Read back websiteDataStore on the live WKWebView to verify isolation held. */
    id live_cfg = msg_id(webview, sel_registerName("configuration"));
    id live_store = live_cfg ? msg_id(live_cfg, sel_registerName("websiteDataStore")) : NULL;
    signed char live_persistent = live_store ? msg_bool(live_store, sel_registerName("isPersistent")) : 0;
    id live_uuid = live_store ? msg_id(live_store, sel_registerName("identifier")) : NULL;
    id live_uuid_nsstr = live_uuid ? msg_id(live_uuid, sel_registerName("UUIDString")) : NULL;
    const char *live_uuid_cstr = nsstring_utf8(live_uuid_nsstr);
    if (!live_store || !live_persistent || !live_uuid_cstr || !eq_str_ci(live_uuid_cstr, ctx.uuid_str)) {
        fail_code = X0X_WASM_ERR_STORE_FAILED;
        fail_msg = "live WKWebView websiteDataStore identifier verification failed";
        goto cleanup;
    }

    SEL sel_inspect = sel_registerName("setInspectable:");
    if (msg_bool_sel(webview, sel_registerName("respondsToSelector:"), sel_inspect)) {
        msg_void_bool(webview, sel_inspect, 0);
    }

    /* 5. Attach navigation & UI delegates and read them back (fail closed if nil). */
    nav_del = msg_id(msg_id((id)objc_getClass("X0xWasmHostNavDelegate"), sel_registerName("alloc")), sel_registerName("init"));
    ui_del = msg_id(msg_id((id)objc_getClass("X0xWasmHostUIDelegate"), sel_registerName("alloc")), sel_registerName("init"));
    win_del = msg_id(msg_id((id)objc_getClass("X0xWasmHostWindowDelegate"), sel_registerName("alloc")), sel_registerName("init"));
    if (!nav_del || !ui_del || !win_del) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "failed to instantiate Objective-C delegates";
        goto cleanup;
    }
    msg_void_id(webview, sel_registerName("setNavigationDelegate:"), nav_del);
    msg_void_id(webview, sel_registerName("setUIDelegate:"), ui_del);
    if (msg_id(webview, sel_registerName("navigationDelegate")) != nav_del
        || msg_id(webview, sel_registerName("UIDelegate")) != ui_del) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "WKWebView navigationDelegate/UIDelegate readback verification failed";
        goto cleanup;
    }

    /* 6. Create host NSWindow (never shown in self-test/headless mode). */
    Class cls_win = objc_getClass("NSWindow");
    window = msg_init_window(
        msg_id((id)cls_win, sel_registerName("alloc")),
        sel_registerName("initWithContentRect:styleMask:backing:defer:"),
        frame, X0X_NS_WIN_STYLE_DEFAULT, X0X_NS_BACKING_BUFFERED, 0);
    if (!window) {
        fail_code = X0X_WASM_ERR_INTERNAL;
        fail_msg = "NSWindow init failed";
        goto cleanup;
    }
    ctx.window = window;
    msg_void_bool(window, sel_registerName("setReleasedWhenClosed:"), 0);
    msg_void_id(window, sel_registerName("setDelegate:"), win_del);
    msg_void_id(window, sel_registerName("setTitle:"), nsstring_from_cstr("x0x Wasm App"));
    msg_void_id(window, sel_registerName("setContentView:"), webview);
    if (!ctx.self_test && !(flags & X0X_WASM_FLAG_HEADLESS)) {
        msg_void_id(window, sel_registerName("makeKeyAndOrderFront:"), NULL);
    } else if (ctx.self_test) {
        /* Order an imperceptible (alpha 0.01), non-focus-stealing, mouse-transparent
         * window behind other windows so WindowServer does not cull it as alpha=0
         * occluded and WebKit treats document.visibilityState as 'visible' when a
         * display is present. */
        msg_void_double(window, sel_registerName("setAlphaValue:"), 0.01);
        msg_void_bool(window, sel_registerName("setIgnoresMouseEvents:"), 1);
        msg_void_id(window, sel_registerName("orderBack:"), NULL);
    }

    /* 7. Start loading the validated origin URL. */
    Class cls_url = objc_getClass("NSURL");
    Class cls_req = objc_getClass("NSURLRequest");
    id origin_ns = nsstring_from_cstr(ctx.origin);
    id nsurl = (cls_url && origin_ns)
        ? msg_id_id((id)cls_url, sel_registerName("URLWithString:"), origin_ns)
        : NULL;
    id nsreq = (nsurl && cls_req)
        ? msg_id_id((id)cls_req, sel_registerName("requestWithURL:"), nsurl)
        : NULL;
    if (!nsreq) {
        fail_code = X0X_WASM_ERR_INVALID_ARG;
        fail_msg = "NSURLRequest creation failed";
        goto cleanup;
    }
    ctx.start_monotonic_ms = monotonic_ms();
    {
        id initial_nav = msg_id_id(webview, sel_registerName("loadRequest:"), nsreq);
        set_target_navigation(&ctx, initial_nav);
    }

    /* 8. Start stdin watcher in normal mode (exits on stdin EOF or QUIT/SHUTDOWN).
     *    Fail closed if the wake pipe or watcher thread cannot be started so the
     *    helper never runs orphaned without parent-death monitoring. */
    if (!ctx.self_test) {
        int watcher_ok = 0;
        if (pipe(ctx.wake_pipe) == 0) {
            if (pthread_create(&ctx.stdin_thread, NULL, stdin_watcher_main, &ctx) == 0) {
                ctx.stdin_thread_started = 1;
                watcher_ok = 1;
            }
        }
        if (!watcher_ok) {
            fail_code = X0X_WASM_ERR_INTERNAL;
            fail_msg = "failed to start stdin lifecycle watcher";
            goto cleanup;
        }
        if (ctx.timeout_ms > 0u) {
            dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, (int64_t)ctx.timeout_ms * NSEC_PER_MSEC);
            dispatch_after_f(deadline, dispatch_get_main_queue(), ctx_slot_retain(slot), timeout_fired_slot);
        }
        /* Emit single readiness line so parent processes / tests can synchronize. */
        fprintf(stdout, "WASM_HOST_READY uuid=%s origin=%s\n", ctx.uuid_str, ctx.origin);
        fflush(stdout);
    } else {
        /* Bounded self-test deadline (guaranteed exit well under Blood's 30 s limit). */
        dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, (int64_t)ctx.timeout_ms * NSEC_PER_MSEC);
        dispatch_after_f(deadline, dispatch_get_main_queue(), ctx_slot_retain(slot), timeout_fired_slot);
    }

    /* 9. Run NSApplication main loop until window closes, stdin EOF/QUIT, or self-test ends. */
    msg_void(app, sel_registerName("run"));

cleanup:
    /* 10. Clean teardown: stop watcher, flush/close WebKit & data store, then stop proxy and release objects. */
    ctx.stopping = 1;
    uint64_t cleanup_start_ms = monotonic_ms();
    if (ctx.stdin_thread_started) {
        uint8_t wake_byte = 1u;
        (void)write(ctx.wake_pipe[1], &wake_byte, 1u);
        pthread_join(ctx.stdin_thread, NULL);
    }
    if (ctx.wake_pipe[0] >= 0) close(ctx.wake_pipe[0]);
    if (ctx.wake_pipe[1] >= 0) close(ctx.wake_pipe[1]);

    /* Steps A–C: drain WebContent JS turn, cleanly close WKWebView, flush & close WKWebsiteDataStore. */
    flush_and_close_store_on_main(
        &ctx, &cfg, &window, &webview, store, stack_block_isa, fail_msg != NULL, cleanup_start_ms);

    /* Step D: clear proxy config & stop SOCKS5 proxy AFTER [webview _close] & store flush,
     * then release retained store, delegates, and remaining ObjC objects. */
    if (proxy_configured && store) {
        msg_void_id(store, sel_registerName("setProxyConfigurations:"), NULL);
    }
    stop_loopback_socks_proxy(&ctx);

    if (store) msg_void(store, sel_registerName("release"));
    if (nav_del) msg_void(nav_del, sel_registerName("release"));
    if (ui_del) msg_void(ui_del, sel_registerName("release"));
    if (win_del) msg_void(win_del, sel_registerName("release"));
    if (ctx.captured_origin) msg_void(ctx.captured_origin, sel_registerName("release"));
    if (ctx.captured_frame) msg_void(ctx.captured_frame, sel_registerName("release"));
    set_target_navigation(&ctx, NULL);

    g_ctx = NULL;
    /* Sever the heap slot BEFORE returning: any main-queue timer or stop request still pending
     * holds its own slot reference and will now resolve to NULL instead of this stack frame. */
    slot->ctx = NULL;
    ctx.slot = NULL;
    ctx_slot_release(slot);
    objc_autoreleasePoolPop(pool);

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
/* Public ABI: Remove isolated per-ant_id WKWebsiteDataStore (macOS 14+)     */
/* ========================================================================= */

static pthread_mutex_t g_reset_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_reset_cb_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_reset_cb_cond = PTHREAD_COND_INITIALIZER;
static uint64_t g_reset_next_gen = 0u;
static uint64_t g_reset_active_gen = 0u;

typedef struct {
    uint64_t generation;
    uint8_t uuid_bytes[16];
    int refcount;
    int cancelled;
    int done;
    int dispatch_failed;
    int has_error;
    long err_code;
    char err_domain[96];
    char err_desc[192];
    void *stack_block_isa;
} X0xResetRequest;

typedef struct {
    struct x0x_block_header hdr;
    X0xResetRequest *req;
} X0xResetCompletionBlock;

static void reset_req_retain(X0xResetRequest *req)
{
    if (!req) {
        return;
    }
    pthread_mutex_lock(&g_reset_cb_mu);
    req->refcount++;
    pthread_mutex_unlock(&g_reset_cb_mu);
}

static void reset_req_release(X0xResetRequest *req)
{
    if (!req) {
        return;
    }
    int should_free = 0;
    pthread_mutex_lock(&g_reset_cb_mu);
    req->refcount--;
    if (req->refcount <= 0) {
        should_free = 1;
    }
    pthread_mutex_unlock(&g_reset_cb_mu);
    if (should_free) {
        free(req);
    }
}

static void reset_block_copy_helper(void *dst, const void *src)
{
    const X0xResetCompletionBlock *src_blk = (const X0xResetCompletionBlock *)src;
    X0xResetCompletionBlock *dst_blk = (X0xResetCompletionBlock *)dst;
    dst_blk->req = src_blk->req;
    if (dst_blk->req != NULL) {
        reset_req_retain(dst_blk->req);
    }
}

static void reset_block_dispose_helper(void *src)
{
    X0xResetCompletionBlock *blk = (X0xResetCompletionBlock *)src;
    if (blk->req != NULL) {
        reset_req_release(blk->req);
        blk->req = NULL;
    }
}

static struct x0x_block_descriptor_cd g_reset_block_desc = {
    { 0UL, sizeof(X0xResetCompletionBlock) },
    reset_block_copy_helper,
    reset_block_dispose_helper
};

static void reset_store_completion(void *block, id error)
{
    X0xResetCompletionBlock *blk = (X0xResetCompletionBlock *)block;
    X0xResetRequest *req = blk ? blk->req : NULL;
    if (!req) {
        return;
    }
    pthread_mutex_lock(&g_reset_cb_mu);
    if (!req->cancelled && !req->done && req->generation == g_reset_active_gen) {
        if (error != NULL) {
            req->has_error = 1;
            req->err_code = msg_long(error, sel_registerName("code"));
            id dom_ns = msg_id(error, sel_registerName("domain"));
            const char *dom = nsstring_utf8(dom_ns);
            id desc_ns = msg_id(error, sel_registerName("localizedDescription"));
            const char *desc = nsstring_utf8(desc_ns);
            snprintf(req->err_domain, sizeof(req->err_domain), "%s", dom ? dom : "unknown");
            snprintf(req->err_desc, sizeof(req->err_desc), "%s", desc ? desc : "none");
        }
        req->done = 1;
        pthread_cond_broadcast(&g_reset_cb_cond);
    }
    pthread_mutex_unlock(&g_reset_cb_mu);
}

static void reset_store_invoke_on_main(void *arg)
{
    X0xResetRequest *req = (X0xResetRequest *)arg;
    if (!req) {
        return;
    }

    pthread_mutex_lock(&g_reset_cb_mu);
    int skip = (req->cancelled || req->generation != g_reset_active_gen) ? 1 : 0;
    pthread_mutex_unlock(&g_reset_cb_mu);
    if (skip) {
        reset_req_release(req);
        return;
    }

    void *pool = objc_autoreleasePoolPush();

    Class cls_uuid = objc_getClass("NSUUID");
    Class cls_ds = objc_getClass("WKWebsiteDataStore");
    /* Apple WebKit's class method +[WKWebsiteDataStore removeDataStoreForIdentifier:completionHandler:]
     * dispatches its completion onto WTF::RunLoop::main() from com.apple.WebKit.WebsiteDataStoreIO
     * without first calling InitializeWebKit2(). Constructing and releasing a transient
     * WKWebViewConfiguration once ensures WTF::RunLoop::initializeMain() has run before
     * invoking the class method, without touching defaultDataStore or creating any disk state. */
    Class cls_cfg = objc_getClass("WKWebViewConfiguration");
    if (cls_cfg) {
        id init_cfg = msg_id(msg_id((id)cls_cfg, sel_registerName("alloc")), sel_registerName("init"));
        if (init_cfg) {
            msg_void(init_cfg, sel_registerName("release"));
        }
    }
    id nsuuid = cls_uuid
        ? msg_id_bytes(msg_id((id)cls_uuid, sel_registerName("alloc")), sel_registerName("initWithUUIDBytes:"), req->uuid_bytes)
        : NULL;
    if (!cls_ds || !nsuuid) {
        if (nsuuid) {
            msg_void(nsuuid, sel_registerName("release"));
        }
        pthread_mutex_lock(&g_reset_cb_mu);
        if (!req->cancelled && req->generation == g_reset_active_gen) {
            req->dispatch_failed = 1;
            req->done = 1;
            pthread_cond_broadcast(&g_reset_cb_cond);
        }
        pthread_mutex_unlock(&g_reset_cb_mu);
        objc_autoreleasePoolPop(pool);
        reset_req_release(req);
        return;
    }

    pthread_mutex_lock(&g_reset_cb_mu);
    skip = (req->cancelled || req->generation != g_reset_active_gen) ? 1 : 0;
    pthread_mutex_unlock(&g_reset_cb_mu);
    if (skip) {
        msg_void(nsuuid, sel_registerName("release"));
        objc_autoreleasePoolPop(pool);
        reset_req_release(req);
        return;
    }

    X0xResetCompletionBlock stack_blk;
    stack_blk.hdr.isa = req->stack_block_isa;
    stack_blk.hdr.flags = X0X_BLOCK_HAS_COPY_DISPOSE;
    stack_blk.hdr.reserved = 0;
    stack_blk.hdr.invoke = (void (*)(void *, ...))reset_store_completion;
    stack_blk.hdr.descriptor = &g_reset_block_desc.base;
    stack_blk.req = req;

    msg_void_id_ptr(
        (id)cls_ds,
        sel_registerName("removeDataStoreForIdentifier:completionHandler:"),
        nsuuid,
        &stack_blk);
    msg_void(nsuuid, sel_registerName("release"));
    objc_autoreleasePoolPop(pool);
    reset_req_release(req);
}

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

    uint32_t maj = 0u, min = 0u, pat = 0u;
    uint8_t probe_diag[256];
    uint64_t probe_diag_len = 0u;
    if (x0x_wasm_host_probe(
            &maj, 1u, &min, 1u, &pat, 1u,
            probe_diag, sizeof(probe_diag) - 1u, &probe_diag_len, 1u) != X0X_WASM_PROBE_SUPPORTED) {
        probe_diag[probe_diag_len < sizeof(probe_diag) ? probe_diag_len : sizeof(probe_diag) - 1u] = '\0';
        write_buf((const char *)probe_diag, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_UNSUPPORTED;
    }

    Class cls_ds = objc_getClass("WKWebsiteDataStore");
    Class ds_meta = cls_ds ? object_getClass((id)cls_ds) : NULL;
    SEL sel_remove = sel_registerName("removeDataStoreForIdentifier:completionHandler:");
    if (!ds_meta || !class_respondsToSelector(ds_meta, sel_remove)) {
        write_buf(
            "WKWebsiteDataStore does not support +removeDataStoreForIdentifier:completionHandler: on this macOS version",
            diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_UNSUPPORTED;
    }

    void *stack_block_isa = dlsym(RTLD_DEFAULT, "_NSConcreteStackBlock");
    if (!stack_block_isa) {
        write_buf("failed to resolve _NSConcreteStackBlock", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }

    pthread_mutex_lock(&g_reset_mu);

    X0xResetRequest *req = (X0xResetRequest *)calloc(1u, sizeof(X0xResetRequest));
    if (!req) {
        pthread_mutex_unlock(&g_reset_mu);
        write_buf("out of memory allocating reset store request", diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }
    memcpy(req->uuid_bytes, uuid_bytes, sizeof(uuid_bytes));
    req->stack_block_isa = stack_block_isa;

    pthread_mutex_lock(&g_reset_cb_mu);
    uint64_t gen = ++g_reset_next_gen;
    if (gen == 0u) {
        gen = ++g_reset_next_gen;
    }
    req->generation = gen;
    req->refcount = 2; /* 1 for caller, 1 for reset_store_invoke_on_main */
    g_reset_active_gen = gen;
    pthread_mutex_unlock(&g_reset_cb_mu);

    int completed = 0;
    int dispatch_failed = 0;
    int has_error = 0;
    long err_code = 0L;
    char err_domain[96];
    char err_desc[192];
    err_domain[0] = '\0';
    err_desc[0] = '\0';

    if (pthread_main_np() != 0) {
        void *pool = objc_autoreleasePoolPush();
        reset_store_invoke_on_main(req);

        typedef int32_t (*x0x_cf_runloop_run_in_mode_fn)(
            const void *mode, double seconds, unsigned char return_after_source_handled);
        x0x_cf_runloop_run_in_mode_fn cf_run_in_mode = NULL;
        void *cf_run_sym = dlsym(RTLD_DEFAULT, "CFRunLoopRunInMode");
        if (cf_run_sym != NULL) {
            memcpy(&cf_run_in_mode, &cf_run_sym, sizeof(cf_run_in_mode));
        }
        const void *cf_default_mode = NULL;
        void *cf_mode_sym = dlsym(RTLD_DEFAULT, "kCFRunLoopDefaultMode");
        if (cf_mode_sym != NULL) {
            memcpy(&cf_default_mode, cf_mode_sym, sizeof(cf_default_mode));
        }

        Class cls_rl = NULL;
        Class cls_date = NULL;
        id rl = NULL;
        id rl_mode = NULL;
        if (!cf_run_in_mode || !cf_default_mode) {
            cls_rl = objc_getClass("NSRunLoop");
            cls_date = objc_getClass("NSDate");
            rl = cls_rl ? msg_id((id)cls_rl, sel_registerName("currentRunLoop")) : NULL;
            void *mode_sym = dlsym(RTLD_DEFAULT, "NSDefaultRunLoopMode");
            if (mode_sym != NULL) {
                rl_mode = *(id *)mode_sym;
            }
            if (!rl_mode) {
                rl_mode = nsstring_from_cstr("kCFRunLoopDefaultMode");
            }
        }

        uint64_t deadline_ms = monotonic_ms() + 5000u;
        for (;;) {
            pthread_mutex_lock(&g_reset_cb_mu);
            completed = req->done;
            pthread_mutex_unlock(&g_reset_cb_mu);
            if (completed) {
                break;
            }
            if (monotonic_ms() >= deadline_ms) {
                break;
            }
            if (cf_run_in_mode != NULL && cf_default_mode != NULL) {
                void *iter_pool = objc_autoreleasePoolPush();
                int32_t rl_res = cf_run_in_mode(cf_default_mode, 0.05, 1u);
                objc_autoreleasePoolPop(iter_pool);
                /* 1 = kCFRunLoopRunFinished, 2 = kCFRunLoopRunStopped */
                if (rl_res == 1 || rl_res == 2) {
                    pthread_mutex_lock(&g_reset_cb_mu);
                    completed = req->done;
                    pthread_mutex_unlock(&g_reset_cb_mu);
                    if (completed || monotonic_ms() >= deadline_ms) {
                        break;
                    }
                    struct timespec slp = { 0, 10000000L };
                    nanosleep(&slp, NULL);
                }
            } else if (rl && cls_date && rl_mode) {
                void *iter_pool = objc_autoreleasePoolPush();
                id limit = msg_id_double((id)cls_date, sel_registerName("dateWithTimeIntervalSinceNow:"), 0.05);
                if (limit) {
                    (void)msg_bool_id_id(rl, sel_registerName("runMode:beforeDate:"), rl_mode, limit);
                }
                objc_autoreleasePoolPop(iter_pool);
            } else {
                struct timespec slp = { 0, 10000000L };
                nanosleep(&slp, NULL);
            }
        }
        objc_autoreleasePoolPop(pool);
    } else {
        dispatch_async_f(dispatch_get_main_queue(), req, reset_store_invoke_on_main);

        uint64_t deadline_ms = monotonic_ms() + 5000u;
        pthread_mutex_lock(&g_reset_cb_mu);
        while (!req->done) {
            uint64_t now_ms = monotonic_ms();
            if (now_ms >= deadline_ms) {
                break;
            }
            uint64_t rem_ms = deadline_ms - now_ms;
            struct timespec rel;
            rel.tv_sec = (time_t)(rem_ms / 1000u);
            rel.tv_nsec = (long)((rem_ms % 1000u) * 1000000u);
            int wait_rc = pthread_cond_timedwait_relative_np(&g_reset_cb_cond, &g_reset_cb_mu, &rel);
            if (wait_rc == ETIMEDOUT || wait_rc != 0) {
                break;
            }
        }
        pthread_mutex_unlock(&g_reset_cb_mu);
    }

    pthread_mutex_lock(&g_reset_cb_mu);
    completed = req->done;
    if (!completed) {
        req->cancelled = 1;
    }
    if (g_reset_active_gen == gen) {
        g_reset_active_gen = 0u;
    }
    dispatch_failed = req->dispatch_failed;
    has_error = req->has_error;
    err_code = req->err_code;
    snprintf(err_domain, sizeof(err_domain), "%s", req->err_domain);
    snprintf(err_desc, sizeof(err_desc), "%s", req->err_desc);
    pthread_mutex_unlock(&g_reset_cb_mu);

    reset_req_release(req);
    req = NULL;

    pthread_mutex_unlock(&g_reset_mu);

    char msg[384];
    if (!completed) {
        snprintf(msg, sizeof(msg), "timed out waiting for WKWebsiteDataStore removal (%s)", (const char *)uuid_str_buf);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_TIMEOUT;
    }
    if (dispatch_failed) {
        snprintf(msg, sizeof(msg), "failed to construct NSUUID for WKWebsiteDataStore removal (%s)", (const char *)uuid_str_buf);
        write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    if (has_error) {
        /* Removing a store that has not been materialized on disk yet may return a benign
         * not-found error on some macOS releases; treat missing store as cleanly cleared. */
        int is_not_found = (strcmp(err_domain, "NSCocoaErrorDomain") == 0 && err_code == 4L)
            || (strcmp(err_domain, "NSPOSIXErrorDomain") == 0 && err_code == 2L);
        if (!is_not_found) {
            snprintf(
                msg, sizeof(msg),
                "failed to clear WKWebsiteDataStore %s: %s:%ld:%s",
                (const char *)uuid_str_buf, err_domain, err_code, err_desc);
            write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
            return X0X_WASM_ERR_STORE_FAILED;
        }
    }

    snprintf(msg, sizeof(msg), "cleared WKWebsiteDataStore %s", (const char *)uuid_str_buf);
    write_buf(msg, diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return X0X_WASM_OK;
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
    write_buf(
        "unsupported",
        diag_ptr, diag_len, diag_written_ptr, diag_written_len);
    return X0X_WASM_ERR_UNSUPPORTED;
}
