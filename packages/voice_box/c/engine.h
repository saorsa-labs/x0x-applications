// Between the parts of the voice box.
#pragma once
#include "voice_box.h"
#include <stdbool.h>

enum { RATE = 48000, FRAME = 960, PACKET_MOST = 1176, ID_ROOM = 256 };

// Empty means: whatever the system uses.
typedef struct {
    char microphone[ID_ROOM], speaker[ID_ROOM];
} Choice;

typedef enum { ALL_WELL, START_AGAIN, GIVE_UP } Health;

// Whatever drives engine_record and engine_play. All words are constants, so that they can be read at any time.
typedef struct {
    // NULL when it may be opened, STILL_ASKING while the person has not decided, else why not.
    // Only with `ask` may the system put the question.
    const char *(*allowed)(bool ask);
    // NULL when it runs, else why not. Clears a choice that is gone, and says so in the note.
    const char *(*start)(uint32_t ticket, Choice *choice, const char **note);
    // After this no callback runs. Also called after a start that failed.
    void (*stop)(void);
    // Called about ten times a second while it runs.
    Health (*check)(const Choice *choice, const char **why);
    size_t (*devices)(uint8_t *text, size_t room);
} Device;

extern const char STILL_ASKING[];
extern const char NOT_ALLOWED[];
extern const Device real_device;

// The two halves of the audio callback. A ticket that is no longer valid gets silence and leaves nothing behind.
void engine_record(uint32_t ticket, const float *samples, size_t n);
void engine_play(uint32_t ticket, float *samples, size_t n);
// While somebody is in, a running device is not stopped. Whoever got true must leave again, soon.
bool engine_enter(uint32_t ticket);
void engine_leave(void);
void engine_shut(const char *why);

enum { IS_MICROPHONE = 1, IS_SPEAKER = 2, DEFAULT_MICROPHONE = 4, DEFAULT_SPEAKER = 8 };
size_t engine_line(uint8_t *text, size_t room, size_t used, unsigned marks, const char *id, const char *name);

bool opus_open(void);
void opus_close(void);
// Whatever the encoder still held of the microphone is gone after this.
void opus_forget_microphone(void);
// The length of the packet, or 0.
size_t opus_encode(const float samples[FRAME], uint8_t packet[PACKET_MOST]);
bool opus_decode(const uint8_t *packet, size_t len, float samples[FRAME]);
