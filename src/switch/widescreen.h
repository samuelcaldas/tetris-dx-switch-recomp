/**
 * @file widescreen.h
 * @brief Pure, host-testable widescreen presentation geometry (SPEC-004).
 *
 * The game always renders at its native 160x144. Widescreen is presentation
 * only: the game area is centered at an INTEGER scale with nearest-neighbor
 * sampling, and the remaining screen is side bars. No pixel of the game is
 * ever stretched to 16:9 (SPEC-004 AC-004.3).
 *
 * Switch screen is 1280x720:
 *   ORIGINAL    scale 4 -> 640x576 centered (x=320, y=72), black bars all round
 *   WIDESCREEN  scale 5 -> 800x720 centered (x=240, y=0), side art bars
 *   FULLSCREEN  scale 5 -> 800x720 centered (x=240, y=0), black side bars
 * Scale 5 is the largest integer scale that fits 720p (1280/160=8, 720/144=5).
 */

#ifndef TETRISDX_WIDESCREEN_H
#define TETRISDX_WIDESCREEN_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TETRISDX_GB_SCREEN_WIDTH 160
#define TETRISDX_GB_SCREEN_HEIGHT 144

/* Switch native resolutions.
 * Handheld (portátil): 1280x720. Docked (HDMI): 1920x1080.
 * The game logic is always 160x144; only the presentation layer changes.
 * The resolution is NOT fixed at boot: the console can switch between
 * handheld and docked while the game is running (SPEC-004 AC-004.6/7/8,
 * SPEC-008 AC-008.6). Layout is a pure function of (screen, display mode),
 * so recomputing it cannot touch game state. */
#define TETRISDX_SWITCH_HANDHELD_WIDTH 1280
#define TETRISDX_SWITCH_HANDHELD_HEIGHT 720
#define TETRISDX_SWITCH_DOCKED_WIDTH 1920
#define TETRISDX_SWITCH_DOCKED_HEIGHT 1080

typedef enum SwitchOperationMode {
    SWITCH_OP_HANDHELD = 0, /* 1280x720 */
    SWITCH_OP_DOCKED = 1,   /* 1920x1080 */
} SwitchOperationMode;

/** Resolution for an operation mode. Pure: no globals, no side effects. */
static inline void switch_operation_mode_resolution(SwitchOperationMode mode,
                                                   int* out_w, int* out_h) {
    if (mode == SWITCH_OP_DOCKED) {
        if (out_w) *out_w = TETRISDX_SWITCH_DOCKED_WIDTH;
        if (out_h) *out_h = TETRISDX_SWITCH_DOCKED_HEIGHT;
    } else {
        if (out_w) *out_w = TETRISDX_SWITCH_HANDHELD_WIDTH;
        if (out_h) *out_h = TETRISDX_SWITCH_HANDHELD_HEIGHT;
    }
}

/** Scale table (integer scales, game never stretched):
 *   handheld 1280x720 : ORIGINAL 4x (640x576), WIDESCREEN/FULLSCREEN 5x (800x720)
 *   docked   1920x1080: ORIGINAL 4x (640x576), WIDESCREEN/FULLSCREEN 7x (1120x1008)
 * 5x/6x also fit 1080p, but the layer always uses the largest integer scale
 * that fits; ORIGINAL is capped at 4x by design (retro 4:3-with-borders look).
 */

typedef enum SwitchDisplayMode {
    SWITCH_DISPLAY_ORIGINAL = 0,   /* 4x, centered, black bars (SPEC-004.4) */
    SWITCH_DISPLAY_WIDESCREEN = 1, /* max integer scale + side art */
    SWITCH_DISPLAY_FULLSCREEN = 2, /* max integer scale + black bars */
    SWITCH_DISPLAY_MODE_COUNT = 3,
} SwitchDisplayMode;

typedef struct SwitchWidescreenLayout {
    int x;           /* left edge of the game area on screen */
    int y;           /* top edge of the game area on screen */
    int w;           /* game area width  (== 160 * scale, never stretched) */
    int h;           /* game area height (== 144 * scale, never stretched) */
    int scale;       /* integer scale factor applied */
    int bar_left_w;  /* left side-bar width (0 when the game fills the width) */
    int bar_right_w; /* right side-bar width */
    int bar_top_h;   /* top bar height */
    int bar_bottom_h; /* bottom bar height */
    int has_side_art; /* 1 when the side bars carry art (WIDESCREEN mode) */
} SwitchWidescreenLayout;

static inline const char* switch_widescreen_mode_name(SwitchDisplayMode mode) {
    switch (mode) {
        case SWITCH_DISPLAY_ORIGINAL: return "original";
        case SWITCH_DISPLAY_WIDESCREEN: return "widescreen";
        case SWITCH_DISPLAY_FULLSCREEN: return "fullscreen";
        default: return "unknown";
    }
}

/** Parse a mode name from prefs; unknown names fall back to WIDESCREEN. */
static inline SwitchDisplayMode switch_widescreen_mode_parse(const char* name) {
    if (!name) return SWITCH_DISPLAY_WIDESCREEN;
    if (name[0] == 'o') return SWITCH_DISPLAY_ORIGINAL; /* "original" */
    if (name[0] == 'f') return SWITCH_DISPLAY_FULLSCREEN; /* "fullscreen" */
    return SWITCH_DISPLAY_WIDESCREEN; /* "widescreen" and anything else */
}

/** Compute the game-area rectangle for a screen size and mode.
 * Implemented in widescreen.c. */
SwitchWidescreenLayout switch_widescreen_layout(int screen_w, int screen_h,
                                                SwitchDisplayMode mode);

/** Layout for an operation mode + display mode (dynamic resolution path).
 * Pure wrapper: resolution comes from switch_operation_mode_resolution(). */
static inline SwitchWidescreenLayout switch_widescreen_layout_for_mode(
    SwitchOperationMode op_mode, SwitchDisplayMode display_mode) {
    int w = 0, h = 0;
    switch_operation_mode_resolution(op_mode, &w, &h);
    return switch_widescreen_layout(w, h, display_mode);
}

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_WIDESCREEN_H */
