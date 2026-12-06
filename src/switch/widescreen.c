/**
 * @file widescreen.c
 * @brief Widescreen layout computation (SPEC-004). Pure C, no SDL/libnx.
 *
 * Rule: the game area is ALWAYS 160*scale x 144*scale with an integer scale,
 * so Tetris blocks stay square and nothing is stretched. The scale is the
 * largest integer that fits the screen, except ORIGINAL which caps at 4x so
 * the 4:3-with-borders look survives on 720p (5x would fill the height and
 * be indistinguishable from FULLSCREEN).
 */

#include "widescreen.h"

SwitchWidescreenLayout switch_widescreen_layout(int screen_w, int screen_h,
                                                SwitchDisplayMode mode) {
    SwitchWidescreenLayout layout;
    int scale;

    if (screen_w < 1) screen_w = TETRISDX_GB_SCREEN_WIDTH;
    if (screen_h < 1) screen_h = TETRISDX_GB_SCREEN_HEIGHT;
    if (mode < 0 || mode >= SWITCH_DISPLAY_MODE_COUNT) {
        mode = SWITCH_DISPLAY_WIDESCREEN;
    }

    scale = screen_w / TETRISDX_GB_SCREEN_WIDTH;
    {
        const int scale_y = screen_h / TETRISDX_GB_SCREEN_HEIGHT;
        if (scale_y < scale) scale = scale_y;
    }
    if (mode == SWITCH_DISPLAY_ORIGINAL && scale > 4) scale = 4;
    if (scale < 1) scale = 1;

    layout.scale = scale;
    layout.w = TETRISDX_GB_SCREEN_WIDTH * scale;
    layout.h = TETRISDX_GB_SCREEN_HEIGHT * scale;
    if (layout.w > screen_w) layout.w = screen_w;
    if (layout.h > screen_h) layout.h = screen_h;
    layout.x = (screen_w - layout.w) / 2;
    layout.y = (screen_h - layout.h) / 2;
    if (layout.x < 0) layout.x = 0;
    if (layout.y < 0) layout.y = 0;
    layout.bar_left_w = layout.x;
    layout.bar_right_w = screen_w - (layout.x + layout.w);
    if (layout.bar_right_w < 0) layout.bar_right_w = 0;
    layout.bar_top_h = layout.y;
    layout.bar_bottom_h = screen_h - (layout.y + layout.h);
    if (layout.bar_bottom_h < 0) layout.bar_bottom_h = 0;
    layout.has_side_art = (mode == SWITCH_DISPLAY_WIDESCREEN) ? 1 : 0;
    return layout;
}
