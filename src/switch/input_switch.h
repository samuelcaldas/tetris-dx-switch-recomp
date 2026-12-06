/**
 * @file input_switch.h
 * @brief Pure, host-testable Joy-Con / Pro Controller -> Game Boy joypad
 *        mapping (SPEC-006).
 *
 * No dependency on libnx or SDL: the caller passes the set of pressed
 * controller buttons (by SDL_GameControllerButton number) and the left-stick
 * axes, and this header turns them into the two active-low joypad bytes the
 * GB runtime expects (the same bit layout platform_sdl.cpp uses):
 *
 *   dpad    (active low): Right=0x01 Left=0x02 Up=0x04 Down=0x08
 *   buttons (active low): A=0x01 B=0x02 Select=0x04 Start=0x08
 *
 * Default mapping (SPEC-006 AC-006.1), deliberately DIFFERENT from the
 * desktop default in platform_sdl.cpp:
 *
 *   desktop maps GB A -> SDL B and GB B -> SDL A (Xbox-style layout);
 *   on the Switch the physical labels match the game: GB A <- Switch A
 *   (rotate), GB B <- Switch B, Start <- +, Select <- -.
 *
 *   D-pad -> D-pad, A -> A, B -> B, Start -> +, Select -> -.
 *   Left analog stick is an optional second source for the D-pad and is
 *   OFF by default (SPEC-006 AC-006.1).
 */

#ifndef TETRISDX_INPUT_SWITCH_H
#define TETRISDX_INPUT_SWITCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Game Boy joypad bits (active low: pressed = bit cleared). */
#define TETRISDX_JOYPAD_DPAD_RIGHT  0x01u
#define TETRISDX_JOYPAD_DPAD_LEFT   0x02u
#define TETRISDX_JOYPAD_DPAD_UP     0x04u
#define TETRISDX_JOYPAD_DPAD_DOWN   0x08u
#define TETRISDX_JOYPAD_BTN_A       0x01u
#define TETRISDX_JOYPAD_BTN_B       0x02u
#define TETRISDX_JOYPAD_BTN_SELECT  0x04u
#define TETRISDX_JOYPAD_BTN_START   0x08u

/* Axis threshold, same value the desktop layer uses (16000 of 32767). */
#define TETRISDX_INPUT_AXIS_THRESHOLD 16000

/**
 * Controller button numbers. These are the SDL_GameControllerButton values
 * (SDL_gamecontroller.h ABI, stable across SDL2 releases); platform_switch.cpp
 * static-asserts them against the real SDL enum when built for Switch.
 * Kept as plain numbers here so this header stays SDL-free.
 */
typedef enum SwitchPadButton {
    SWITCH_PAD_A = 0,
    SWITCH_PAD_B = 1,
    SWITCH_PAD_X = 2,
    SWITCH_PAD_Y = 3,
    SWITCH_PAD_BACK = 4, /* - (minus) on Switch */
    SWITCH_PAD_GUIDE = 5,
    SWITCH_PAD_START = 6, /* + (plus) on Switch */
    SWITCH_PAD_LEFTSTICK = 7,
    SWITCH_PAD_RIGHTSTICK = 8,
    SWITCH_PAD_LEFTSHOULDER = 9,
    SWITCH_PAD_RIGHTSHOULDER = 10,
    SWITCH_PAD_DPAD_UP = 11,
    SWITCH_PAD_DPAD_DOWN = 12,
    SWITCH_PAD_DPAD_LEFT = 13,
    SWITCH_PAD_DPAD_RIGHT = 14,
    SWITCH_PAD_MAX = 15,
} SwitchPadButton;

/** One binding: a controller button drives one GB joypad bit. */
typedef struct SwitchInputBinding {
    uint8_t pad_button; /* SwitchPadButton */
    uint8_t gb_mask;    /* TETRISDX_JOYPAD_* bit */
    int is_dpad;        /* 1 = dpad byte, 0 = buttons byte */
} SwitchInputBinding;

