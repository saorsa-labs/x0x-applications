// Portable Opus codec for Linux and Windows with identical wire framing to opus_mac.c.
// Uses libopus loaded dynamically at runtime (dlopen / LoadLibraryExW) by default so builds
// need zero extra link-time libraries; compile with -DVOICE_BOX_LINK_LIBOPUS=1 to link directly.
#include "engine.h"
#include <string.h>

enum {
    BITS_A_SECOND = 32000,
    VB_OPUS_OK = 0,
    VB_OPUS_APPLICATION_VOIP = 2048,
    VB_OPUS_SET_BITRATE_REQUEST = 4002,
};

#if defined(VOICE_BOX_LINK_LIBOPUS)
// Declare only the float/lifecycle symbols to avoid colliding with engine.h's opus_encode / opus_decode.
typedef struct OpusEncoder VbOpusEncoder;
typedef struct OpusDecoder VbOpusDecoder;
extern VbOpusEncoder *opus_encoder_create(int32_t fs, int channels, int application, int *error);
extern void opus_encoder_destroy(VbOpusEncoder *st);
extern int opus_encoder_ctl(VbOpusEncoder *st, int request, ...);
extern int32_t opus_encode_float(VbOpusEncoder *st, const float *pcm, int frame_size, uint8_t *data, int32_t max_data_bytes);
extern VbOpusDecoder *opus_decoder_create(int32_t fs, int channels, int *error);
extern void opus_decoder_destroy(VbOpusDecoder *st);
extern int opus_decode_float(VbOpusDecoder *st, const uint8_t *data, int32_t len, float *pcm, int frame_size, int decode_fec);

static struct {
    bool ready;
    VbOpusEncoder *(*encoder_create)(int32_t fs, int channels, int application, int *error);
    void (*encoder_destroy)(VbOpusEncoder *st);
    int32_t (*encode_float)(VbOpusEncoder *st, const float *pcm, int frame_size, uint8_t *data, int32_t max_data_bytes);
    VbOpusDecoder *(*decoder_create)(int32_t fs, int channels, int *error);
    void (*decoder_destroy)(VbOpusDecoder *st);
    int (*decode_float)(VbOpusDecoder *st, const uint8_t *data, int32_t len, float *pcm, int frame_size, int decode_fec);
} lib;

static bool load_opus(void) {
    if (lib.ready) return true;
    lib.encoder_create = opus_encoder_create;
    lib.encoder_destroy = opus_encoder_destroy;
    lib.encode_float = opus_encode_float;
    lib.decoder_create = opus_decoder_create;
    lib.decoder_destroy = opus_decoder_destroy;
    lib.decode_float = opus_decode_float;
    lib.ready = true;
    return true;
}

static void set_bitrate(VbOpusEncoder *enc, int32_t bps) {
    (void)opus_encoder_ctl(enc, VB_OPUS_SET_BITRATE_REQUEST, bps);
}

#else

#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#include <pthread.h>
#endif

typedef struct OpusEncoder VbOpusEncoder;
typedef struct OpusDecoder VbOpusDecoder;

static struct {
    bool ready;
    void *handle;
    VbOpusEncoder *(*encoder_create)(int32_t fs, int channels, int application, int *error);
    void (*encoder_destroy)(VbOpusEncoder *st);
    int (*encoder_ctl)(VbOpusEncoder *st, int request, ...);
    int32_t (*encode_float)(VbOpusEncoder *st, const float *pcm, int frame_size, uint8_t *data, int32_t max_data_bytes);
    VbOpusDecoder *(*decoder_create)(int32_t fs, int channels, int *error);
    void (*decoder_destroy)(VbOpusDecoder *st);
    int (*decode_float)(VbOpusDecoder *st, const uint8_t *data, int32_t len, float *pcm, int frame_size, int decode_fec);
} lib;

static void *load_sym(void *handle, const char *name) {
#if defined(_WIN32)
    FARPROC p = GetProcAddress((HMODULE)handle, name);
    void *out = NULL;
    memcpy(&out, &p, sizeof out);
    return out;
#else
    return dlsym(handle, name);
#endif
}

static void close_lib(void *handle) {
    if (!handle) return;
#if defined(_WIN32)
    FreeLibrary((HMODULE)handle);
#else
    dlclose(handle);
#endif
}

