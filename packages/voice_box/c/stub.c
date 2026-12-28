// For systems whose sound is not done yet. It opens nothing, not even a pretend box.
#include "voice_box.h"
#include <string.h>

static const char NOT_YET[] = "Calls are not possible on this system yet.";

uint32_t voice_box_possible(void) { return 0; }

int32_t voice_box_open(const uint8_t *microphone, size_t microphone_len, const uint8_t *speaker, size_t speaker_len,
                       uint32_t pretend) {
    (void)microphone, (void)microphone_len, (void)speaker, (void)speaker_len, (void)pretend;
    return 0;
}

int32_t voice_box_take(uint8_t *packet, size_t room) {
    (void)packet, (void)room;
    return -1;
}

uint32_t voice_box_give(const uint8_t *packet, size_t len) {
    (void)packet, (void)len;
    return 0;
}

uint32_t voice_box_lost(void) { return 0; }
uint32_t voice_box_silence(void) { return 0; }
void voice_box_mute(uint32_t on) { (void)on; }

void voice_box_levels(float *levels, size_t len) {
    for (size_t i = 0; i < len; i++) levels[i] = 0;
}

size_t voice_box_devices(uint32_t pretend, uint8_t *text, size_t room) {
    (void)pretend, (void)text, (void)room;
    return 0;
}

void voice_box_close(void) {}

size_t voice_box_why(uint8_t *text, size_t room) {
    size_t len = sizeof NOT_YET - 1;
    if (len > room) return 0;
    memcpy(text, NOT_YET, len);
    return len;
}

uint32_t voice_box_gone(void) { return 0; }

void voice_box_pretend_turn(const float *microphone, size_t recorded, float *speaker, size_t played) {
    (void)microphone, (void)recorded;
    for (size_t i = 0; i < played; i++) speaker[i] = 0;
}
