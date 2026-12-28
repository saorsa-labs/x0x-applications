// The real screen: what this person chooses to share, in the system's own window and not in one of ours, so this app never
// learns what else there was to choose from. source.c decides when it is asked for, and no test does.
// From macOS 15.2 on, because an older one does not say that a shared window was closed.
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include "source.h"

static const char TOO_OLD[] = "Sharing the screen needs a newer macOS.";
static const char NOT_ASKED[] = "The system could not ask what to share.";
static const char NOT_STARTED[] = "Sharing could not be started.";
static const char NOT_ALLOWED[] = "The system does not let this app share the screen.";
static const char GONE[] = "What you shared is not there any more, so nothing is shared.";
static const char ENDED[] = "The system ended the sharing.";
// What this person did themself in the system's window or menu is no news to them.
static const char OWN_CHOICE[] = "";

enum { FPS = 15, PATIENCE_S = 3, SETTLE_MS = 400 };

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
// Behind the lock, because the system answers on threads of its own. All of it is of the wish `current`.
static uint32_t current;
static SCContentFilter *chosen API_AVAILABLE(macos(15.2));
static const char *trouble;
static CGSize real_size;

static _Atomic bool whole;

bool source_screen_whole(void) { return atomic_load(&whole); }

static bool here(void) {
    if (@available(macOS 15.2, *)) return true;
    return false;
}

static bool wanted(uint32_t ticket) {
    pthread_mutex_lock(&lock);
    bool yes = ticket == current;
    pthread_mutex_unlock(&lock);
    return yes;
}

// Whether it came in time.
static bool wait_for(dispatch_semaphore_t answered) {
    return dispatch_semaphore_wait(answered, dispatch_time(DISPATCH_TIME_NOW, PATIENCE_S * (int64_t)NSEC_PER_SEC)) == 0;
}

// The first reason counts.
static void went_wrong(uint32_t ticket, const char *why) {
    pthread_mutex_lock(&lock);
    if (ticket == current && !trouble) trouble = why;
    pthread_mutex_unlock(&lock);
}

API_AVAILABLE(macos(15.2))
static const char *reason(NSError *error, const char *otherwise) {
    if (![error.domain isEqualToString:SCStreamErrorDomain]) return otherwise;
    if (error.code == SCStreamErrorUserStopped) return OWN_CHOICE;
    if (error.code == SCStreamErrorUserDeclined) return NOT_ALLOWED;
    return otherwise;
}

// One for each wish. It hears what is chosen, and then the pictures of that.
API_AVAILABLE(macos(15.2))
@interface PictureBoxShare : NSObject <SCContentSharingPickerObserver, SCStreamDelegate, SCStreamOutput> {
  @public
    uint32_t ticket;
}
@end

@implementation PictureBoxShare
- (void)contentSharingPicker:(SCContentSharingPicker *)picker didUpdateWithFilter:(SCContentFilter *)filter forStream:(SCStream *)stream {
    pthread_mutex_lock(&lock);
    // The first choice stands. For another one there is another click.
    if (ticket == current && !chosen) chosen = filter;
    pthread_mutex_unlock(&lock);
}

- (void)contentSharingPicker:(SCContentSharingPicker *)picker didCancelForStream:(SCStream *)stream {
    pthread_mutex_lock(&lock);
    if (ticket == current && !chosen && !trouble) trouble = OWN_CHOICE;
    pthread_mutex_unlock(&lock);
}

- (void)contentSharingPickerStartDidFailWithError:(NSError *)error {
    went_wrong(ticket, NOT_ASKED);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
    went_wrong(ticket, reason(error, ENDED));
}

- (void)streamDidBecomeInactive:(SCStream *)stream {
    went_wrong(ticket, GONE);
}

