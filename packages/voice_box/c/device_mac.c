// The real microphone and speaker: one voice unit of the system for both, which removes the echo and evens out the level.
#include "engine.h"
#include <ApplicationServices/ApplicationServices.h>
#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <dispatch/dispatch.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>

enum { OUT = 0, IN = 1, SLICE_MOST = 4096, LOOK_EVERY = 5, STILL_FOR = 30, STARTS_MOST = 3, TRIES = 3 };

static const char MICROPHONE_GONE[] = "The chosen microphone is not there. The system's own is used now.";
static const char SPEAKER_GONE[] = "The chosen speaker is not there. The system's own is used now.";
static const char CHOICE_REFUSED[] = "What you chose could not be used. The system's own is used now.";
static const char NO_MICROPHONE[] = "There is no microphone.";
static const char NO_SPEAKER[] = "There is no speaker.";
static const char NOT_STARTED[] = "The microphone and the speaker could not be started.";
static const char NO_ANSWER[] = "The microphone stopped answering, so it was closed.";
static const char LOCKED[] = "The screen is locked, so the microphone is closed.";
static const char SLEPT[] = "The computer went to sleep, so the microphone was closed.";

static AudioUnit unit;
static AudioDeviceID used[2];
static float heard[SLICE_MOST];
static _Atomic uint32_t beats;
static uint32_t last_beat;
static int looks, still, starts;

// The audio callbacks.

static OSStatus record(void *ticket, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 n,
                       AudioBufferList *unused) {
    (void)unused;
    if (n > SLICE_MOST) return kAudioUnitErr_TooManyFramesToProcess;
    // A late one must not touch a unit that is being taken down.
    if (!engine_enter((uint32_t)(uintptr_t)ticket)) return noErr;
    AudioBufferList into = {1, {{1, n * (UInt32)sizeof(float), heard}}};
    OSStatus status = AudioUnitRender(unit, flags, time, bus, n, &into);
    AudioBuffer got = into.mBuffers[0];
    if (!status && got.mData && got.mDataByteSize >= n * sizeof(float)) {
        atomic_fetch_add_explicit(&beats, 1, memory_order_relaxed);
        engine_record((uint32_t)(uintptr_t)ticket, got.mData, n);
    }
    engine_leave();
    return status;
}

static OSStatus play(void *ticket, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *time, UInt32 bus, UInt32 n,
                     AudioBufferList *out) {
    (void)flags, (void)time, (void)bus;
    if (!out || !out->mNumberBuffers || !out->mBuffers[0].mData || out->mBuffers[0].mDataByteSize < n * sizeof(float))
        return kAudio_ParamError;
    engine_play((uint32_t)(uintptr_t)ticket, out->mBuffers[0].mData, n);
    return noErr;
}

// Permission. Reading how it stands never makes the system ask.

extern CFStringRef const AVMediaTypeAudio;

static const char *allowed(bool ask) {
    enum { UNDECIDED = 0, YES_IT_MAY = 3 };
    static _Atomic bool asked;
    Class camera = objc_getClass("AVCaptureDevice");
    if (!camera) return NOT_ALLOWED;
    long stands = ((long (*)(Class, SEL, CFStringRef))objc_msgSend)(
        camera, sel_registerName("authorizationStatusForMediaType:"), AVMediaTypeAudio);
    if (stands == YES_IT_MAY) return NULL;
    if (stands != UNDECIDED) return NOT_ALLOWED;
    if (ask && !atomic_exchange(&asked, true)) {
        // The answer is read above, so nothing is left for the block to do, and it can come after we are gone.
        ((void (*)(Class, SEL, CFStringRef, void (^)(signed char)))objc_msgSend)(
            camera, sel_registerName("requestAccessForMediaType:completionHandler:"), AVMediaTypeAudio, ^(signed char yes) {
              (void)yes;
            });
    }
    return STILL_ASKING;
}

// Devices.

static bool read_property(AudioObjectID of, AudioObjectPropertySelector what, void *into, UInt32 size) {
    AudioObjectPropertyAddress at = {what, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain};
    UInt32 got = size;
    return !AudioObjectGetPropertyData(of, &at, 0, NULL, &got, into) && got == size;
}

static bool has_way(AudioDeviceID device, int way) {
    AudioObjectPropertyAddress at = {kAudioDevicePropertyStreams,
                                     way == IN ? kAudioObjectPropertyScopeInput : kAudioObjectPropertyScopeOutput,
                                     kAudioObjectPropertyElementMain};
    UInt32 size = 0;
    return !AudioObjectGetPropertyDataSize(device, &at, 0, NULL, &size) && size > 0;
}

