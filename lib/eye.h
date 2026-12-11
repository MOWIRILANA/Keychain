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

#define EYE_HEIGHT_MIN 10
#define EYE_HEIGHT_MAX 24
#define EYE_HEIGHT_DEFAULT 18

#define EYE_SPEED_PCT_MIN 50
#define EYE_SPEED_PCT_MAX 200
#define EYE_SPEED_PCT_DEFAULT 100

typedef enum {
    EYE_THEME_NORMAL = 0,
    EYE_THEME_HAPPY,
    EYE_THEME_ANGRY,
    EYE_THEME_SLEEPY,
    EYE_THEME_LOVE,
    EYE_THEME_WINK,
    EYE_THEME_COUNT
} eye_theme_t;

typedef struct {
    eye_theme_t theme;
    uint8_t speed_pct;
    uint8_t eye_height;
    bool auto_blink;
    bool invert;
} eye_config_t;

typedef struct {
    size_t frame_index;
} eye_animation_t;

void eye_config_default(eye_config_t *config);
const char *eye_theme_name(eye_theme_t theme);
bool eye_theme_from_name(const char *name, eye_theme_t *theme);

esp_err_t eye_animation_init(eye_animation_t *animation);

esp_err_t eye_animation_next(
    eye_animation_t *animation,
    uint8_t *framebuffer,
    size_t framebuffer_size,
    uint32_t *delay_ms
);

esp_err_t eye_animation_next_with_config(
    eye_animation_t *animation,
    const eye_config_t *config,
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

esp_err_t eye_draw_themed_frame(
    uint8_t *framebuffer,
    size_t framebuffer_size,
    const eye_config_t *config,
    int pupil_offset_x,
    int pupil_offset_y,
    bool blink
);

esp_err_t eye_draw_dizzy_frame(
    uint8_t *framebuffer,
    size_t framebuffer_size,
    const eye_config_t *config,
    size_t frame_index
);

esp_err_t eye_draw_info_frame(
    uint8_t *framebuffer,
    size_t framebuffer_size,
    const char *time_text,
    const char *battery_text,
    const char *uptime_text,
    const char *temperature_text,
    bool invert
);

#endif
