/**
 * @file save.c
 * @brief Per-profile save implementation (SPEC-007). Plain C99 + POSIX.
 */

/* fileno()/fsync() need POSIX feature macros under strict -std=c99. */
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE 1

#include "save.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

void switch_profile_prefs_defaults(SwitchProfilePrefs* prefs) {
    if (!prefs) return;
    prefs->display_mode = SWITCH_DISPLAY_WIDESCREEN;
    prefs->analog_enabled = 0;
}

void switch_save_uid_hex(uint64_t uid_lo, uint64_t uid_hi, char out[33]) {
    static const char hex[] = "0123456789abcdef";
    int pos = 0;
    /* uid_lo first, then uid_hi: stable, human-comparable ordering. */
    const uint64_t parts[2] = {uid_lo, uid_hi};
    for (int p = 0; p < 2; ++p) {
        for (int shift = 60; shift >= 0; shift -= 4) {
            out[pos++] = hex[(parts[p] >> shift) & 0xFu];
        }
    }
    out[pos] = '\0';
}

static int join_path(const char* a, const char* b, char* out, size_t out_size) {
    if (!a || !b || !out || out_size == 0) return -1;
    const size_t a_len = strlen(a);
    const size_t b_len = strlen(b);
    const int need_slash = (a_len > 0 && a[a_len - 1] != '/') ? 1 : 0;
    if (a_len + (size_t)need_slash + b_len + 1 > out_size) return -1;
    memcpy(out, a, a_len);
    size_t pos = a_len;
    if (need_slash) out[pos++] = '/';
    memcpy(out + pos, b, b_len);
    out[pos + b_len] = '\0';
    return 0;
}

int switch_save_profile_dir(const char* base_dir, const char* uid_hex,
                            char* out, size_t out_size) {
    char profiles[1024];
    if (!base_dir || !uid_hex || !out) return -1;
    if (join_path(base_dir, "profiles", profiles, sizeof(profiles)) != 0) {
        return -1;
    }
    return join_path(profiles, uid_hex, out, out_size);
}

int switch_save_path(const char* base_dir, const char* uid_hex,
                     char* out, size_t out_size) {
    char dir[1024];
    if (switch_save_profile_dir(base_dir, uid_hex, dir, sizeof(dir)) != 0) {
        return -1;
    }
    return join_path(dir, TETRISDX_SAVE_FILE_NAME, out, out_size);
}

int switch_save_prefs_path(const char* base_dir, const char* uid_hex,
                           char* out, size_t out_size) {
    char dir[1024];
    if (switch_save_profile_dir(base_dir, uid_hex, dir, sizeof(dir)) != 0) {
        return -1;
    }
    return join_path(dir, TETRISDX_SAVE_PREFS_FILE_NAME, out, out_size);
}