/** Default bindings (SPEC-006 AC-006.1). Count is 8. */
static inline size_t switch_input_default_bindings(
    const SwitchInputBinding** out_bindings) {
    static const SwitchInputBinding bindings[8] = {
        {SWITCH_PAD_DPAD_UP, TETRISDX_JOYPAD_DPAD_UP, 1},
        {SWITCH_PAD_DPAD_DOWN, TETRISDX_JOYPAD_DPAD_DOWN, 1},
        {SWITCH_PAD_DPAD_LEFT, TETRISDX_JOYPAD_DPAD_LEFT, 1},
        {SWITCH_PAD_DPAD_RIGHT, TETRISDX_JOYPAD_DPAD_RIGHT, 1},
        {SWITCH_PAD_A, TETRISDX_JOYPAD_BTN_A, 0},
        {SWITCH_PAD_B, TETRISDX_JOYPAD_BTN_B, 0},
        {SWITCH_PAD_BACK, TETRISDX_JOYPAD_BTN_SELECT, 0},
        {SWITCH_PAD_START, TETRISDX_JOYPAD_BTN_START, 0},
    };
    if (out_bindings) *out_bindings = bindings;
    return 8;
}

/**
 * Build the active-low joypad bytes from the pressed controller buttons.
 *
 * @param pressed_buttons  array of SwitchPadButton values currently held
 *                         (NULL/0 when nothing is pressed)
 * @param pressed_count    number of entries in pressed_buttons
 * @param analog_enabled   when true, the left stick also drives the D-pad
 * @param axis_x, axis_y   left-stick axes in SDL range (-32768..32767)
 * @param out_dpad, out_buttons  active-low bytes (0xFF = nothing pressed)
 *
 * Unknown button numbers are ignored. The analog stick never drives A/B/
 * Start/Select, only the four directions, and only when analog_enabled.
 */
static inline void switch_input_to_joypad(const uint8_t* pressed_buttons,
                                          size_t pressed_count,
                                          int analog_enabled,
                                          int16_t axis_x, int16_t axis_y,
                                          uint8_t* out_dpad,
                                          uint8_t* out_buttons) {
    uint8_t dpad = 0xFF;
    uint8_t buttons = 0xFF;
    const SwitchInputBinding* bindings = NULL;
    const size_t count = switch_input_default_bindings(&bindings);
    for (size_t i = 0; i < pressed_count; ++i) {
        const uint8_t pressed = pressed_buttons[i];
        for (size_t b = 0; b < count; ++b) {
            if (bindings[b].pad_button != pressed) continue;
            if (bindings[b].is_dpad) {
                dpad = (uint8_t)(dpad & ~bindings[b].gb_mask);
            } else {
                buttons = (uint8_t)(buttons & ~bindings[b].gb_mask);
            }
        }
    }
    if (analog_enabled) {
        if (axis_x <= -TETRISDX_INPUT_AXIS_THRESHOLD) {
            dpad = (uint8_t)(dpad & ~TETRISDX_JOYPAD_DPAD_LEFT);
        } else if (axis_x >= TETRISDX_INPUT_AXIS_THRESHOLD) {
            dpad = (uint8_t)(dpad & ~TETRISDX_JOYPAD_DPAD_RIGHT);
        }
        if (axis_y <= -TETRISDX_INPUT_AXIS_THRESHOLD) {
            dpad = (uint8_t)(dpad & ~TETRISDX_JOYPAD_DPAD_UP);
        } else if (axis_y >= TETRISDX_INPUT_AXIS_THRESHOLD) {
            dpad = (uint8_t)(dpad & ~TETRISDX_JOYPAD_DPAD_DOWN);
        }
    }
    if (out_dpad) *out_dpad = dpad;
    if (out_buttons) *out_buttons = buttons;
}

/** Combined joypad byte as gb_platform_get_joypad() returns it. */
static inline uint8_t switch_input_combined_joypad(uint8_t dpad,
                                                   uint8_t buttons) {
    return (uint8_t)(dpad & buttons);
}

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_INPUT_SWITCH_H */
