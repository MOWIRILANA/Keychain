#ifndef EYE_H
#define EYE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define EYE_DISPLAY_WIDTH 128
#define EYE_DISPLAY_HEIGHT 64
#define EYE_FRAMEBUFFER_SIZE \
    (EYE_DISPLAY_WIDTH * EYE_DISPLAY_HEIGHT / 8)

typedef struct {
    size_t frame_index;
} eye_animation_t;

esp_err_t eye_animation_init(eye_animation_t *animation);
esp_err_t eye_animation_next(
    eye_animation_t *animation,
    uint8_t *framebuffer,
    size_t framebuffer_size,
    uint32_t *delay_ms
);

esp_err_t eye_draw_frame(
    uint8_t *framebuffer,
    size_t framebuffer_size,
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y,
    bool blink
);

#endif