int switch_save_mkdir_p(const char* path) {
    char tmp[1024];
    size_t len;
    if (!path || !path[0]) return -1;
    if (strlen(path) >= sizeof(tmp)) return -1;
    strcpy(tmp, path);
    len = strlen(tmp);
    /* Strip a trailing slash (except a bare "sdmc:/"-style root). */
    if (len > 1 && tmp[len - 1] == '/') tmp[--len] = '\0';
    for (char* p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
            *p = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return -1;
    return 0;
}

int switch_save_write_atomic(const char* path, const void* data, size_t size) {
    char tmp_path[1100];
    FILE* file = NULL;
    int saved_errno = 0;
    if (!path || !path[0] || (!data && size != 0)) return -1;
    if (strlen(path) + 5 >= sizeof(tmp_path)) return -1;
    strcpy(tmp_path, path);
    strcat(tmp_path, ".tmp");

    file = fopen(tmp_path, "wb");
    if (!file) return -1;
    if (size > 0 && fwrite(data, 1, size, file) != size) {
        saved_errno = errno ? errno : EIO;
        fclose(file);
        remove(tmp_path);
        errno = saved_errno;
        return -1;
    }
    if (fflush(file) != 0) {
        saved_errno = errno ? errno : EIO;
        fclose(file);
        remove(tmp_path);
        errno = saved_errno;
        return -1;
    }
    /* fsync before rename: a power loss after rename must not lose the data.
     * NOTE: verify on hardware that newlib fsync() works on sdmc (SPEC-007
     * AC-007.3); if it ever fails there, saves fail closed and the old file
     * is kept — that is the safe direction. */
    if (fsync(fileno(file)) != 0) {
        saved_errno = errno ? errno : EIO;
        fclose(file);
        remove(tmp_path);
        errno = saved_errno;
        return -1;
    }
    if (fclose(file) != 0) {
        saved_errno = errno ? errno : EIO;
        remove(tmp_path);
        errno = saved_errno;
        return -1;
    }
    if (rename(tmp_path, path) != 0) {
        saved_errno = errno ? errno : EIO;
        remove(tmp_path);
        errno = saved_errno;
        return -1;
    }
    return 0;
}

int switch_save_load_exact(const char* path, void* data, size_t size) {
    FILE* file = NULL;
    size_t read_bytes = 0;
    if (!path || !data) return TETRISDX_SAVE_LOAD_IO_ERROR;
    file = fopen(path, "rb");
    if (!file) {
        return errno == ENOENT ? TETRISDX_SAVE_LOAD_NOT_FOUND
                               : TETRISDX_SAVE_LOAD_IO_ERROR;
    }
    read_bytes = fread(data, 1, size, file);
    /* Exact size: nothing more, nothing less (desktop layer rule). */
    if (read_bytes != size || fgetc(file) != EOF) {
        fclose(file);
        return TETRISDX_SAVE_LOAD_WRONG_SIZE;
    }
    if (fclose(file) != 0) return TETRISDX_SAVE_LOAD_IO_ERROR;
    return TETRISDX_SAVE_LOAD_OK;
}

int switch_save_backup_corrupt(const char* path) {
    char backup_path[1100];
    FILE* src = NULL;
    FILE* dst = NULL;
    uint8_t buf[4096];
    size_t n;
    int rc = -1;
    if (!path || strlen(path) + strlen(TETRISDX_SAVE_CORRUPT_SUFFIX) + 1 >
                    sizeof(backup_path)) {
        return -1;
    }
    strcpy(backup_path, path);
    strcat(backup_path, TETRISDX_SAVE_CORRUPT_SUFFIX);
    src = fopen(path, "rb");
    if (!src) return -1;
    dst = fopen(backup_path, "wb");
    if (!dst) {
        fclose(src);
        return -1;
    }
    rc = 0;
    while ((n = fread(buf, 1, sizeof(buf), src)) > 0) {
        if (fwrite(buf, 1, n, dst) != n) {
            rc = -1;
            break;
        }
    }
    if (ferror(src)) rc = -1;
    if (fclose(dst) != 0) rc = -1;
    fclose(src);
    if (rc != 0) remove(backup_path);
    return rc;
}

/* --- profile prefs (tiny key=value file, unknown keys ignored) --- */

static void prefs_parse_line(char* line, SwitchProfilePrefs* prefs) {
    char* eq = strchr(line, '=');
    if (!eq) return;
    *eq = '\0';
    const char* key = line;
    const char* value = eq + 1;
    /* Trim trailing whitespace/newline from the value. */
    size_t vlen = strlen(value);
    while (vlen > 0 &&
           (value[vlen - 1] == '\n' || value[vlen - 1] == '\r' ||
            value[vlen - 1] == ' ' || value[vlen - 1] == '\t')) {
        vlen--;
    }
    if (strcmp(key, "display.mode") == 0) {
        char mode[32];
        if (vlen >= sizeof(mode)) return;
        memcpy(mode, value, vlen);
        mode[vlen] = '\0';
        prefs->display_mode = switch_widescreen_mode_parse(mode);
    } else if (strcmp(key, "input.analog") == 0) {
        prefs->analog_enabled = (vlen == 1 && value[0] == '1') ? 1 : 0;
    }
}

int switch_profile_prefs_load(const char* path, SwitchProfilePrefs* prefs) {
    FILE* file = NULL;
    char line[256];
    if (!path || !prefs) return -1;
    switch_profile_prefs_defaults(prefs);
    file = fopen(path, "r");
    if (!file) {
        return errno == ENOENT ? 1 : -1;
    }
    while (fgets(line, sizeof(line), file)) {
        /* Skip comments and blank lines. */
        char* text = line;
        while (*text == ' ' || *text == '\t') ++text;
        if (*text == '\0' || *text == '\n' || *text == '#') continue;
        prefs_parse_line(text, prefs);
    }
    if (ferror(file)) {
        fclose(file);
        return -1;
    }
    fclose(file);
    return 0;
}

int switch_profile_prefs_save(const char* path,
                              const SwitchProfilePrefs* prefs) {
    char text[128];
    int len;
    if (!path || !prefs) return -1;
    len = snprintf(text, sizeof(text), "display.mode=%s\ninput.analog=%d\n",
                   switch_widescreen_mode_name(prefs->display_mode),
                   prefs->analog_enabled ? 1 : 0);
    if (len < 0 || (size_t)len >= sizeof(text)) return -1;
    return switch_save_write_atomic(path, text, (size_t)len);
}
