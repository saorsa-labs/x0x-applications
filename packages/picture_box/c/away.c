// Sleep, the locked screen, and the screen that is off: nothing is shown to others then.
#include "source.h"
#include <ApplicationServices/ApplicationServices.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/IOPMLib.h>

static void power_changed(void *power, io_service_t service, natural_t what, void *argument) {
    (void)service;
    if (what == kIOMessageSystemWillSleep) {
        source_shut(&source_camera, "The computer went to sleep, so the camera was closed.");
        source_shut(&source_screen, "The computer went to sleep, so nothing is shared any more.");
    }
    if (what == kIOMessageSystemWillSleep || what == kIOMessageCanSystemSleep) IOAllowPowerChange(*(io_connect_t *)power, (long)argument);
}

// Once for the life of the program. The system waits with sleeping until power_changed has answered.
void source_listen_for_sleep(void) {
    static pthread_mutex_t one = PTHREAD_MUTEX_INITIALIZER;
    static io_connect_t power;
    IONotificationPortRef port = NULL;
    io_object_t notifier;
    pthread_mutex_lock(&one);
    if (!power && (power = IORegisterForSystemPower(&power, &port, power_changed, &notifier)))
        IONotificationPortSetDispatchQueue(port, dispatch_queue_create("picture_box.sleep", NULL));
    pthread_mutex_unlock(&one);
}

// Asked again and again, because the notice of it only comes to a main thread that runs a loop.
bool source_away(void) {
    CFDictionaryRef now = CGSessionCopyCurrentDictionary();
    if (!now) return true;
    CFTypeRef locked = CFDictionaryGetValue(now, CFSTR("CGSSessionScreenIsLocked"));
    CFTypeRef in_front = CFDictionaryGetValue(now, kCGSessionOnConsoleKey);
    bool yes = (locked && CFEqual(locked, kCFBooleanTrue)) || (in_front && CFEqual(in_front, kCFBooleanFalse)) ||
                CGDisplayIsAsleep(CGMainDisplayID());
    CFRelease(now);
    return yes;
}

uint32_t source_stay_awake(const char *why) {
    IOPMAssertionID held = 0;
    CFStringRef text = CFStringCreateWithCString(NULL, why, kCFStringEncodingUTF8);
    bool no = !text || IOPMAssertionCreateWithName(kIOPMAssertPreventUserIdleDisplaySleep, kIOPMAssertionLevelOn, text, &held);
    if (text) CFRelease(text);
    return no ? 0 : held;
}

void source_sleep_again(uint32_t held) {
    if (held) IOPMAssertionRelease(held);
}