- (void)stream:(SCStream *)stream didOutputSampleBuffer:(CMSampleBufferRef)sample ofType:(SCStreamOutputType)type {
    if (type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sample)) return;
    NSArray *all = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(sample, false);
    NSDictionary *about = all.firstObject;
    CVImageBufferRef picture = CMSampleBufferGetImageBuffer(sample);
    // The system also tells that nothing has changed, or that there is nothing to see.
    NSInteger status = [about[SCStreamFrameInfoStatus] integerValue];
    if (status == SCFrameStatusStopped) went_wrong(ticket, GONE);
    if (!picture || (status != SCFrameStatusComplete && status != SCFrameStatusStarted)) return;
    CGRect place;
    NSDictionary *on_screen = about[SCStreamFrameInfoScreenRect];
    double scale = [about[SCStreamFrameInfoScaleFactor] doubleValue];
    if ([on_screen isKindOfClass:NSDictionary.class] && scale > 0 && CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)on_screen, &place)) {
        pthread_mutex_lock(&lock);
        if (ticket == current) real_size = CGSizeMake(place.size.width * scale, place.size.height * scale);
        pthread_mutex_unlock(&lock);
    }
    source_frame(&source_screen, ticket, picture);
}
@end

// Of the door in source.c.
static PictureBoxShare *share API_AVAILABLE(macos(15.2));
static SCStream *stream API_AVAILABLE(macos(15.2));
static CGSize asked_size;
static dispatch_queue_t queue;
// Signalled when the system has answered whether the stream runs.
static dispatch_semaphore_t started;
// `stop` gave up waiting for the answer to this ticket's start, and to every one before it.
static _Atomic uint32_t left;
static NSTimeInterval sized;

// The system's window. Only the main thread touches it, and what is asked for first is done first.

API_AVAILABLE(macos(15.2))
static void show_picker(PictureBoxShare *mine) {
    if (!wanted(mine->ticket)) return;
    SCContentSharingPicker *picker = SCContentSharingPicker.sharedPicker;
    SCContentSharingPickerConfiguration *how = [SCContentSharingPickerConfiguration new];
    // One window, or a whole screen. Not a whole app: a window that opens later was not chosen.
    how.allowedPickerModes = SCContentSharingPickerModeSingleWindow | SCContentSharingPickerModeSingleDisplay;
    how.allowsChangingSelectedContent = NO;
    picker.defaultConfiguration = how;
    picker.maximumStreamCount = @1;
    [picker addObserver:mine];
    picker.active = YES;
    [picker present];
}

API_AVAILABLE(macos(15.2))
static void hide_picker(PictureBoxShare *mine) {
    [SCContentSharingPicker.sharedPicker removeObserver:mine];
    SCContentSharingPicker.sharedPicker.active = NO;
}

API_AVAILABLE(macos(15.2))
static void on_main(PictureBoxShare *mine, void (*does)(PictureBoxShare *)) {
    dispatch_async(dispatch_get_main_queue(), ^{
        @autoreleasepool {
            @try {
                does(mine);
            } @catch (NSException *odd) {
                went_wrong(mine->ticket, NOT_ASKED);
            }
        }
    });
}

// Nothing is remembered from the last time: each time this person chooses anew.
static const char *allowed(uint32_t ticket) {
    if (@available(macOS 15.2, *)) {
        @autoreleasepool {
            pthread_mutex_lock(&lock);
            bool new = current != ticket, ready = !new && chosen;
            const char *why = new ? NULL : trouble;
            if (new) current = ticket, chosen = nil, trouble = NULL, real_size = CGSizeZero;
            pthread_mutex_unlock(&lock);
            if (new) {
                share = [PictureBoxShare new];
                share->ticket = ticket;
                on_main(share, show_picker);
            }
            return why ? why : ready ? NULL : SOURCE_UNDECIDED;
        }
    }
    return TOO_OLD;
}

// As large as it is, or as large as can be sent, in its own shape.
static CGSize fits(CGSize size) {
    double by = fmin(1, fmin(MOST_WIDE / size.width, MOST_HIGH / size.height));
    double w = floor(size.width * by / 2) * 2, h = floor(size.height * by / 2) * 2;
    return CGSizeMake(fmax(w, LEAST_SIDE), fmax(h, LEAST_SIDE));
}

