// For systems whose pictures are not done yet. The made-up pictures in pattern.c work everywhere.
#include "picture_box.h"

uint32_t picture_box_can(void) { return 0; }

int32_t picture_box_open_encoder(uint32_t w, uint32_t h, uint32_t fps, uint32_t kbit) {
    (void)w, (void)h, (void)fps, (void)kbit;
    return PICTURE_BOX_NOT_HERE;
}

uint32_t picture_box_encode(int32_t handle, const uint8_t *pixels, size_t len, uint64_t at_ms, uint32_t key) {
    (void)handle, (void)pixels, (void)len, (void)at_ms, (void)key;
    return 0;
}

uint32_t picture_box_next_encoded(int32_t handle, PictureBoxEncoded *about) {
    (void)handle, (void)about;
    return 0;
}

uint32_t picture_box_take_encoded(int32_t handle, uint8_t *bytes, size_t room) {
    (void)handle, (void)bytes, (void)room;
    return 0;
}

uint32_t picture_box_set_rate(int32_t handle, uint32_t kbit) {
    (void)handle, (void)kbit;
    return 0;
}

void picture_box_close_encoder(int32_t handle) { (void)handle; }

int32_t picture_box_open_decoder(void) { return PICTURE_BOX_NOT_HERE; }

int32_t picture_box_decode(int32_t handle, const uint8_t *bytes, size_t len) {
    (void)handle, (void)bytes, (void)len;
    return PICTURE_BOX_BAD;
}

uint32_t picture_box_next_picture(int32_t handle, PictureBoxSize *size) {
    (void)handle, (void)size;
    return 0;
}

uint32_t picture_box_take_picture(int32_t handle, uint8_t *pixels, size_t len) {
    (void)handle, (void)pixels, (void)len;
    return 0;
}

void picture_box_close_decoder(int32_t handle) { (void)handle; }

uint32_t picture_box_source_here(uint32_t source) {
    (void)source;
    return 0;
}

void picture_box_source_open(uint32_t source, uint32_t pretend) { (void)source, (void)pretend; }
void picture_box_source_end(uint32_t source) { (void)source; }
void picture_box_source_close(uint32_t source) { (void)source; }

int32_t picture_box_source_next(uint32_t source, PictureBoxEncoded *about, uint32_t key) {
    (void)source, (void)about, (void)key;
    return -1;
}

uint32_t picture_box_source_take(uint32_t source, uint8_t *bytes, size_t room) {
    (void)source, (void)bytes, (void)room;
    return 0;
}

size_t picture_box_source_why(uint32_t source, uint8_t *text, size_t room) {
    (void)source, (void)text, (void)room;
    return 0;
}

uint32_t picture_box_source_pretend(uint32_t source, uint32_t w, uint32_t h, const uint8_t *pixels, size_t len) {
    (void)source, (void)w, (void)h, (void)pixels, (void)len;
    return 0;
}

uint32_t picture_box_camera_mirror(PictureBoxSize *size) {
    (void)size;
    return 0;
}

uint32_t picture_box_camera_take_mirror(uint8_t *pixels, size_t len) {
    (void)pixels, (void)len;
    return 0;
}

uint32_t picture_box_screen_whole(void) { return 0; }
