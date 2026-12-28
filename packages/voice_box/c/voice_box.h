// What Blood calls. There is one voice box in a program, so there is never a second open microphone.
#pragma once
#include <stddef.h>
#include <stdint.h>

// 0 where nothing here can work, because the sound of this system is not done yet.
uint32_t voice_box_possible(void);

// 1 when it is open, 0 when not: voice_box_why() then says why. Without `pretend` this opens the real microphone.
int32_t voice_box_open(const uint8_t *microphone, size_t microphone_len, const uint8_t *speaker, size_t speaker_len,
                       uint32_t pretend);
// The bytes of the next 20 ms packet, 0 when there is none yet, -1 when the box is closed. There has to be room for 1176.
int32_t voice_box_take(uint8_t *packet, size_t room);
// These three put 20 ms on the way to the speaker, and return how many ms are waiting there.
uint32_t voice_box_give(const uint8_t *packet, size_t len);
uint32_t voice_box_lost(void);
uint32_t voice_box_silence(void);
void voice_box_mute(uint32_t on);
// Mine and theirs, each from 0 to 1.
void voice_box_levels(float *levels, size_t len);
// One line for each device: marks, id, name, with tabs between them. Never asks for permission.
size_t voice_box_devices(uint32_t pretend, uint8_t *text, size_t room);
void voice_box_close(void);
size_t voice_box_why(uint8_t *text, size_t room);
// What was chosen and is not used, because it was gone or refused: 1 for the microphone, 2 for the speaker, 3 for both.
uint32_t voice_box_gone(void);
// One turn of the audio callback of a pretend box. Does nothing to a real one.
void voice_box_pretend_turn(const float *microphone, size_t recorded, float *speaker, size_t played);
