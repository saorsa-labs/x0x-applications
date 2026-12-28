// The real camera, the one that the system uses. source.c decides when it is opened, and no test starts it.
#import <AVFoundation/AVFoundation.h>
#include "source.h"

static const char NO_CAMERA[] = "There is no camera.";
static const char NOT_STARTED[] = "The camera could not be started.";
static const char GONE[] = "The camera was unplugged or used by something else, so it is closed.";
static const char NOT_ALLOWED[] = "The system does not let this app use the camera.";

@interface PictureBoxEye : NSObject <AVCaptureVideoDataOutputSampleBufferDelegate> {
  @public
    uint32_t ticket;
}
@end

@implementation PictureBoxEye
- (void)captureOutput:(AVCaptureOutput *)output didOutputSampleBuffer:(CMSampleBufferRef)sample fromConnection:(AVCaptureConnection *)connection {
    CVImageBufferRef picture = CMSampleBufferGetImageBuffer(sample);
    if (picture) source_frame(&source_camera, ticket, picture);
}
@end

static AVCaptureDevice *device;
static AVCaptureSession *session;
static AVCaptureVideoDataOutput *output;
static PictureBoxEye *eye;
static dispatch_queue_t queue;

static bool here(void) {
    @autoreleasepool {
        return [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo] != nil;
    }
}

// Permission. Reading how it stands never makes the system ask.
static const char *allowed(uint32_t ticket) {
    (void)ticket;
    static bool asked;
    @autoreleasepool {
        AVAuthorizationStatus stands = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
        if (stands == AVAuthorizationStatusAuthorized) return NULL;
        // The system ends an app that asks without saying what for.
        NSBundle *app = NSBundle.mainBundle;
        bool silent = app.bundleIdentifier && ![app objectForInfoDictionaryKey:@"NSCameraUsageDescription"];
        if (stands != AVAuthorizationStatusNotDetermined || silent) return NOT_ALLOWED;
        if (!asked) {
            asked = true;
            // The answer is read above, so nothing is left for the block to do.
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL yes) { (void)yes; }];
        }
        return SOURCE_UNDECIDED;
    }
}

// Starting and stopping.

static const char *check(void) {
    @autoreleasepool {
        return device.connected && session.running ? NULL : GONE;
    }
}

static const char *open_it(uint32_t ticket) {
    device = [AVCaptureDevice defaultDeviceWithMediaType:AVMediaTypeVideo];
    if (!device) return NO_CAMERA;
    AVCaptureDeviceInput *input = [AVCaptureDeviceInput deviceInputWithDevice:device error:nil];
    session = [AVCaptureSession new];
    output = [AVCaptureVideoDataOutput new];
    eye = [PictureBoxEye new];
    eye->ticket = ticket;
    if (!queue) queue = dispatch_queue_create("picture_box.camera", DISPATCH_QUEUE_SERIAL);
    if (!input || ![session canAddInput:input]) return NOT_STARTED;
    [session beginConfiguration];
    [session addInput:input];
    for (AVCaptureSessionPreset size in @[ AVCaptureSessionPreset1280x720, AVCaptureSessionPreset640x480, AVCaptureSessionPreset1920x1080, AVCaptureSessionPresetMedium ]) {
        if (![session canSetSessionPreset:size]) continue;
        session.sessionPreset = size;
        break;
    }
    output.videoSettings = @{(id)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange)};
    output.alwaysDiscardsLateVideoFrames = YES;
    [output setSampleBufferDelegate:eye queue:queue];
    bool fits = [session canAddOutput:output];
    if (fits) [session addOutput:output];
    [session commitConfiguration];
    if (!fits) return NOT_STARTED;
    [session startRunning];
    return session.running ? NULL : NOT_STARTED;
}

static const char *start(uint32_t ticket) {
    @autoreleasepool {
        @try {
            return open_it(ticket);
        } @catch (NSException *odd) {
            return NOT_STARTED;
        }
    }
}

static void stop(void) {
    @autoreleasepool {
        @try {
            [session stopRunning];
            [output setSampleBufferDelegate:nil queue:nil];
        } @catch (NSException *odd) {
        }
        // What still waits there finds its ticket gone.
        if (queue) dispatch_sync(queue, ^{});
        // Without anybody who holds it the device is closed, whatever became of the above.
        device = nil;
        session = nil;
        output = nil;
        eye = nil;
    }
}

const Device source_camera_device = {here, allowed, start, stop, check};
