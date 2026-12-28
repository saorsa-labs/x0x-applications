// What Blood calls. Only picture_box_source_open reaches a camera or a screen.
//
// A handle is above 0. All calls for one handle come from one thread at a time; different handles may be used at once.
// A handle that is closed, or never was one, is safe everywhere: nothing happens.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Why there is no handle.
enum {
    PICTURE_BOX_NOT_HERE = 0,
    PICTURE_BOX_WRONG_SIZE = -1,
    PICTURE_BOX_WRONG_RATE = -2,
    PICTURE_BOX_TOO_MANY = -3,
    PICTURE_BOX_REFUSED = -4,
};

// What became of what was decoded.
enum { PICTURE_BOX_BAD = 0, PICTURE_BOX_NEEDS_KEY = 1, PICTURE_BOX_WAITS = 2, PICTURE_BOX_PICTURE = 3 };

typedef struct {
    uint64_t len, at_ms, key;
} PictureBoxEncoded;

typedef struct {
    uint32_t w, h;
} PictureBoxSize;

// 1 when this system turns pictures into H.264. The first call tries it, which takes a moment.
uint32_t picture_box_can(void);

int32_t picture_box_open_encoder(uint32_t w, uint32_t h, uint32_t fps, uint32_t kbit);
// 1 when the picture was taken. `len` has to be w * h * 4.
uint32_t picture_box_encode(int32_t handle, const uint8_t *pixels, size_t len, uint64_t at_ms, uint32_t key);
// 1 when there is an encoded picture, and then what it is. It stays until it is taken.
uint32_t picture_box_next_encoded(int32_t handle, PictureBoxEncoded *about);
uint32_t picture_box_take_encoded(int32_t handle, uint8_t *bytes, size_t room);
uint32_t picture_box_set_rate(int32_t handle, uint32_t kbit);
void picture_box_close_encoder(int32_t handle);

int32_t picture_box_open_decoder(void);
int32_t picture_box_decode(int32_t handle, const uint8_t *bytes, size_t len);
// 1 when there is a picture that nobody took yet. It stays until it is taken or a newer one comes.
uint32_t picture_box_next_picture(int32_t handle, PictureBoxSize *size);
uint32_t picture_box_take_picture(int32_t handle, uint8_t *pixels, size_t len);
void picture_box_close_decoder(int32_t handle);

// A made-up picture, and which one it is: from 0 to 4095, or -1 when that cannot be read.
void picture_box_pattern(uint32_t w, uint32_t h, uint64_t n, uint8_t *pixels, size_t len);
int32_t picture_box_pattern_number(uint32_t w, uint32_t h, const uint8_t *pixels, size_t len);

// The camera of this person, and what they share of their screen. There is one of each in a program, and neither knows of the
// other. All of this can be called from any thread, and only closing waits.
enum { PICTURE_BOX_CAMERA = 0, PICTURE_BOX_SCREEN = 1 };

// 1 when this system has one. Never opens it.
uint32_t picture_box_source_here(uint32_t source);
// Begins to open it. For the camera the system asks for permission if nobody was asked yet. For the screen it asks each time
// what is to be shared, with a window of its own, which needs a main thread that runs a loop. With `pretend` no device is
// touched and nobody is asked.
void picture_box_source_open(uint32_t source, uint32_t pretend);
// 1 when there is an encoded picture, 0 when not yet, -1 when it is closed. It is also the sign of life that keeps it open.
int32_t picture_box_source_next(uint32_t source, PictureBoxEncoded *about, uint32_t key);
uint32_t picture_box_source_take(uint32_t source, uint8_t *bytes, size_t room);
// Ends it without waiting for the system: from now on no picture is let in and none comes out, and the device follows.
void picture_box_source_end(uint32_t source);
// When it returns it is closed, and nothing of it is left.
void picture_box_source_close(uint32_t source);
size_t picture_box_source_why(uint32_t source, uint8_t *text, size_t room);
// One picture of the pretended one, RGBA. Does nothing to a real one.
uint32_t picture_box_source_pretend(uint32_t source, uint32_t w, uint32_t h, const uint8_t *pixels, size_t len);
// The newest picture of the camera as this person sees it in a mirror: 1 when there is one that nobody took yet.
uint32_t picture_box_camera_mirror(PictureBoxSize *size);
uint32_t picture_box_camera_take_mirror(uint8_t *pixels, size_t len);
// 1 when a whole screen is shared, and not one window.
uint32_t picture_box_screen_whole(void);
