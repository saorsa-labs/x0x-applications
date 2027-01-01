// Portable Opus codec for Linux and Windows with identical wire framing to opus_mac.c.
// Uses libopus loaded dynamically at runtime (dlopen / LoadLibraryW) by default so builds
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
#endif

typedef struct OpusEncoder VbOpusEncoder;
typedef struct OpusDecoder VbOpusDecoder;

static struct {
    bool tried;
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

static void *sym(void *handle, const char *name) {
#if defined(_WIN32)
    return (void *)(uintptr_t)GetProcAddress((HMODULE)handle, name);
#else
    return dlsym(handle, name);
#endif
}

static bool load_opus(void) {
    if (lib.tried) return lib.ready;
    lib.tried = true;
#if defined(_WIN32)
    HMODULE h = LoadLibraryW(L"opus.dll");
    if (!h) h = LoadLibraryW(L"libopus-0.dll");
    lib.handle = (void *)h;
#else
    lib.handle = dlopen("libopus.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!lib.handle) lib.handle = dlopen("libopus.so", RTLD_LAZY | RTLD_LOCAL);
#endif
    if (!lib.handle) return false;

    *(void **)&lib.encoder_create = sym(lib.handle, "opus_encoder_create");
    *(void **)&lib.encoder_destroy = sym(lib.handle, "opus_encoder_destroy");
    *(void **)&lib.encoder_ctl = sym(lib.handle, "opus_encoder_ctl");
    *(void **)&lib.encode_float = sym(lib.handle, "opus_encode_float");
    *(void **)&lib.decoder_create = sym(lib.handle, "opus_decoder_create");
    *(void **)&lib.decoder_destroy = sym(lib.handle, "opus_decoder_destroy");
    *(void **)&lib.decode_float = sym(lib.handle, "opus_decode_float");

    lib.ready = lib.encoder_create && lib.encoder_destroy && lib.encoder_ctl && lib.encode_float &&
                lib.decoder_create && lib.decoder_destroy && lib.decode_float;
    return lib.ready;
}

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
