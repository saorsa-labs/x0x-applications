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
 *   - Notifications and screen capture (`getDisplayMedia`) have NO public
 *     `WKUIDelegate` callback on macOS and remain denied/unavailable by default.
 * - Zero JS bridge (`WKUserContentController` has no script message handlers),
 *   zero `WKURLSchemeHandler`, `javaScriptCanOpenWindowsAutomatically = NO`,
 *   `inspectable = NO` (macOS 13.3+), `developerExtrasEnabled = NO` where available.
 */
#define _DARWIN_C_SOURCE 1

#include "wasm_host_abi.h"

#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <errno.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysctl.h>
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

struct x0x_block_header {
    void *isa;
    int flags;
    int reserved;
    void (*invoke)(void *, ...);
    struct x0x_block_descriptor_1 *descriptor;
};

/* Apple Block flag for static global blocks (_Block_copy/_Block_release no-op) */
#define X0X_BLOCK_IS_GLOBAL (1 << 28)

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

static inline void msg_void(id obj, SEL s)
{
    ((void (*)(id, SEL))objc_msgSend)(obj, s);
}

static inline void msg_void_id(id obj, SEL s, id a)
{
    ((void (*)(id, SEL, id))objc_msgSend)(obj, s, a);
}

static inline void msg_void_id_ptr(id obj, SEL s, id a, void *b)
{
    ((void (*)(id, SEL, id, void *))objc_msgSend)(obj, s, a, b);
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

static inline long msg_long(id obj, SEL s)
{
    return ((long (*)(id, SEL))objc_msgSend)(obj, s);
}

static inline const char *msg_cstr(id obj, SEL s)
{
    return ((const char *(*)(id, SEL))objc_msgSend)(obj, s);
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
        if (f != NULL && a != NULL && w != NULL) {
            g_frameworks_loaded = 1;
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
            "unsupported: dlopen failed for Foundation/AppKit/WebKit on macOS %u.%u.%u",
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

    snprintf(
        msg, sizeof(msg),
        "supported: macOS %u.%u.%u, WKWebView and +[WKWebsiteDataStore dataStoreForIdentifier:] available",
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

typedef struct {
    char origin[128];
    char label[64];
    uint16_t port;
    char ant_id[72];
    char uuid_str[40];
    uint32_t macos_major;
    uint32_t macos_minor;
    uint32_t macos_patch;
    uint32_t flags;
    uint32_t timeout_ms;
    int self_test;
    int allow_camera;
    int allow_microphone;
    int allow_about_blank;

    id app;
    id window;
    id webview;

    int stopping;
    int return_code;
    int timed_out;
    int renderer_crashed;
    int store_id_match;
    int load_finished;
    int load_failed;
    char load_err[192];

    /* Policy counters */
    int ext_nav_blocked_count;
    int nav_denied_count;
    int media_delegate_denied_count;
    int media_delegate_granted_count;
    int geo_delegate_denied_count;
    int popup_delegate_denied_count;

    /* Self-test observations */
    X0xSelfTestStage stage;
    int poll_count;
    char observed_host[128];
    char observed_origin[128];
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
    int popup_blocked;
    char final_host[128];

    char report[1024];

    /* Stdin watcher wakeup self-pipe */
    int wake_pipe[2];
    pthread_t stdin_thread;
    int stdin_thread_started;
} X0xHostContext;

static X0xHostContext *g_ctx = NULL;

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
    int cam_ok = ctx->allow_camera ? 1 : (ctx->camera_denied ? 1 : 0);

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
                  && ctx->display_denied) ? 1 : 0;

    char clean_host[96];
    char clean_prev[96];
    char clean_cam_err[64];
    char clean_disp_err[64];
    char clean_status[96];
    char clean_load_err[128];
    sanitize_token(ctx->observed_host, clean_host, sizeof(clean_host));
    sanitize_token(ctx->storage_prev, clean_prev, sizeof(clean_prev));
    sanitize_token(ctx->camera_err, clean_cam_err, sizeof(clean_cam_err));
    sanitize_token(ctx->display_err, clean_disp_err, sizeof(clean_disp_err));
    sanitize_token(ctx->status_text, clean_status, sizeof(clean_status));
    sanitize_token(ctx->load_err, clean_load_err, sizeof(clean_load_err));

    snprintf(
        ctx->report, sizeof(ctx->report),
        "WASM_HOST_SELFTEST ok=%d probe=supported macos=%u.%u.%u store_uuid=%s store_id_match=%d "
        "host=%s host_match=%d secure_context=%d cross_origin_isolated=%d wasm_ready=%d "
        "storage_rw=%d storage_prev=%s ext_nav_blocked=%d popup_blocked=%d "
        "camera_denied=%d camera_delegate_denied=%d camera_err=%s "
        "display_denied=%d display_err=%s timed_out=%d load_failed=%d load_err=%s status=%s",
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
        (ctx->media_delegate_denied_count > 0) ? 1 : 0,
        clean_cam_err,
        ctx->display_denied,
        clean_disp_err,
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
        /* Keep going only if waiting; otherwise fail cleanly. */
        if (ctx->stage == ST_POLL_WASM && ctx->poll_count < 40) {
            ctx->poll_count++;
            schedule_next_eval(ctx, 50);
            return;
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
            ctx->secure_context = (f_sec[0] == '1') ? 1 : 0;
            ctx->cross_origin_isolated = (f_iso[0] == '1') ? 1 : 0;
            ctx->wasm_ready = (f_wasm[0] == '1') ? 1 : 0;
            ctx->stage = ST_STORAGE;
            ctx->poll_count = 0;
            schedule_next_eval(ctx, 10);
            return;
        }
        ctx->poll_count++;
        if (ctx->poll_count < 60) {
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
            char f_done[16], f_cam[16], f_disp[16];
            split_tab_field(res_str, 1, f_done, sizeof(f_done));
            split_tab_field(res_str, 2, f_cam, sizeof(f_cam));
            split_tab_field(res_str, 3, ctx->camera_err, sizeof(ctx->camera_err));
            split_tab_field(res_str, 4, f_disp, sizeof(f_disp));
            split_tab_field(res_str, 5, ctx->display_err, sizeof(ctx->display_err));
            ctx->camera_denied = (f_cam[0] == '1') ? 1 : 0;
            ctx->display_denied = (f_disp[0] == '1') ? 1 : 0;
            if (f_done[0] == '1' || ctx->poll_count >= 40) {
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
            "+(st?st.textContent:'');"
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
            "window.__x0xMediaResult={camDone:false,camDenied:0,camErr:'pending',dispDone:false,dispDenied:0,dispErr:'pending'};"
            "function runDisp(){"
            "if(!navigator.mediaDevices||typeof navigator.mediaDevices.getDisplayMedia!=='function'){"
            "window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=1;window.__x0xMediaResult.dispErr='Unavailable';"
            "}else{"
            "try{navigator.mediaDevices.getDisplayMedia({video:true}).then("
            "function(s){if(s&&s.getTracks)s.getTracks().forEach(function(t){t.stop();});"
            "window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=0;window.__x0xMediaResult.dispErr='GRANTED';},"
            "function(e){window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=1;window.__x0xMediaResult.dispErr=String(e&&e.name?e.name:e);});"
            "}catch(e){window.__x0xMediaResult.dispDone=true;window.__x0xMediaResult.dispDenied=1;window.__x0xMediaResult.dispErr=String(e&&e.name?e.name:e);}"
            "}"
            "}"
            "if(!navigator.mediaDevices||typeof navigator.mediaDevices.getUserMedia!=='function'){"
            "window.__x0xMediaResult.camDone=true;window.__x0xMediaResult.camDenied=1;window.__x0xMediaResult.camErr='Unavailable';runDisp();"
            "}else{"
            "try{navigator.mediaDevices.getUserMedia({video:true}).then("
            "function(s){if(s&&s.getTracks)s.getTracks().forEach(function(t){t.stop();});"
            "window.__x0xMediaResult.camDone=true;window.__x0xMediaResult.camDenied=0;window.__x0xMediaResult.camErr='GRANTED';runDisp();},"
            "function(e){window.__x0xMediaResult.camDone=true;window.__x0xMediaResult.camDenied=1;window.__x0xMediaResult.camErr=String(e&&e.name?e.name:e);runDisp();});"
            "}catch(e){window.__x0xMediaResult.camDone=true;window.__x0xMediaResult.camDenied=1;window.__x0xMediaResult.camErr=String(e&&e.name?e.name:e);runDisp();}"
            "}"
            "return 'STARTED';"
            "})()");
        return;
    }

    if (ctx->stage == ST_MEDIA_POLL) {
        evaluate_js(
            ctx,
            "(function(){"
            "var r=window.__x0xMediaResult;"
            "if(!r)return 'MEDIA\\t0\\t0\\tmissing\\t0\\tmissing';"
            "return 'MEDIA\\t'+((r.camDone&&r.dispDone)?'1':'0')+'\\t'+r.camDenied+'\\t'+r.camErr+'\\t'+r.dispDenied+'\\t'+r.dispErr;"
            "})()");
        return;
    }

    if (ctx->stage == ST_POPUP_AND_EXT_NAV) {
        evaluate_js(
            ctx,
            "(function(){"
            "var w=null;"
            "try{w=window.open('https://example.invalid/popup','_blank');}catch(e){}"
            "var blocked=(w===null||typeof w==='undefined')?'1':'0';"
            "setTimeout(function(){window.location.href='https://example.invalid/blocked-ext-nav';},10);"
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

static void schedule_next_eval(X0xHostContext *ctx, int delay_ms)
{
    dispatch_time_t when = dispatch_time(DISPATCH_TIME_NOW, (int64_t)delay_ms * NSEC_PER_MSEC);
    dispatch_after_f(when, dispatch_get_main_queue(), ctx, run_current_stage_eval);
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

        if (verdict == X0X_WASM_NAV_ALLOW) {
            decision = X0X_WK_NAV_ACTION_ALLOW;
        } else {
            ctx->nav_denied_count++;
            if (url_str && strncmp(url_str, "https://example.invalid/", 24) == 0) {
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

        int32_t verdict = x0x_wasm_host_check_navigation(
            (const uint8_t *)ctx->label, strlen(ctx->label),
            ctx->port,
            (const uint8_t *)(url_str ? url_str : ""),
            url_str ? strlen(url_str) : 0u,
            is_main,
            0u,
            can_show ? 0u : 1u,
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

    ctx->load_finished = 1;
    ctx->allow_about_blank = 0;
    if (ctx->self_test && ctx->stage == ST_WAIT_LOAD) {
        ctx->stage = ST_POLL_WASM;
        ctx->poll_count = 0;
        schedule_next_eval(ctx, 20);
    }
}

static void nav_did_fail(id self, SEL _cmd, id webView, id navigation, id error)
{
    (void)self;
    (void)_cmd;
    (void)webView;
    (void)navigation;

    X0xHostContext *ctx = g_ctx;
    if (!ctx || ctx->stopping) {
        return;
    }
    /* Ignore cancellation errors raised when our own policy cancels an external nav! */
    if (ctx->self_test && ctx->stage >= ST_POPUP_AND_EXT_NAV) {
        return;
    }
    if (!ctx->load_finished) {
        ctx->load_failed = 1;
        if (error) {
            id desc = msg_id(error, sel_registerName("localizedDescription"));
            const char *s = nsstring_utf8(desc);
            if (s) {
                snprintf(ctx->load_err, sizeof(ctx->load_err), "%s", s);
            }
        }
        if (ctx->self_test) {
            finalize_self_test(ctx);
        }
    }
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
        class_addMethod(nav_cls, sel_registerName("webView:decidePolicyForNavigationAction:decisionHandler:"), (IMP)nav_decide_action, "v@:@@@");
        class_addMethod(nav_cls, sel_registerName("webView:decidePolicyForNavigationResponse:decisionHandler:"), (IMP)nav_decide_response, "v@:@@@");
        class_addMethod(nav_cls, sel_registerName("webView:didFinishNavigation:"), (IMP)nav_did_finish, "v@:@@");
        class_addMethod(nav_cls, sel_registerName("webView:didFailNavigation:withError:"), (IMP)nav_did_fail, "v@:@@@");
        class_addMethod(nav_cls, sel_registerName("webView:didFailProvisionalNavigation:withError:"), (IMP)nav_did_fail, "v@:@@@");
        class_addMethod(nav_cls, sel_registerName("webViewWebContentProcessDidTerminate:"), (IMP)nav_process_terminated, "v@:@");
        objc_registerClassPair(nav_cls);
    }

    Class ui_cls = objc_lookUpClass("X0xWasmHostUIDelegate");
    if (!ui_cls) {
        ui_cls = objc_allocateClassPair(ns_object, "X0xWasmHostUIDelegate", 0);
        if (!ui_cls) {
            pthread_mutex_unlock(&g_init_mu);
            return 0;
        }
        class_addMethod(ui_cls, sel_registerName("webView:createWebViewWithConfiguration:forNavigationAction:windowFeatures:"), (IMP)ui_create_webview, "@@:@@@@");
        class_addMethod(ui_cls, sel_registerName("webView:requestMediaCapturePermissionForOrigin:initiatedByFrame:type:decisionHandler:"), (IMP)ui_request_media_permission, "v@:@@@q@");
        class_addMethod(ui_cls, sel_registerName("webView:requestGeolocationPermissionForOrigin:initiatedByFrame:decisionHandler:"), (IMP)ui_deny_permission_decision, "v@:@@@@");
        class_addMethod(ui_cls, sel_registerName("webView:requestDeviceOrientationAndMotionPermissionForOrigin:initiatedByFrame:decisionHandler:"), (IMP)ui_deny_permission_decision, "v@:@@@@");
        class_addMethod(ui_cls, sel_registerName("webView:runOpenPanelWithParameters:initiatedByFrame:completionHandler:"), (IMP)ui_deny_open_panel, "v@:@@@@");
        class_addMethod(ui_cls, sel_registerName("webView:runJavaScriptAlertPanelWithMessage:initiatedByFrame:completionHandler:"), (IMP)ui_js_alert, "v@:@@@@");
        class_addMethod(ui_cls, sel_registerName("webView:runJavaScriptConfirmPanelWithMessage:initiatedByFrame:completionHandler:"), (IMP)ui_js_confirm, "v@:@@@@");
        class_addMethod(ui_cls, sel_registerName("webView:runJavaScriptTextInputPanelWithPrompt:defaultText:initiatedByFrame:completionHandler:"), (IMP)ui_js_text_input, "v@:@@@@@");
        objc_registerClassPair(ui_cls);
    }

    Class win_cls = objc_lookUpClass("X0xWasmHostWindowDelegate");
    if (!win_cls) {
        win_cls = objc_allocateClassPair(ns_object, "X0xWasmHostWindowDelegate", 0);
        if (!win_cls) {
            pthread_mutex_unlock(&g_init_mu);
            return 0;
        }
        class_addMethod(win_cls, sel_registerName("windowWillClose:"), (IMP)win_will_close, "v@:@");
        objc_registerClassPair(win_cls);
    }

    g_classes_registered = 1;
    pthread_mutex_unlock(&g_init_mu);
    return 1;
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
            ssize_t n = read(STDIN_FILENO, buf, sizeof(buf));
            if (n <= 0) {
                /* Stdin EOF (parent died or closed control pipe) -> exit cleanly */
                dispatch_async_f(dispatch_get_main_queue(), ctx, stop_app_on_main);
                break;
            }
            for (ssize_t i = 0; i < n; ++i) {
                char c = buf[i];
                if (c == '\n' || c == '\r') {
                    line[line_len] = '\0';
                    if (strcmp(line, "QUIT") == 0 || strcmp(line, "SHUTDOWN") == 0) {
                        dispatch_async_f(dispatch_get_main_queue(), ctx, stop_app_on_main);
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
    g_eval_block.isa = global_block_isa;

    X0xHostContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    memcpy(ctx.origin, origin_ptr, origin_len);
    ctx.origin[origin_len] = '\0';
    memcpy(ctx.label, label_ptr, label_len);
    ctx.label[label_len] = '\0';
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
    ctx.wake_pipe[0] = -1;
    ctx.wake_pipe[1] = -1;

    void *pool = objc_autoreleasePoolPush();
    g_ctx = &ctx;

    /* 1. Initialize NSApplication (Accessory in self-test/headless so CI never steals focus). */
    Class cls_app = objc_getClass("NSApplication");
    id app = msg_id((id)cls_app, sel_registerName("sharedApplication"));
    if (!app) {
        g_ctx = NULL;
        objc_autoreleasePoolPop(pool);
        write_buf("NSApplication sharedApplication returned nil", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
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
        g_ctx = NULL;
        objc_autoreleasePoolPop(pool);
        write_buf("NSUUID initWithUUIDBytes: returned nil", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }

    id store = msg_id_id((id)cls_ds, sel_registerName("dataStoreForIdentifier:"), nsuuid);
    if (!store) {
        msg_void(nsuuid, sel_registerName("release"));
        g_ctx = NULL;
        objc_autoreleasePoolPop(pool);
        write_buf("WKWebsiteDataStore dataStoreForIdentifier: returned nil", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }

    signed char is_persistent = msg_bool(store, sel_registerName("isPersistent"));
    id got_uuid = msg_id(store, sel_registerName("identifier"));
    id got_uuid_nsstr = got_uuid ? msg_id(got_uuid, sel_registerName("UUIDString")) : NULL;
    const char *got_uuid_cstr = nsstring_utf8(got_uuid_nsstr);
    if (!is_persistent || !got_uuid_cstr || !eq_str_ci(got_uuid_cstr, ctx.uuid_str)) {
        msg_void(nsuuid, sel_registerName("release"));
        g_ctx = NULL;
        objc_autoreleasePoolPop(pool);
        write_buf("isolated WKWebsiteDataStore identifier verification failed", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_STORE_FAILED;
    }
    ctx.store_id_match = 1;
    msg_void(nsuuid, sel_registerName("release"));

    /* 3. Build hardened WKWebViewConfiguration:
     *    - Isolated WKWebsiteDataStore
     *    - Zero script message handlers (default empty WKUserContentController)
     *    - Zero custom WKURLSchemeHandler
     *    - javaScriptCanOpenWindowsAutomatically = NO
     *    - developerExtrasEnabled = NO (where selector exists)
     *    - inactiveSchedulingPolicy = None (in self-test so offscreen window isn't suspended)
     */
    Class cls_cfg = objc_getClass("WKWebViewConfiguration");
    id cfg = msg_id(msg_id((id)cls_cfg, sel_registerName("alloc")), sel_registerName("init"));
    if (!cfg) {
        g_ctx = NULL;
        objc_autoreleasePoolPop(pool);
        write_buf("WKWebViewConfiguration init failed", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }
    msg_void_id(cfg, sel_registerName("setWebsiteDataStore:"), store);

    id prefs = msg_id(cfg, sel_registerName("preferences"));
    if (prefs) {
        msg_void_bool(prefs, sel_registerName("setJavaScriptCanOpenWindowsAutomatically:"), 0);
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
    id webview = msg_init_webview(
        msg_id((id)cls_wv, sel_registerName("alloc")),
        sel_registerName("initWithFrame:configuration:"),
        frame, cfg);
    msg_void(cfg, sel_registerName("release"));
    if (!webview) {
        g_ctx = NULL;
        objc_autoreleasePoolPop(pool);
        write_buf("WKWebView initWithFrame:configuration: failed", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }
    ctx.webview = webview;

    SEL sel_inspect = sel_registerName("setInspectable:");
    if (msg_bool_sel(webview, sel_registerName("respondsToSelector:"), sel_inspect)) {
        msg_void_bool(webview, sel_inspect, 0);
    }

    /* 5. Attach navigation & UI delegates. */
    id nav_del = msg_id(msg_id((id)objc_getClass("X0xWasmHostNavDelegate"), sel_registerName("alloc")), sel_registerName("init"));
    id ui_del = msg_id(msg_id((id)objc_getClass("X0xWasmHostUIDelegate"), sel_registerName("alloc")), sel_registerName("init"));
    id win_del = msg_id(msg_id((id)objc_getClass("X0xWasmHostWindowDelegate"), sel_registerName("alloc")), sel_registerName("init"));
    msg_void_id(webview, sel_registerName("setNavigationDelegate:"), nav_del);
    msg_void_id(webview, sel_registerName("setUIDelegate:"), ui_del);

    /* 6. Create host NSWindow (never shown in self-test/headless mode). */
    Class cls_win = objc_getClass("NSWindow");
    id window = msg_init_window(
        msg_id((id)cls_win, sel_registerName("alloc")),
        sel_registerName("initWithContentRect:styleMask:backing:defer:"),
        frame, X0X_NS_WIN_STYLE_DEFAULT, X0X_NS_BACKING_BUFFERED, 0);
    if (!window) {
        msg_void_id(webview, sel_registerName("setNavigationDelegate:"), NULL);
        msg_void_id(webview, sel_registerName("setUIDelegate:"), NULL);
        msg_void(webview, sel_registerName("release"));
        msg_void(nav_del, sel_registerName("release"));
        msg_void(ui_del, sel_registerName("release"));
        msg_void(win_del, sel_registerName("release"));
        g_ctx = NULL;
        objc_autoreleasePoolPop(pool);
        write_buf("NSWindow init failed", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INTERNAL;
    }
    ctx.window = window;
    msg_void_bool(window, sel_registerName("setReleasedWhenClosed:"), 0);
    msg_void_id(window, sel_registerName("setDelegate:"), win_del);
    msg_void_id(window, sel_registerName("setTitle:"), nsstring_from_cstr("x0x Wasm App"));
    msg_void_id(window, sel_registerName("setContentView:"), webview);
    if (!ctx.self_test && !(flags & X0X_WASM_FLAG_HEADLESS)) {
        msg_void_id(window, sel_registerName("makeKeyAndOrderFront:"), NULL);
    } else if (ctx.self_test) {
        /* Order an invisible, non-focus-stealing window behind other windows so
         * document.visibilityState is 'visible' and WebKit dispatches
         * requestMediaCapturePermissionForOrigin: rather than deferring getUserMedia. */
        msg_void_double(window, sel_registerName("setAlphaValue:"), 0.0);
        msg_void_bool(window, sel_registerName("setIgnoresMouseEvents:"), 1);
        msg_void_id(window, sel_registerName("orderBack:"), NULL);
    }

    /* 7. Start loading the validated origin URL. */
    Class cls_url = objc_getClass("NSURL");
    Class cls_req = objc_getClass("NSURLRequest");
    id nsurl = msg_id_id((id)cls_url, sel_registerName("URLWithString:"), nsstring_from_cstr(ctx.origin));
    id nsreq = nsurl ? msg_id_id((id)cls_req, sel_registerName("requestWithURL:"), nsurl) : NULL;
    if (!nsreq) {
        msg_void_id(window, sel_registerName("setDelegate:"), NULL);
        msg_void_id(webview, sel_registerName("setNavigationDelegate:"), NULL);
        msg_void_id(webview, sel_registerName("setUIDelegate:"), NULL);
        msg_void(window, sel_registerName("release"));
        msg_void(webview, sel_registerName("release"));
        msg_void(nav_del, sel_registerName("release"));
        msg_void(ui_del, sel_registerName("release"));
        msg_void(win_del, sel_registerName("release"));
        g_ctx = NULL;
        objc_autoreleasePoolPop(pool);
        write_buf("NSURLRequest creation failed", report_ptr, report_len, report_written_ptr, report_written_len);
        return X0X_WASM_ERR_INVALID_ARG;
    }
    (void)msg_id_id(webview, sel_registerName("loadRequest:"), nsreq);

    /* 8. Start stdin watcher in normal mode (exits on stdin EOF or QUIT/SHUTDOWN). */
    if (!ctx.self_test) {
        if (pipe(ctx.wake_pipe) == 0) {
            if (pthread_create(&ctx.stdin_thread, NULL, stdin_watcher_main, &ctx) == 0) {
                ctx.stdin_thread_started = 1;
            }
        }
        if (ctx.timeout_ms > 0u) {
            dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, (int64_t)ctx.timeout_ms * NSEC_PER_MSEC);
            dispatch_after_f(deadline, dispatch_get_main_queue(), &ctx, timeout_fired_on_main);
        }
        /* Emit single readiness line so parent processes / tests can synchronize. */
        fprintf(stdout, "WASM_HOST_READY uuid=%s origin=%s\n", ctx.uuid_str, ctx.origin);
        fflush(stdout);
    } else {
        /* Bounded self-test deadline (guaranteed exit well under Blood's 30 s limit). */
        dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, (int64_t)ctx.timeout_ms * NSEC_PER_MSEC);
        dispatch_after_f(deadline, dispatch_get_main_queue(), &ctx, timeout_fired_on_main);
    }

    /* 9. Run NSApplication main loop until window closes, stdin EOF/QUIT, or self-test ends. */
    msg_void(app, sel_registerName("run"));

    /* 10. Clean teardown: stop stdin watcher thread, detach delegates, release objects. */
    if (ctx.stdin_thread_started) {
        uint8_t wake_byte = 1u;
        (void)write(ctx.wake_pipe[1], &wake_byte, 1u);
        pthread_join(ctx.stdin_thread, NULL);
    }
    if (ctx.wake_pipe[0] >= 0) close(ctx.wake_pipe[0]);
    if (ctx.wake_pipe[1] >= 0) close(ctx.wake_pipe[1]);

    msg_void_id(window, sel_registerName("setDelegate:"), NULL);
    msg_void_id(window, sel_registerName("setContentView:"), NULL);
    msg_void_id(webview, sel_registerName("setNavigationDelegate:"), NULL);
    msg_void_id(webview, sel_registerName("setUIDelegate:"), NULL);
    msg_void(window, sel_registerName("release"));
    msg_void(webview, sel_registerName("release"));
    msg_void(nav_del, sel_registerName("release"));
    msg_void(ui_del, sel_registerName("release"));
    msg_void(win_del, sel_registerName("release"));

    g_ctx = NULL;
    objc_autoreleasePoolPop(pool);

    if (ctx.report[0] == '\0') {
        snprintf(ctx.report, sizeof(ctx.report), "WASM_HOST_EXITED uuid=%s code=%d", ctx.uuid_str, ctx.return_code);
    }
    write_buf(ctx.report, report_ptr, report_len, report_written_ptr, report_written_len);
    return ctx.return_code;
}
