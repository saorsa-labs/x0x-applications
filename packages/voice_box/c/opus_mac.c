// Opus from macOS itself, so there is no library to ship.
#include "engine.h"
#include <AudioToolbox/AudioToolbox.h>
#include <string.h>

enum { BITS_A_SECOND = 32000, ROOM = 4000, NO_MORE = 'none' };

static const AudioStreamBasicDescription pcm = {
    RATE, kAudioFormatLinearPCM, kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked, 4, 1, 4, 1, 32, 0};
static const AudioStreamBasicDescription opus = {RATE, kAudioFormatOpus, 0, 0, FRAME, 0, 1, 0, 0};

static AudioConverterRef encoder, decoder;
// A converter may look at what it was fed until it asks again, so this does not live on a stack.
static float to_encode[FRAME];
static uint8_t to_decode[PACKET_MOST];

typedef struct {
    void *data;
    UInt32 bytes, packets;
    AudioStreamPacketDescription about;
} Food;

static OSStatus feed(AudioConverterRef c, UInt32 *packets, AudioBufferList *into, AudioStreamPacketDescription **about,
                     void *user) {
    (void)c;
    Food *food = user;
    *packets = food->packets;
    into->mBuffers[0] = (AudioBuffer){1, food->bytes, food->data};
    if (!food->packets) return NO_MORE;
    food->about = (AudioStreamPacketDescription){0, 0, food->bytes};
    if (about) *about = &food->about;
    food->packets = food->bytes = 0;
    return noErr;
}

static bool encoder_ready(void) {
    if (encoder) return true;
    UInt32 rate = BITS_A_SECOND;
    if (AudioConverterNew(&pcm, &opus, &encoder)) encoder = NULL;
    else if (AudioConverterSetProperty(encoder, kAudioConverterEncodeBitRate, sizeof rate, &rate)) opus_forget_microphone();
    return encoder;
}

// Only after opus_close.
bool opus_open(void) {
    if (AudioConverterNew(&opus, &pcm, &decoder)) decoder = NULL;
    return encoder_ready() && decoder;
}

void opus_forget_microphone(void) {
    if (encoder) AudioConverterDispose(encoder);
    encoder = NULL;
    memset(to_encode, 0, sizeof to_encode);
}

void opus_close(void) {
    opus_forget_microphone();
    if (decoder) AudioConverterDispose(decoder);
    decoder = NULL;
    memset(to_decode, 0, sizeof to_decode);
}

size_t opus_encode(const float samples[FRAME], uint8_t packet[PACKET_MOST]) {
    if (!encoder_ready()) return 0;
    memcpy(to_encode, samples, sizeof to_encode);
    uint8_t made[ROOM];
    Food food = {to_encode, sizeof to_encode, FRAME, {0}};
    UInt32 count = 1;
    AudioBufferList out = {1, {{1, sizeof made, made}}};
    AudioStreamPacketDescription about = {0};
    OSStatus status = AudioConverterFillComplexBuffer(encoder, feed, &food, &count, &out, &about);
    if ((status && status != NO_MORE) || count != 1 || about.mDataByteSize > PACKET_MOST) return 0;
    if (about.mStartOffset < 0 || about.mStartOffset > (SInt64)(sizeof made - about.mDataByteSize)) return 0;
    memcpy(packet, made + about.mStartOffset, about.mDataByteSize);
    return about.mDataByteSize;
}

bool opus_decode(const uint8_t *packet, size_t len, float samples[FRAME]) {
    if (!decoder || len > PACKET_MOST) return false;
    memcpy(to_decode, packet, len);
    Food food = {to_decode, (UInt32)len, 1, {0}};
    UInt32 count = FRAME;
    AudioBufferList out = {1, {{1, FRAME * sizeof(float), samples}}};
    OSStatus status = AudioConverterFillComplexBuffer(decoder, feed, &food, &count, &out, NULL);
    if (status && status != NO_MORE) {
        AudioConverterReset(decoder);
        return false;
    }
    // The first packet of all comes out a little short. The gap goes before the sound.
    if (count < FRAME) {
        memmove(samples + (FRAME - count), samples, count * sizeof(float));
        memset(samples, 0, (FRAME - count) * sizeof(float));
    }
    return count > 0;
}
