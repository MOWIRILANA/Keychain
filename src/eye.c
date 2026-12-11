#include "../lib/eye.h"

#include <string.h>
#include <strings.h>

#define LEFT_EYE_CENTER_X 36
#define RIGHT_EYE_CENTER_X 92
#define EYE_CENTER_Y 32
#define EYE_WIDTH_RADIUS 23

typedef struct {
    int pupil_offset_x;
    int pupil_offset_y;
    bool blink;
    uint32_t delay_ms;
} eye_animation_frame_t;

typedef struct {
    char character;
    uint8_t columns[5];
} text_glyph_t;

static const text_glyph_t text_glyphs[] = {
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}},
    {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x42, 0x61, 0x51, 0x49, 0x46}},
    {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}},
    {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}},
    {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
    {'8', {0x36, 0x49, 0x49, 0x49, 0x36}},
    {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}},
    {'A', {0x7E, 0x11, 0x11, 0x11, 0x7E}},
    {'B', {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}},
    {'D', {0x7F, 0x41, 0x41, 0x22, 0x1C}},
    {'E', {0x7F, 0x49, 0x49, 0x49, 0x41}},
    {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'M', {0x7F, 0x02, 0x04, 0x02, 0x7F}},
    {'P', {0x7F, 0x09, 0x09, 0x09, 0x06}},
    {'S', {0x26, 0x49, 0x49, 0x49, 0x32}},
    {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U', {0x3F, 0x40, 0x40, 0x40, 0x3F}},
    {'V', {0x1F, 0x20, 0x40, 0x20, 0x1F}},
    {':', {0x00, 0x00, 0x24, 0x00, 0x00}},
    {'.', {0x00, 0x00, 0x60, 0x00, 0x00}},
    {'-', {0x08, 0x08, 0x08, 0x08, 0x08}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}},
};

static const eye_animation_frame_t animation_frames[] = {
    {0, 0, false, 1800},
    {-5, 0, false, 700},
    {5, 0, false, 700},
    {0, -4, false, 700},
    {0, 4, false, 700},
    {0, 0, true, 150},
    {0, 0, false, 2500},
};

static const char *const theme_names[EYE_THEME_COUNT] = {
    "normal",
    "happy",
    "angry",
    "sleepy",
    "love",
    "wink",
};

static int clamp_int(int value, int min_val, int max_val)
{
    if (value < min_val) {
        return min_val;
    }
    if (value > max_val) {
        return max_val;
    }
    return value;
}

void eye_config_default(eye_config_t *config)
{
    if (config == NULL) {
        return;
    }
    config->theme = EYE_THEME_NORMAL;
    config->speed_pct = EYE_SPEED_PCT_DEFAULT;
    config->eye_height = EYE_HEIGHT_DEFAULT;
    config->auto_blink = true;
    config->invert = false;
}

const char *eye_theme_name(eye_theme_t theme)
{
    if ((int)theme < 0 || theme >= EYE_THEME_COUNT) {
        return "unknown";
    }
    return theme_names[theme];
}

bool eye_theme_from_name(const char *name, eye_theme_t *theme)
{
    if (name == NULL || theme == NULL) {
        return false;
    }
    for (int i = 0; i < EYE_THEME_COUNT; i++) {
        if (strcasecmp(name, theme_names[i]) == 0) {
            *theme = (eye_theme_t)i;
            return true;
        }
    }
    return false;
}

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

static void draw_filled_rect(
    uint8_t *framebuffer,
    int x0,
    int y0,
    int x1,
    int y1,
    bool color
)
{
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            draw_pixel(framebuffer, x, y, color);
        }
    }
}

