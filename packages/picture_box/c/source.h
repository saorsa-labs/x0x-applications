// Between the parts of the camera and the screen, on macOS.
#pragma once
#include "engine.h"
#include <CoreFoundation/CoreFoundation.h>

// The camera, or what this person shares of their screen. Each has a switch and a guard of its own, both in source.c.
typedef struct Source Source;
extern Source source_camera, source_screen;

// What takes pictures and gives them to source_frame. All words are constants, so that they can be read at any time.
typedef struct {
    // Whether there is one. Never opens it, and never makes the system ask.
    bool (*here)(void);
    // NULL when it may be started, SOURCE_UNDECIDED while the person has not decided, else why not, and "" when that was their own
    // choice. Makes the system ask when nobody was asked yet.
    const char *(*allowed)(uint32_t ticket);
    // NULL when it runs, else why not.
    const char *(*start)(uint32_t ticket);
    // After this it is closed, nothing is asked any more, and no callback runs. Also called when it was only asked for, and
    // after a start that failed.
    void (*stop)(void);
    // Called about ten times a second while it runs. NULL when it may go on, else why not.
    const char *(*check)(void);
} Device;

extern const char SOURCE_UNDECIDED[];
extern const Device source_camera_device, source_screen_device;
// Whether all of a screen is shared, and not one window.
bool source_screen_whole(void);

// One picture, on whatever thread the device has. With a ticket that is no longer valid nothing happens.
void source_frame(Source *of, uint32_t ticket, CVPixelBufferRef picture);
// Closes it and says why. When it returns it is closed.
void source_shut(Source *of, const char *why);

// Nobody is in front of this computer: the screen is locked or off, or somebody else uses it.
bool source_away(void);
// From now on both are closed before the computer sleeps.
void source_listen_for_sleep(void);
// Keeps the screen on, because whoever talks does not touch the keys. It takes 0 or what it returned before.
uint32_t source_stay_awake(const char *why);
void source_sleep_again(uint32_t held);
