// For a person at the computer: opens the real microphone for 5 seconds, then plays back what it heard.
// The ids of a microphone and a speaker can follow. Try two that do not belong together, too.
// Sound stays in memory. Nothing starts without the argument, and no other test uses this program.
#include "../voice_box.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { SECONDS = 5, PACKETS = SECONDS * 50, ROOM = 1176 };

static void say_why(void) {
    char why[256] = {0};
    voice_box_why((uint8_t *)why, sizeof why - 1);
    printf("%s\n", *why ? why : "No reason given.");
}

static void bar(const char *whose, float level) {
    int n = (int)(level * 40);
    printf("\r%s %.*s%*s", whose, n, "########################################", 40 - n, "");
    fflush(stdout);
}

int main(int argc, char **argv) {
    if (argc < 2 || argc > 4 || strcmp(argv[1], "--open-my-microphone")) {
        fprintf(stderr, "Say --open-my-microphone if you want that, and then, if you like, the id of a microphone\n"
                        "and that of a speaker from the list that it prints. \"\" is the system's own.\n");
        return 2;
    }
    const char *microphone = argc > 2 ? argv[2] : "", *speaker = argc > 3 ? argv[3] : "";
    static uint8_t kept[PACKETS][ROOM], text[65536];
    static int32_t lens[PACKETS];
    printf("Marks (1 microphone, 2 speaker, 4 and 8 the usual ones), id and name:\n%.*s\n",
           (int)voice_box_devices(0, text, sizeof text), text);
    if (!voice_box_open((const uint8_t *)microphone, strlen(microphone), (const uint8_t *)speaker, strlen(speaker), 0)) {
        say_why();
        return 1;
    }
    if (voice_box_gone()) printf("Not as you chose. "), say_why();
    float levels[2];
    printf("Speak for %d seconds.\n", SECONDS);
    for (int n = 0; n < PACKETS; usleep(5000)) {
        int32_t len = voice_box_take(kept[n], ROOM);
        if (len < 0) {
            say_why();
            return 1;
        }
        if (len > 0) lens[n++] = len;
        voice_box_levels(levels, 2);
        bar("you ", levels[0]);
    }
    printf("\nThis is what it heard. It is muted now, so your own bar must stay empty.\n");
    voice_box_mute(1);
    for (int n = 0; n < PACKETS;) {
        static uint8_t unused[ROOM];
        while (voice_box_take(unused, ROOM) > 0) {}
        for (uint32_t waiting = 0; n < PACKETS && waiting < 60; n++) waiting = voice_box_give(kept[n], (size_t)lens[n]);
        voice_box_levels(levels, 2);
        bar("back", levels[1]);
        if (levels[0] > 0) printf("\nNot muted!\n");
        usleep(20000);
    }
    memset(kept, 0, sizeof kept);
    printf("\nNow nobody asks for sound any more. The orange dot in the menu bar has to go away within about 3 seconds:\n");
    sleep(4);
    say_why();
    voice_box_close();
    return 0;
}