static AudioDeviceID usual(int way) {
    AudioDeviceID device = kAudioObjectUnknown;
    read_property(kAudioObjectSystemObject,
                  way == IN ? kAudioHardwarePropertyDefaultInputDevice : kAudioHardwarePropertyDefaultOutputDevice, &device,
                  sizeof device);
    return device;
}

static AudioDeviceID chosen(const char *id, int way) {
    AudioDeviceID device = kAudioObjectUnknown;
    CFStringRef text = CFStringCreateWithCString(NULL, id, kCFStringEncodingUTF8);
    if (!text) return device;
    AudioObjectPropertyAddress at = {kAudioHardwarePropertyTranslateUIDToDevice, kAudioObjectPropertyScopeGlobal,
                                     kAudioObjectPropertyElementMain};
    UInt32 size = sizeof device;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &at, sizeof text, &text, &size, &device)) device = kAudioObjectUnknown;
    CFRelease(text);
    return device != kAudioObjectUnknown && has_way(device, way) ? device : kAudioObjectUnknown;
}

static AudioDeviceID wanted(const char *id, int way) { return *id ? chosen(id, way) : usual(way); }

static bool read_text(AudioDeviceID device, AudioObjectPropertySelector what, char *into, size_t room) {
    CFStringRef text = NULL;
    if (!read_property(device, what, &text, sizeof text) || !text) return false;
    bool fits = CFStringGetCString(text, into, (CFIndex)room, kCFStringEncodingUTF8);
    CFRelease(text);
    return fits;
}

static size_t devices(uint8_t *text, size_t room) {
    enum { MOST = 128 };
    AudioDeviceID all[MOST];
    AudioObjectPropertyAddress at = {kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal,
                                     kAudioObjectPropertyElementMain};
    UInt32 size = sizeof all;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &at, 0, NULL, &size, all)) return 0;
    AudioDeviceID microphone = usual(IN), speaker = usual(OUT);
    size_t written = 0;
    for (size_t i = 0; i < size / sizeof *all; i++) {
        char id[ID_ROOM], name[ID_ROOM];
        UInt32 hidden = 0;
        unsigned marks = (has_way(all[i], IN) ? IS_MICROPHONE : 0) | (has_way(all[i], OUT) ? IS_SPEAKER : 0) |
                         (all[i] == microphone ? DEFAULT_MICROPHONE : 0) | (all[i] == speaker ? DEFAULT_SPEAKER : 0);
        if (!marks || (read_property(all[i], kAudioDevicePropertyIsHidden, &hidden, sizeof hidden) && hidden)) continue;
        if (!read_text(all[i], kAudioDevicePropertyDeviceUID, id, sizeof id) || strpbrk(id, "\t\r\n")) continue;
        // The voice unit makes one of these for itself while it runs.
        if (!strncmp(id, "VPAUAggregateAudioDevice", 24)) continue;
        if (!read_text(all[i], kAudioObjectPropertyName, name, sizeof name)) strcpy(name, "No name");
        written = engine_line(text, room, written, marks, id, name);
    }
    return written;
}

// Sleep and the locked screen.

static io_connect_t power;

static void power_changed(void *unused, io_service_t service, natural_t what, void *argument) {
    (void)unused, (void)service;
    if (what == kIOMessageSystemWillSleep) engine_shut(SLEPT);
    if (what == kIOMessageSystemWillSleep || what == kIOMessageCanSystemSleep) IOAllowPowerChange(power, (long)argument);
}

// Once for the life of the program. The system waits with sleeping until power_changed has answered.
static void listen_for_sleep(void) {
    IONotificationPortRef port = NULL;
    io_object_t notifier;
    if (power) return;
    power = IORegisterForSystemPower(NULL, &port, power_changed, &notifier);
    if (power) IONotificationPortSetDispatchQueue(port, dispatch_queue_create("voice_box.sleep", NULL));
}

// Asked again and again, because the notice of it only comes to a main thread that runs a loop.
static bool screen_locked(void) {
    CFDictionaryRef session = CGSessionCopyCurrentDictionary();
    if (!session) return true;
    CFTypeRef locked = CFDictionaryGetValue(session, CFSTR("CGSSessionScreenIsLocked"));
    CFTypeRef in_front = CFDictionaryGetValue(session, kCGSessionOnConsoleKey);
    bool yes = (locked && CFEqual(locked, kCFBooleanTrue)) || (in_front && CFEqual(in_front, kCFBooleanFalse));
    CFRelease(session);
    return yes;
}

// Starting and stopping.

static bool set(AudioUnitPropertyID what, AudioUnitScope scope, AudioUnitElement element, const void *value, UInt32 size) {
    return !AudioUnitSetProperty(unit, what, scope, element, value, size);
}

