/**
 * @file save.h
 * @brief Per-profile 8 KiB SRAM save handling (SPEC-007).
 *
 * Layout on the SD card (SPEC-010 AC-010.5):
 *   sdmc:/switch/tetrisdx/profiles/<uid-hex-32>/tetrisdx.sav   (8 KiB, SRAM layout)
 *   sdmc:/switch/tetrisdx/profiles/<uid-hex-32>/prefs.ini     (display/input prefs)
 *   sdmc:/switch/tetrisdx/profiles/<uid-hex-32>/tetrisdx.sav.corrupt (backup)
 *
 * The save file is always exactly 8 KiB with the same byte layout as the
 * cartridge SRAM, so a .sav written here is accepted by SameBoy/an emulator
 * and vice versa (SPEC-007 AC-007.2/AC-007.6). Writes are atomic
 * (temp file + fsync + rename) and never truncate the valid save
 * (AC-007.3). A file with the wrong size is never loaded and never
 * overwritten: it is backed up to *.corrupt and the game starts with
 * default SRAM (AC-007.5).
 *
 * This file is plain C99 + POSIX stdio, no libnx/SDL, so the host can
 * compile and test it. The libnx account UID is passed in as two uint64_t;
 * formatting it to hex is pure.
 */

#ifndef TETRISDX_SAVE_SWITCH_H
#define TETRISDX_SAVE_SWITCH_H

#include <stddef.h>
#include <stdint.h>

#include "widescreen.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TETRISDX_SAVE_SRAM_SIZE 8192u
#define TETRISDX_SAVE_FILE_NAME "tetrisdx.sav"
#define TETRISDX_SAVE_CORRUPT_SUFFIX ".corrupt"
#define TETRISDX_SAVE_PREFS_FILE_NAME "prefs.ini"

/* Base directory on the Switch (SPEC-010 AC-010.5). Host smoke tests pass
 * their own base directory instead. */
#define TETRISDX_SAVE_BASE_DIR_SWITCH "sdmc:/switch/tetrisdx"

/** Load results for switch_save_load_exact(). */
typedef enum TetrisdxSaveLoadResult {
    TETRISDX_SAVE_LOAD_OK = 0,
    TETRISDX_SAVE_LOAD_NOT_FOUND = 1, /* no save yet: start with blank SRAM */
    TETRISDX_SAVE_LOAD_IO_ERROR = -1,
    TETRISDX_SAVE_LOAD_WRONG_SIZE = -2, /* corrupt: back up, do not overwrite */
} TetrisdxSaveLoadResult;

/** Per-profile preferences (SPEC-004 AC-004.4, SPEC-006 AC-006.2). */
typedef struct SwitchProfilePrefs {
    SwitchDisplayMode display_mode; /* default WIDESCREEN */
    int analog_enabled;            /* default 0 (off, SPEC-006 AC-006.1) */
} SwitchProfilePrefs;

void switch_profile_prefs_defaults(SwitchProfilePrefs* prefs);

/**
 * Format a libnx AccountUid (two uint64_t) as 32 lowercase hex chars.
 * out must hold at least 33 bytes (32 chars + NUL).
 */
void switch_save_uid_hex(uint64_t uid_lo, uint64_t uid_hi, char out[33]);

/** "<base>/profiles/<uid_hex>" — out must hold the result; 0 on success. */
int switch_save_profile_dir(const char* base_dir, const char* uid_hex,
                            char* out, size_t out_size);

/** "<base>/profiles/<uid_hex>/tetrisdx.sav" — 0 on success. */
int switch_save_path(const char* base_dir, const char* uid_hex,
                     char* out, size_t out_size);

/** "<base>/profiles/<uid_hex>/prefs.ini" — 0 on success. */
int switch_save_prefs_path(const char* base_dir, const char* uid_hex,
                           char* out, size_t out_size);

/** mkdir -p for a directory path (creates parents). 0 on success. */
int switch_save_mkdir_p(const char* path);

/**
 * Atomic write: write to "<path>.tmp", fsync, close, rename over path.
 * On any failure the previous file is left untouched and the temp file is
 * removed. Returns 0 on success, -1 on error (errno is preserved).
 */
int switch_save_write_atomic(const char* path, const void* data, size_t size);

/**
 * Load exactly `size` bytes. Returns TETRISDX_SAVE_LOAD_OK,
 * TETRISDX_SAVE_LOAD_NOT_FOUND (no file yet), TETRISDX_SAVE_LOAD_WRONG_SIZE
 * (file exists but is not exactly `size` bytes — caller should back it up
 * and start blank), or TETRISDX_SAVE_LOAD_IO_ERROR.
 */
int switch_save_load_exact(const char* path, void* data, size_t size);

/**
 * Copy a corrupt save to "<path>.corrupt" (overwrites any older backup).
 * Best effort: returns 0 on success, -1 on error. Never touches the
 * original file.
 */
int switch_save_backup_corrupt(const char* path);

/** Load prefs (key=value text). Missing file -> defaults, returns 1. */
int switch_profile_prefs_load(const char* path, SwitchProfilePrefs* prefs);

/** Save prefs atomically. Returns 0 on success, -1 on error. */
int switch_profile_prefs_save(const char* path,
                              const SwitchProfilePrefs* prefs);

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_SAVE_SWITCH_H */