static void load_opus_impl(void) {
#if defined(_WIN32)
    // Restrict lookup to the application directory to prevent DLL planting via CWD or PATH.
    HMODULE h = LoadLibraryExW(L"opus.dll", NULL, LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    if (!h) h = LoadLibraryExW(L"libopus-0.dll", NULL, LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
    lib.handle = (void *)h;
#else
    lib.handle = dlopen("libopus.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!lib.handle) lib.handle = dlopen("libopus.so", RTLD_LAZY | RTLD_LOCAL);
#endif
    if (!lib.handle) return;

    void *p_ec = load_sym(lib.handle, "opus_encoder_create");
    void *p_ed = load_sym(lib.handle, "opus_encoder_destroy");
    void *p_ect = load_sym(lib.handle, "opus_encoder_ctl");
    void *p_ef = load_sym(lib.handle, "opus_encode_float");
    void *p_dc = load_sym(lib.handle, "opus_decoder_create");
    void *p_dd = load_sym(lib.handle, "opus_decoder_destroy");
    void *p_df = load_sym(lib.handle, "opus_decode_float");

    if (!p_ec || !p_ed || !p_ect || !p_ef || !p_dc || !p_dd || !p_df) {
        close_lib(lib.handle);
        lib.handle = NULL;
        return;
    }
    memcpy(&lib.encoder_create, &p_ec, sizeof lib.encoder_create);
    memcpy(&lib.encoder_destroy, &p_ed, sizeof lib.encoder_destroy);
    memcpy(&lib.encoder_ctl, &p_ect, sizeof lib.encoder_ctl);
    memcpy(&lib.encode_float, &p_ef, sizeof lib.encode_float);
    memcpy(&lib.decoder_create, &p_dc, sizeof lib.decoder_create);
    memcpy(&lib.decoder_destroy, &p_dd, sizeof lib.decoder_destroy);
    memcpy(&lib.decode_float, &p_df, sizeof lib.decode_float);
    lib.ready = true;
}

#if defined(_WIN32)
static INIT_ONCE opus_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK opus_once_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once, (void)param, (void)ctx;
    load_opus_impl();
    return TRUE;
}
static bool load_opus(void) {
    InitOnceExecuteOnce(&opus_once, opus_once_cb, NULL, NULL);
    return lib.ready;
}
#else
static pthread_once_t opus_once = PTHREAD_ONCE_INIT;
static bool load_opus(void) {
    pthread_once(&opus_once, load_opus_impl);
    return lib.ready;
}
#endif

static void set_bitrate(VbOpusEncoder *enc, int32_t bps) {
    if (lib.encoder_ctl) (void)lib.encoder_ctl(enc, VB_OPUS_SET_BITRATE_REQUEST, bps);
}

#endif

static VbOpusEncoder *encoder;
static VbOpusDecoder *decoder;

static bool encoder_ready(void) {
    if (encoder) return true;
    if (!load_opus()) return false;
    int err = VB_OPUS_OK;
    encoder = lib.encoder_create(RATE, 1, VB_OPUS_APPLICATION_VOIP, &err);
    if (!encoder || err != VB_OPUS_OK) {
        if (encoder) lib.encoder_destroy(encoder);
        encoder = NULL;
        return false;
    }
    set_bitrate(encoder, BITS_A_SECOND);
    return true;
}

bool opus_open(void) {
    if (!load_opus()) return false;
    int err = VB_OPUS_OK;
    decoder = lib.decoder_create(RATE, 1, &err);
    if (!decoder || err != VB_OPUS_OK) {
        if (decoder) lib.decoder_destroy(decoder);
        decoder = NULL;
        return false;
    }
    return encoder_ready() && decoder;
}

void opus_forget_microphone(void) {
    if (encoder && lib.encoder_destroy) lib.encoder_destroy(encoder);
    encoder = NULL;
}

void opus_close(void) {
    opus_forget_microphone();
    if (decoder && lib.decoder_destroy) lib.decoder_destroy(decoder);
    decoder = NULL;
}

size_t opus_encode(const float samples[FRAME], uint8_t packet[PACKET_MOST]) {
    if (!encoder_ready()) return 0;
    int32_t len = lib.encode_float(encoder, samples, FRAME, packet, PACKET_MOST);
    if (len <= 0 || len > PACKET_MOST) return 0;
    return (size_t)len;
}

bool opus_decode(const uint8_t *packet, size_t len, float samples[FRAME]) {
    if (!decoder || !load_opus() || len > PACKET_MOST) return false;
    int count = lib.decode_float(decoder, packet, (int32_t)len, samples, FRAME, 0);
    if (count <= 0) return false;
    if (count < FRAME) {
        memmove(samples + (FRAME - (size_t)count), samples, (size_t)count * sizeof(float));
        memset(samples, 0, (FRAME - (size_t)count) * sizeof(float));
    }
    return true;
}