API_AVAILABLE(macos(15.2))
static SCStreamConfiguration *form(CGSize size) {
    SCStreamConfiguration *how = [SCStreamConfiguration new];
    how.width = (size_t)size.width;
    how.height = (size_t)size.height;
    how.scalesToFit = YES;
    how.pixelFormat = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
    how.colorMatrix = kCVImageBufferYCbCrMatrix_ITU_R_709_2;
    how.colorSpaceName = kCGColorSpaceITUR_709;
    how.minimumFrameInterval = CMTimeMake(1, FPS);
    how.captureResolution = SCCaptureResolutionBest;
    // The edge of a window, without the shadow that would make it smaller.
    how.ignoreShadowsSingleWindow = YES;
    how.showsCursor = YES;
    how.capturesAudio = NO;
    return how;
}

API_AVAILABLE(macos(15.2))
static const char *open_it(uint32_t ticket) {
    pthread_mutex_lock(&lock);
    SCContentFilter *filter = chosen;
    pthread_mutex_unlock(&lock);
    CGSize size = filter.contentRect.size;
    double scale = filter.pointPixelScale;
    if (!filter || !(size.width > 0 && size.height > 0 && scale > 0)) return NOT_STARTED;
    asked_size = fits(CGSizeMake(size.width * scale, size.height * scale));
    // Whatever is not plainly one window is said to be all of it.
    atomic_store(&whole, filter.style != SCShareableContentStyleWindow);
    if (!queue) queue = dispatch_queue_create("picture_box.screen", DISPATCH_QUEUE_SERIAL);
    SCStream *one = [[SCStream alloc] initWithFilter:filter configuration:form(asked_size) delegate:share];
    if (!one || ![one addStreamOutput:share type:SCStreamOutputTypeScreen sampleHandlerQueue:queue error:nil]) return NOT_STARTED;
    stream = one;
    dispatch_semaphore_t answered = dispatch_semaphore_create(0);
    started = answered;
    // Not waited for: the system may ask this person something first. Without any picture source.c ends it.
    [one startCaptureWithCompletionHandler:^(NSError *error) {
        if (error) went_wrong(ticket, reason(error, NOT_STARTED));
        // It took so long that nobody waits any more to stop it.
        else if (ticket <= atomic_load(&left)) [one stopCaptureWithCompletionHandler:nil];
        dispatch_semaphore_signal(answered);
    }];
    return NULL;
}

static const char *start(uint32_t ticket) {
    if (@available(macOS 15.2, *)) {
        @autoreleasepool {
            @try {
                return open_it(ticket);
            } @catch (NSException *odd) {
                return NOT_STARTED;
            }
        }
    }
    return TOO_OLD;
}

static const char *check(void) {
    pthread_mutex_lock(&lock);
    const char *why = trouble;
    CGSize now = real_size;
    pthread_mutex_unlock(&lock);
    if (why) return why;
    if (@available(macOS 15.2, *)) {
        // A window that got another shape would have black edges. Not at every step while somebody still pulls at it.
        CGSize size = now.width > 0 && now.height > 0 ? fits(now) : asked_size;
        NSTimeInterval at = NSProcessInfo.processInfo.systemUptime;
        if (CGSizeEqualToSize(size, asked_size) || at < sized + SETTLE_MS / 1000.0) return NULL;
        asked_size = size;
        sized = at;
        @autoreleasepool {
            @try {
                [stream updateConfiguration:form(size) completionHandler:nil];
            } @catch (NSException *odd) {
            }
        }
    }
    return NULL;
}

static void stop(void) {
    if (@available(macOS 15.2, *)) {
        @autoreleasepool {
            pthread_mutex_lock(&lock);
            current = 0;
            chosen = nil;
            pthread_mutex_unlock(&lock);
            if (stream) {
                dispatch_semaphore_t answered = dispatch_semaphore_create(0);
                // One that is only starting cannot be stopped yet.
                if (!wait_for(started)) atomic_store(&left, share->ticket);
                @try {
                    [stream stopCaptureWithCompletionHandler:^(NSError *error) {
                        dispatch_semaphore_signal(answered);
                    }];
                    wait_for(answered);
                    [stream removeStreamOutput:share type:SCStreamOutputTypeScreen error:nil];
                } @catch (NSException *odd) {
                }
                // What still waits there finds its ticket gone.
                dispatch_sync(queue, ^{});
                stream = nil;
                started = nil;
            }
            if (share) on_main(share, hide_picker);
            share = nil;
        }
    }
    atomic_store(&whole, false);
}

const Device source_screen_device = {here, allowed, start, stop, check};