static void draw_line(
    uint8_t *framebuffer,
    int x0,
    int y0,
    int x1,
    int y1,
    bool color
)
{
    int dx = x1 >= x0 ? x1 - x0 : x0 - x1;
    int sx = x0 < x1 ? 1 : -1;
    int dy = y1 >= y0 ? y0 - y1 : y1 - y0;
    int sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;

    while (true) {
        draw_pixel(framebuffer, x0, y0, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }

        int doubled_error = 2 * error;
        if (doubled_error >= dy) {
            error += dy;
            x0 += sx;
        }
        if (doubled_error <= dx) {
            error += dx;
            y0 += sy;
        }
    }
}

static void draw_text(
    uint8_t *framebuffer,
    const char *text,
    int x,
    int y,
    int scale
)
{
    for (size_t i = 0; text[i] != '\0'; i++) {
        const uint8_t *columns = NULL;
        for (size_t glyph_index = 0;
             glyph_index < sizeof(text_glyphs) / sizeof(text_glyphs[0]);
             glyph_index++) {
            if (text_glyphs[glyph_index].character == text[i]) {
                columns = text_glyphs[glyph_index].columns;
                break;
            }
        }

        if (columns != NULL) {
            for (int column = 0; column < 5; column++) {
                for (int row = 0; row < 7; row++) {
                    if ((columns[column] & (1U << row)) != 0U) {
                        for (int dy = 0; dy < scale; dy++) {
                            for (int dx = 0; dx < scale; dx++) {
                                draw_pixel(
                                    framebuffer,
                                    x + (int)i * 6 * scale + column * scale + dx,
                                    y + row * scale + dy,
                                    true
                                );
                            }
                        }
                    }
                }
            }
        }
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

static void draw_mouth(uint8_t *framebuffer, eye_theme_t theme)
{
    const int center_x = EYE_DISPLAY_WIDTH / 2;
    const int mouth_y = 54;

    switch (theme) {
    case EYE_THEME_HAPPY:
    case EYE_THEME_LOVE:
        draw_line(framebuffer, center_x - 6, mouth_y - 2,
                  center_x - 3, mouth_y + 1, true);
        draw_line(framebuffer, center_x - 3, mouth_y + 1,
                  center_x, mouth_y + 2, true);
        draw_line(framebuffer, center_x, mouth_y + 2,
                  center_x + 3, mouth_y + 1, true);
        draw_line(framebuffer, center_x + 3, mouth_y + 1,
                  center_x + 6, mouth_y - 2, true);
        break;
    case EYE_THEME_ANGRY:
        draw_line(framebuffer, center_x - 6, mouth_y + 2,
                  center_x - 3, mouth_y - 1, true);
        draw_line(framebuffer, center_x - 3, mouth_y - 1,
                  center_x, mouth_y - 2, true);
        draw_line(framebuffer, center_x, mouth_y - 2,
                  center_x + 3, mouth_y - 1, true);
        draw_line(framebuffer, center_x + 3, mouth_y - 1,
                  center_x + 6, mouth_y + 2, true);
        break;
    case EYE_THEME_SLEEPY:
        draw_filled_ellipse(framebuffer, center_x, mouth_y, 3, 5, true);
        draw_filled_ellipse(framebuffer, center_x, mouth_y, 1, 3, false);
        break;
    case EYE_THEME_WINK:
        draw_line(framebuffer, center_x - 5, mouth_y + 1,
                  center_x, mouth_y + 1, true);
        draw_line(framebuffer, center_x, mouth_y + 1,
                  center_x + 6, mouth_y - 2, true);
        break;
    case EYE_THEME_NORMAL:
    default:
        draw_line(framebuffer, center_x - 4, mouth_y,
                  center_x + 4, mouth_y, true);
        break;
    }
}

static int edge_cross(int ax, int ay, int bx, int by, int px, int py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

static void draw_filled_triangle(
    uint8_t *framebuffer,
    int x0,
    int y0,
    int x1,
    int y1,
    int x2,
    int y2,
    bool color
)
{
    int min_x = clamp_int(
        x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2),
        0,
        EYE_DISPLAY_WIDTH - 1
    );
    int max_x = clamp_int(
        x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2),
        0,
        EYE_DISPLAY_WIDTH - 1
    );
    int min_y = clamp_int(
        y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2),
        0,
        EYE_DISPLAY_HEIGHT - 1
    );
    int max_y = clamp_int(
        y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2),
        0,
        EYE_DISPLAY_HEIGHT - 1
    );

    int area = edge_cross(x0, y0, x1, y1, x2, y2);
    if (area == 0) {
        return;
    }

    for (int y = min_y; y <= max_y; y++) {
        for (int x = min_x; x <= max_x; x++) {
            int w0 = edge_cross(x1, y1, x2, y2, x, y);
            int w1 = edge_cross(x2, y2, x0, y0, x, y);
            int w2 = edge_cross(x0, y0, x1, y1, x, y);

            if (area > 0) {
                if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
                    draw_pixel(framebuffer, x, y, color);
                }
            } else {
                if (w0 <= 0 && w1 <= 0 && w2 <= 0) {
                    draw_pixel(framebuffer, x, y, color);
                }
            }
        }
    }
}

