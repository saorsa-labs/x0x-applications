// For a person at the computer: opens the real camera, or asks what to share of the real screen, and says what it gave.
// Pictures stay in memory. Nothing starts without the argument, and no other test uses this program.
#include "../picture_box.h"
#import <AppKit/AppKit.h>

enum { ROOM = 1 << 20, PIXELS = 1920 * 1920 * 4 };

static uint8_t bytes[ROOM], pixels[PIXELS];
static int32_t decoder = -1;
static PictureBoxSize seen;
static PictureBoxEncoded about;
static int pictures;
static size_t sent;

static double seconds(void) { return NSProcessInfo.processInfo.systemUptime; }

static void say_why(uint32_t source) {
    char why[256] = {0};
    picture_box_source_why(source, (uint8_t *)why, sizeof why - 1);
    printf("\n%s\n", *why ? why : "It ended without a reason, as after a choice of your own.");
}

// What the other side would see of it.
static void look(void) {
    PictureBoxSize size;
    picture_box_decode(decoder, bytes, about.len);
    while (picture_box_next_picture(decoder, &size)) {
        picture_box_take_picture(decoder, pixels, (size_t)size.w * size.h * 4);
        if (size.w != seen.w || size.h != seen.h) printf("\nThe other side would see %u x %u.\n", size.w, size.h);
        seen = size;
    }
}

// Takes what there is until `end`, and says whether it is still open.
static bool take_until(uint32_t source, double end) {
    double told = 0;
    for (; seconds() < end; usleep(4000)) {
        int32_t any = picture_box_source_next(source, &about, 0);
        if (any < 0) return false;
        if (any && picture_box_source_take(source, bytes, sizeof bytes)) {
            pictures++, sent += about.len;
            look();
        }
        if (seconds() > told + 0.2) printf("\r%5d pictures", pictures), fflush(stdout), told = seconds();
    }
    return true;
}

static int camera(void) {
    double clicked = seconds();
    picture_box_source_open(PICTURE_BOX_CAMERA, 0);
    while (!pictures)
        if (!take_until(PICTURE_BOX_CAMERA, seconds() + 0.05)) return say_why(PICTURE_BOX_CAMERA), 1;
    double first = seconds();
    pictures = 0, sent = 0;
    if (!take_until(PICTURE_BOX_CAMERA, first + 5)) return say_why(PICTURE_BOX_CAMERA), 1;
    printf("\n%.1f a second, %zu kbit/s. The first came after %.1f s, with the time that macOS asked you.\n", pictures / 5.0, sent * 8 / 5000, first - clicked);
    printf("Now nobody asks for pictures any more. The green light has to go out within about 3 seconds:\n");
    sleep(4);
    say_why(PICTURE_BOX_CAMERA);
    printf("Now it opens again. Lock the screen, or let the computer sleep, within 20 seconds. Then unlock it and read on.\n");
    picture_box_source_open(PICTURE_BOX_CAMERA, 0);
    if (!take_until(PICTURE_BOX_CAMERA, seconds() + 20)) say_why(PICTURE_BOX_CAMERA);
    picture_box_source_close(PICTURE_BOX_CAMERA);
    printf("\nIt is closed, and the light has to be out.\n");
    return 0;
}

static int screen(void) {
    static const char *const TRY[] = {
        "Choose one window. Move it, make it larger and smaller, put it behind others, and then close it.",
        "Choose a whole screen. Then end it in the menu bar, with macOS's own sign for sharing.",
        "Choose anything. Then lock the screen, unlock it and read on.",
        "Choose nothing, and close macOS's window.",
    };
    for (size_t i = 0; i < sizeof TRY / sizeof *TRY; i++) {
        printf("\n%zu of %zu: %s You have a minute.\n", i + 1, sizeof TRY / sizeof *TRY, TRY[i]);
        pictures = 0;
        picture_box_source_open(PICTURE_BOX_SCREEN, 0);
        double end = seconds() + 60;
        bool told = false, open = true;
        while (open && seconds() < end) {
            open = take_until(PICTURE_BOX_SCREEN, seconds() + 0.1);
            if (open && pictures && !told) told = true, printf("\nThis is %s.\n", picture_box_screen_whole() ? "a whole screen" : "one window");
        }
        if (!open) say_why(PICTURE_BOX_SCREEN);
        picture_box_source_close(PICTURE_BOX_SCREEN);
        printf("\nNow nothing is shared, and macOS's sign in the menu bar has to be gone.\n");
        sleep(2);
    }
    return 0;
}

int main(int argc, char **argv) {
    int (*tries)(void) = argc != 2 ? NULL : !strcmp(argv[1], "--open-my-camera") ? camera : !strcmp(argv[1], "--share-my-screen") ? screen : NULL;
    if (!tries) {
        fprintf(stderr, "Say --open-my-camera or --share-my-screen if you want that.\n");
        return 2;
    }
    if (!picture_box_can() || !picture_box_source_here(tries == camera ? PICTURE_BOX_CAMERA : PICTURE_BOX_SCREEN)) {
        printf("This computer has none, or cannot make video.\n");
        return 1;
    }
    decoder = picture_box_open_decoder();
    // macOS shows its window for sharing only to an app whose main thread goes round.
    [NSApplication.sharedApplication setActivationPolicy:NSApplicationActivationPolicyRegular];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        exit(tries());
    });
    [NSApp run];
    return 0;
}