// Apple does not say that a voice unit takes a device for each side. The system's own is used when nothing is set.
static bool set_device(AudioUnitElement way) {
    return set(kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, way, &used[way], sizeof used[way]) ||
           used[way] == usual((int)way);
}

static bool start_unit(uint32_t ticket) {
    AudioComponentDescription voice = {kAudioUnitType_Output, kAudioUnitSubType_VoiceProcessingIO,
                                       kAudioUnitManufacturer_Apple, 0, 0};
    AudioStreamBasicDescription pcm = {
        RATE, kAudioFormatLinearPCM, kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked, 4, 1, 4, 1, 32, 0};
    AudioComponent component = AudioComponentFindNext(NULL, &voice);
    void *user = (void *)(uintptr_t)ticket;
    AURenderCallbackStruct recorder = {record, user}, player = {play, user};
    UInt32 on = 1, off = 0, slice = SLICE_MOST, size = sizeof slice;
    if (!component || AudioComponentInstanceNew(component, &unit)) {
        unit = NULL;
        return false;
    }
    set(kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &slice, sizeof slice);
    set(kAudioUnitProperty_ShouldAllocateBuffer, kAudioUnitScope_Output, IN, &off, sizeof off);
    return set(kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, IN, &on, sizeof on) &&
           set(kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, OUT, &on, sizeof on) &&
           set_device(IN) && set_device(OUT) &&
           set(kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, IN, &pcm, sizeof pcm) &&
           set(kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, OUT, &pcm, sizeof pcm) &&
           set(kAudioOutputUnitProperty_SetInputCallback, kAudioUnitScope_Global, IN, &recorder, sizeof recorder) &&
           set(kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, OUT, &player, sizeof player) &&
           !AudioUnitInitialize(unit) &&
           !AudioUnitGetProperty(unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &slice, &size) &&
           slice <= SLICE_MOST && !AudioOutputUnitStart(unit);
}

static void stop(void) {
    if (unit) {
        AudioOutputUnitStop(unit);
        AudioUnitUninitialize(unit);
        AudioComponentInstanceDispose(unit);
        unit = NULL;
    }
    memset(heard, 0, sizeof heard);
}

static const char *start(uint32_t ticket, Choice *choice, const char **note) {
    if (screen_locked()) return LOCKED;
    listen_for_sleep();
    // Without this the HAL can wait for the loop of a main thread to tell it of new devices.
    AudioObjectPropertyAddress loop = {kAudioHardwarePropertyRunLoop, kAudioObjectPropertyScopeGlobal,
                                       kAudioObjectPropertyElementMain};
    CFRunLoopRef none = NULL;
    AudioObjectSetPropertyData(kAudioObjectSystemObject, &loop, 0, NULL, sizeof none, &none);

    for (int way = OUT; way <= IN; way++) {
        char *id = way == IN ? choice->microphone : choice->speaker;
        used[way] = wanted(id, way);
        if (*id && used[way] == kAudioObjectUnknown) {
            *id = 0;
            *note = way == IN ? MICROPHONE_GONE : SPEAKER_GONE;
            used[way] = usual(way);
        }
        if (used[way] == kAudioObjectUnknown) return way == IN ? NO_MICROPHONE : NO_SPEAKER;
    }
    last_beat = atomic_load(&beats);
    looks = still = 0;
    // A device that was only just plugged in can refuse at first. One that goes on refusing is not used.
    for (int i = 0; i < TRIES; i++) {
        if (i) usleep(100000);
        if (i == TRIES - 1 && (*choice->microphone || *choice->speaker)) {
            *choice->microphone = *choice->speaker = 0;
            *note = CHOICE_REFUSED;
            used[IN] = usual(IN), used[OUT] = usual(OUT);
        }
        if (start_unit(ticket)) return NULL;
        stop();
    }
    return NOT_STARTED;
}

static Health check(const Choice *choice, const char **why) {
    uint32_t beat = atomic_load(&beats);
    if (beat != last_beat) {
        last_beat = beat;
        still = starts = 0;
    } else if (++still > STILL_FOR) {
        *why = NO_ANSWER;
        if (starts++ < STARTS_MOST) return START_AGAIN;
        starts = 0;
        return GIVE_UP;
    }
    if (++looks % LOOK_EVERY) return ALL_WELL;
    if (screen_locked()) {
        *why = LOCKED;
        return GIVE_UP;
    }
    bool same = wanted(choice->microphone, IN) == used[IN] && wanted(choice->speaker, OUT) == used[OUT];
    return same ? ALL_WELL : START_AGAIN;
}

const Device real_device = {allowed, start, stop, check, devices};