static void draw_blink_eye(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int eye_width
)
{
    draw_filled_ellipse(framebuffer, center_x, center_y, eye_width, 2, true);
    draw_filled_ellipse(
        framebuffer,
        center_x,
        center_y,
        eye_width - 3,
        1,
        false
    );
}

static void draw_standard_eye(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int eye_width,
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y,
    int pupil_radius
)
{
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
        pupil_radius,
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

static void draw_happy_eye(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int eye_width,
    int eye_height,
    int bounce_y
)
{
    int arc_y = center_y + 4 + (bounce_y / 2);
    draw_filled_ellipse(
        framebuffer,
        center_x,
        arc_y,
        eye_width,
        eye_height,
        true
    );
    draw_filled_ellipse(
        framebuffer,
        center_x,
        arc_y + 6,
        eye_width - 3,
        eye_height - 2,
        false
    );
    draw_filled_rect(
        framebuffer,
        center_x - eye_width - 1,
        arc_y + 4,
        center_x + eye_width + 1,
        EYE_DISPLAY_HEIGHT - 1,
        false
    );
}

static void draw_angry_eye(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int eye_width,
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y,
    bool is_left_eye
)
{
    draw_standard_eye(
        framebuffer,
        center_x,
        center_y,
        eye_width,
        eye_height,
        pupil_offset_x,
        pupil_offset_y + 1,
        5
    );

    int top_y = center_y - eye_height - 1;
    int brow_drop = eye_height / 2 + 2;
    if (is_left_eye) {
        draw_filled_triangle(
            framebuffer,
            center_x - 4,
            top_y,
            center_x + eye_width + 2,
            top_y,
            center_x + eye_width + 2,
            top_y + brow_drop,
            false
        );
    } else {
        draw_filled_triangle(
            framebuffer,
            center_x - eye_width - 2,
            top_y,
            center_x + 4,
            top_y,
            center_x - eye_width - 2,
            top_y + brow_drop,
            false
        );
    }
}

static void draw_sleepy_eye(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int eye_width,
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y
)
{
    draw_standard_eye(
        framebuffer,
        center_x,
        center_y,
        eye_width,
        eye_height,
        pupil_offset_x / 2,
        pupil_offset_y / 2 + 4,
        6
    );

    int lid_y = center_y - 2;
    draw_filled_rect(
        framebuffer,
        center_x - eye_width - 1,
        0,
        center_x + eye_width + 1,
        lid_y,
        false
    );
    draw_filled_rect(
        framebuffer,
        center_x - eye_width + 2,
        lid_y,
        center_x + eye_width - 2,
        lid_y + 1,
        true
    );
}

static void draw_love_eye(
    uint8_t *framebuffer,
    int center_x,
    int center_y,
    int eye_height,
    int pulse_offset
)
{
    int lobe_r = clamp_int((eye_height * 3) / 5 + (pulse_offset > 0 ? 1 : 0), 7, 15);
    int lobe_y = center_y - lobe_r / 2;

    draw_filled_circle(framebuffer, center_x - lobe_r + 1, lobe_y, lobe_r, true);
    draw_filled_circle(framebuffer, center_x + lobe_r - 1, lobe_y, lobe_r, true);
    draw_filled_triangle(
        framebuffer,
        center_x - (lobe_r * 2) + 1,
        lobe_y + 2,
        center_x + (lobe_r * 2) - 1,
        lobe_y + 2,
        center_x,
        center_y + eye_height,
        true
    );
    draw_filled_circle(
        framebuffer,
        center_x - lobe_r / 2 - 2,
        lobe_y - 2,
        2,
        false
    );
}

static void draw_single_themed_eye(
    uint8_t *framebuffer,
    const eye_config_t *config,
    int center_x,
    int center_y,
    int eye_height,
    int pupil_offset_x,
    int pupil_offset_y,
    bool blink,
    bool is_left_eye
)
{
    if (blink) {
        draw_blink_eye(framebuffer, center_x, center_y, EYE_WIDTH_RADIUS);
        return;
    }

    switch (config->theme) {
    case EYE_THEME_HAPPY:
        draw_happy_eye(
            framebuffer,
            center_x,
            center_y,
            EYE_WIDTH_RADIUS,
            eye_height,
            pupil_offset_y
        );
        break;
    case EYE_THEME_ANGRY:
        draw_angry_eye(
            framebuffer,
            center_x,
            center_y,
            EYE_WIDTH_RADIUS,
            eye_height,
            pupil_offset_x,
            pupil_offset_y,
            is_left_eye
        );
        break;
    case EYE_THEME_SLEEPY:
        draw_sleepy_eye(
            framebuffer,
            center_x,
            center_y,
            EYE_WIDTH_RADIUS,
            eye_height,
            pupil_offset_x,
            pupil_offset_y
        );
        break;
    case EYE_THEME_LOVE:
        draw_love_eye(
            framebuffer,
            center_x,
            center_y,
            eye_height,
            pupil_offset_x
        );
        break;
    case EYE_THEME_WINK:
        if (is_left_eye) {
            draw_standard_eye(
                framebuffer,
                center_x,
                center_y,
                EYE_WIDTH_RADIUS,
                eye_height,
                pupil_offset_x,
                pupil_offset_y,
                7
            );
        } else {
            draw_happy_eye(
                framebuffer,
                center_x,
                center_y,
                EYE_WIDTH_RADIUS,
                eye_height,
                pupil_offset_y
            );
        }
        break;
    case EYE_THEME_NORMAL:
    default:
        draw_standard_eye(
            framebuffer,
            center_x,
            center_y,
            EYE_WIDTH_RADIUS,
            eye_height,
            pupil_offset_x,
            pupil_offset_y,
            7
        );
        break;
    }
}

esp_err_t eye_draw_themed_frame(
    uint8_t *framebuffer,
    size_t framebuffer_size,
    const eye_config_t *config,
    int pupil_offset_x,
    int pupil_offset_y,
    bool blink
)
{
    if (framebuffer == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (framebuffer_size < EYE_FRAMEBUFFER_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }

    int eye_height = clamp_int(
        config->eye_height,
        EYE_HEIGHT_MIN,
        EYE_HEIGHT_MAX
    );

    memset(framebuffer, 0, EYE_FRAMEBUFFER_SIZE);

    draw_single_themed_eye(
        framebuffer,
        config,
        LEFT_EYE_CENTER_X,
        EYE_CENTER_Y,
        eye_height,
        pupil_offset_x,
        pupil_offset_y,
        blink,
        true
    );
    draw_single_themed_eye(
        framebuffer,
        config,
        RIGHT_EYE_CENTER_X,
        EYE_CENTER_Y,
        eye_height,
        pupil_offset_x,
        pupil_offset_y,
        blink,
        false
    );

    draw_mouth(framebuffer, config->theme);

    if (config->invert) {
        for (size_t i = 0; i < EYE_FRAMEBUFFER_SIZE; i++) {
            framebuffer[i] ^= 0xFFU;
        }
    }

    return ESP_OK;
}

esp_err_t eye_draw_dizzy_frame(
    uint8_t *framebuffer,
    size_t framebuffer_size,
    const eye_config_t *config,
    size_t frame_index
)
{
    if (framebuffer == NULL || config == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (framebuffer_size < EYE_FRAMEBUFFER_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }

    static const int8_t orbit_x[] = {0, 3, 4, 3, 0, -3, -4, -3};
    static const int8_t orbit_y[] = {-4, -3, 0, 3, 4, 3, 0, -3};
    static const int8_t sparkle_x[] = {0, 1, 2, 1, 0, -1, -2, -1};
    static const int8_t sparkle_y[] = {-2, -1, 0, 1, 2, 1, 0, -1};
    size_t phase = frame_index % (sizeof(orbit_x) / sizeof(orbit_x[0]));
    int eye_height = clamp_int(
        config->eye_height,
        EYE_HEIGHT_MIN,
        EYE_HEIGHT_MAX
    );

    memset(framebuffer, 0, EYE_FRAMEBUFFER_SIZE);
    const int eye_centers[] = {LEFT_EYE_CENTER_X, RIGHT_EYE_CENTER_X};
    for (size_t i = 0; i < sizeof(eye_centers) / sizeof(eye_centers[0]); i++) {
        int center_x = eye_centers[i];
        int center_y = EYE_CENTER_Y;
        draw_filled_ellipse(
            framebuffer,
            center_x,
            center_y,
            EYE_WIDTH_RADIUS,
            eye_height,
            true
        );
        draw_filled_circle(
            framebuffer,
            center_x,
            center_y,
            8,
            false
        );
        draw_filled_circle(
            framebuffer,
            center_x + orbit_x[phase],
            center_y + orbit_y[phase],
            2,
            true
        );
    }

    int sparkle_center_x = 116 + sparkle_x[phase];
    int sparkle_center_y = 8 + sparkle_y[phase];
    draw_line(
        framebuffer,
        sparkle_center_x - 2,
        sparkle_center_y,
        sparkle_center_x + 2,
        sparkle_center_y,
        true
    );
    draw_line(
        framebuffer,
        sparkle_center_x,
        sparkle_center_y - 2,
        sparkle_center_x,
        sparkle_center_y + 2,
        true
    );
    if ((phase % 2U) == 0U) {
        draw_line(
            framebuffer,
            sparkle_center_x - 1,
            sparkle_center_y - 1,
            sparkle_center_x + 1,
            sparkle_center_y + 1,
            true
        );
    } else {
        draw_line(
            framebuffer,
            sparkle_center_x - 1,
            sparkle_center_y + 1,
            sparkle_center_x + 1,
            sparkle_center_y - 1,
            true
        );
    }
    draw_pixel(framebuffer, sparkle_center_x - 5, sparkle_center_y + 3, true);
    draw_pixel(framebuffer, sparkle_center_x - 7, sparkle_center_y + 4, true);

    draw_filled_ellipse(framebuffer, EYE_DISPLAY_WIDTH / 2, 54, 4, 5, true);
    draw_filled_ellipse(framebuffer, EYE_DISPLAY_WIDTH / 2, 54, 2, 3, false);

    if (config->invert) {
        for (size_t i = 0; i < EYE_FRAMEBUFFER_SIZE; i++) {
            framebuffer[i] ^= 0xFFU;
        }
    }

    return ESP_OK;
}

esp_err_t eye_draw_info_frame(
    uint8_t *framebuffer,
    size_t framebuffer_size,
    const char *time_text,
    const char *battery_text,
    const char *uptime_text,
    const char *temperature_text,
    bool invert
)
{
    if (framebuffer == NULL || time_text == NULL ||
        battery_text == NULL || uptime_text == NULL ||
        temperature_text == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (framebuffer_size < EYE_FRAMEBUFFER_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }

    memset(framebuffer, 0, EYE_FRAMEBUFFER_SIZE);

    int time_width = ((int)strlen(time_text) * 6 - 1) * 2;
    int battery_width = (int)strlen(battery_text) * 6 - 1;
    int uptime_width = (int)strlen(uptime_text) * 6 - 1;
    int temperature_width = (int)strlen(temperature_text) * 6 - 1;
    draw_text(
        framebuffer,
        time_text,
        (EYE_DISPLAY_WIDTH - time_width) / 2,
        0,
        2
    );
    draw_text(
        framebuffer,
        battery_text,
        (EYE_DISPLAY_WIDTH - battery_width) / 2,
        19,
        1
    );
    draw_text(
        framebuffer,
        uptime_text,
        (EYE_DISPLAY_WIDTH - uptime_width) / 2,
        31,
        1
    );
    draw_text(
        framebuffer,
        temperature_text,
        (EYE_DISPLAY_WIDTH - temperature_width) / 2,
        43,
        1
    );

    if (invert) {
        for (size_t i = 0; i < EYE_FRAMEBUFFER_SIZE; i++) {
            framebuffer[i] ^= 0xFFU;
        }
    }

    return ESP_OK;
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
    if (eye_height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }

    eye_config_t config;
    eye_config_default(&config);
    config.eye_height = (uint8_t)clamp_int(
        eye_height,
        EYE_HEIGHT_MIN,
        EYE_HEIGHT_MAX
    );

    return eye_draw_themed_frame(
        framebuffer,
        framebuffer_size,
        &config,
        pupil_offset_x,
        pupil_offset_y,
        blink
    );
}

esp_err_t eye_animation_init(eye_animation_t *animation)
{
    if (animation == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    animation->frame_index = 0;
    return ESP_OK;
}

esp_err_t eye_animation_next_with_config(
    eye_animation_t *animation,
    const eye_config_t *config,
    uint8_t *framebuffer,
    size_t framebuffer_size,
    uint32_t *delay_ms
)
{
    if (animation == NULL || config == NULL || delay_ms == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    size_t frame_count = sizeof(animation_frames) / sizeof(animation_frames[0]);
    if (animation->frame_index >= frame_count) {
        return ESP_ERR_INVALID_STATE;
    }

    const eye_animation_frame_t *frame =
        &animation_frames[animation->frame_index];
    bool blink = config->auto_blink ? frame->blink : false;

    esp_err_t result = eye_draw_themed_frame(
        framebuffer,
        framebuffer_size,
        config,
        frame->pupil_offset_x,
        frame->pupil_offset_y,
        blink
    );
    if (result != ESP_OK) {
        return result;
    }

    int speed_pct = clamp_int(
        config->speed_pct,
        EYE_SPEED_PCT_MIN,
        EYE_SPEED_PCT_MAX
    );
    uint32_t scaled_delay = (frame->delay_ms * 100U) / (uint32_t)speed_pct;
    if (config->theme == EYE_THEME_SLEEPY) {
        scaled_delay = (scaled_delay * 3U) / 2U;
    }
    if (scaled_delay < 50U) {
        scaled_delay = 50U;
    }

    *delay_ms = scaled_delay;
    animation->frame_index = (animation->frame_index + 1U) % frame_count;
    return ESP_OK;
}

esp_err_t eye_animation_next(
    eye_animation_t *animation,
    uint8_t *framebuffer,
    size_t framebuffer_size,
    uint32_t *delay_ms
)
{
    eye_config_t config;
    eye_config_default(&config);
    return eye_animation_next_with_config(
        animation,
        &config,
        framebuffer,
        framebuffer_size,
        delay_ms
    );
}
