/**
 * @file platform_switch.h
 * @brief Switch-specific layer declarations (SPEC-006/007/008/010).
 *
 * The gb_platform_* API itself lives in the runtime's platform_sdl.h, which
 * platform_switch.cpp implements — the generated main.c compiles unchanged.
 * This header only declares the extra Switch pieces:
 *
 *   - switch_fill_rom(): load + verify the player's ROM at startup
 *     (called from the generated *_init, injected by tools/patch_switch_project.py)
 *   - profile / prefs accessors used by the layer and the future menu
 *   - HD rumble pulse (SPEC-006 AC-006.4; disabled by default, no game
 *     event wired yet — see platform_switch.cpp)
 *
 * Everything libnx-specific is confined to platform_switch.cpp under
 * #ifdef __SWITCH__; on the host the same code compiles against desktop SDL2
 * with stdio fallbacks, so the SDL logic can be smoke-checked without the
 * Switch toolchain.
 */

#ifndef TETRISDX_PLATFORM_SWITCH_H
#define TETRISDX_PLATFORM_SWITCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "widescreen.h"

#ifdef __cplusplus
extern "C" {
#endif

/** File name of the player's ROM next to the NRO (SPEC-010 AC-010.5). */
#define TETRISDX_SWITCH_ROM_FILE_NAME \
    "Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc"

/**
 * Load the player's ROM into dst and verify it (SPEC-001: size, header,
 * header checksum, SHA-256, CRC32). Returns 1 on success, 0 on failure
 * (missing file, wrong size, hash mismatch). The generated *_init calls
 * exit(1) on 0, so a wrong ROM never boots.
 *
 * Switch: reads sdmc:/switch/tetrisdx/<rom file>.
 * Host:   reads $TETRISDX_ROM, or ./<rom file> as a fallback.
 */
int switch_fill_rom(uint8_t* dst, size_t size);

/** Path switch_fill_rom() reads from (for logging). */
const char* switch_rom_path(void);

/** True when the last battery load found a corrupt save (SPEC-007 AC-007.5). */
int switch_platform_save_corrupt_detected(void);

/** Current display mode (persisted per profile, SPEC-004 AC-004.4). */
SwitchDisplayMode switch_platform_get_display_mode(void);
void switch_platform_set_display_mode(SwitchDisplayMode mode);

/** Left-stick-as-D-pad, off by default (SPEC-006 AC-006.1). */
int switch_platform_get_analog_enabled(void);
void switch_platform_set_analog_enabled(int enabled);

/**
 * Short HD Rumble pulse (SPEC-006 AC-006.4). No-op when rumble is disabled
 * (the default) or no controller is attached. Game events (lock / Tetris)
 * are not wired yet: there is no semantic anchor for them in this build.
 */
void switch_platform_rumble_short(void);
void switch_platform_set_rumble_enabled(int enabled);

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_PLATFORM_SWITCH_H */
