#include "../lib/eye.h"

#include <string.h>

typedef struct {
    int pupil_offset_x;
    int pupil_offset_y;
    bool blink;
    uint32_t delay_ms;
} eye_animation_frame_t;

static const eye_animation_frame_t animation_frames[] = {
    {0, 0, false, 1800},
    {-5, 0, false, 700},
    {5, 0, false, 700},
    {0, -4, false, 700},
    {0, 4, false, 700},
    {0, 0, true, 150},
    {0, 0, false, 2500},
};

static void draw_pixel(
    uint8_t *framebuffer,
    int x,
    int y,
    bool color
)
{
    if (x < 0 || x >= EYE_DISPLAY_WIDTH ||
        y < 0 || y >= EYE_DISPLAY_HEIGHT) {
        return;
    }

    size_t index = (size_t)x + (size_t)(y / 8) * EYE_DISPLAY_WIDTH;
    uint8_t mask = (uint8_t)(1U << (y % 8));

    if (color) {
        framebuffer[index] |= mask;
    } else {
        framebuffer[index] &= (uint8_t)~mask;
    }
}

static void draw_filled_ellipse(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int radius_x,
    int radius_y,
    bool color
)
{
    if (radius_x <= 0 || radius_y <= 0) {
        return;
    }

    for (int y = -radius_y; y <= radius_y; y++) {
        for (int x = -radius_x; x <= radius_x; x++) {
            float normalized_x = (float)x / radius_x;
            float normalized_y = (float)y / radius_y;

            if ((normalized_x * normalized_x +
                 normalized_y * normalized_y) <= 1.0f) {
                draw_pixel(
                    framebuffer,
                    center_x + x,
                    center_y + y,
                    color
                );
            }
        }
    }
}

static void draw_filled_circle(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int radius,
    bool color
)
{
    draw_filled_ellipse(
        framebuffer,
        center_x,
        center_y,
        radius,
        radius,
        color
    );
}

static void draw_eye(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int eye_width,
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y,
    bool blink
)
{
    if (blink) {
        draw_filled_ellipse(
            framebuffer,
            center_x,
            center_y,
            eye_width,
            2,
            true
        );
        draw_filled_ellipse(
            framebuffer,
            center_x,
            center_y,
            eye_width - 3,
            1,
            false
        );
        return;
    }

    draw_filled_ellipse(
        framebuffer,
        center_x,
        center_y,
        eye_width,
        eye_height,
        true
    );
    draw_filled_circle(
        framebuffer,
        center_x + pupil_offset_x,
        center_y + pupil_offset_y,
        7,
        false
    );
    draw_filled_circle(
        framebuffer,
        center_x + pupil_offset_x - 2,
        center_y + pupil_offset_y - 3,
        2,
        true
    );
}

esp_err_t eye_draw_frame(
    uint8_t *framebuffer,
    size_t framebuffer_size,
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y,
    bool blink
)
{
    if (framebuffer == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (framebuffer_size < EYE_FRAMEBUFFER_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (eye_height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    memset(framebuffer, 0, EYE_FRAMEBUFFER_SIZE);

    draw_eye(
        framebuffer,
        36,
        32,
        25,
        eye_height,
        pupil_offset_x,
        pupil_offset_y,
        blink
    );
    draw_eye(
        framebuffer,
        92,
        32,
        25,
        eye_height,
        pupil_offset_x,
        pupil_offset_y,
        blink
    );

    return ESP_OK;
}

esp_err_t eye_animation_init(eye_animation_t *animation)
{
    if (animation == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    animation->frame_index = 0;
    return ESP_OK;
}

esp_err_t eye_animation_next(
    eye_animation_t *animation,
    uint8_t *framebuffer,
    size_t framebuffer_size,
    uint32_t *delay_ms
)
{
    if (animation == NULL || delay_ms == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (animation->frame_index >=
        sizeof(animation_frames) / sizeof(animation_frames[0])) {
        return ESP_ERR_INVALID_STATE;
    }

    const eye_animation_frame_t *frame =
        &animation_frames[animation->frame_index];
    esp_err_t result = eye_draw_frame(
        framebuffer,
        framebuffer_size,
        18,
        frame->pupil_offset_x,
        frame->pupil_offset_y,
        frame->blink
    );
    if (result != ESP_OK) {
        return result;
    }

    *delay_ms = frame->delay_ms;
    animation->frame_index =
        (animation->frame_index + 1) %
        (sizeof(animation_frames) / sizeof(animation_frames[0]));
    return ESP_OK;
}
