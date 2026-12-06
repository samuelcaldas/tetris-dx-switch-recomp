/**
 * @file platform_switch.cpp
 * @brief Nintendo Switch platform layer for the GB Recompiled runtime.
 *
 * This file REPLACES runtime/src/platform_sdl.cpp (desktop) in the Switch
 * build. It implements the exact same gb_platform_* API from
 * runtime/include/platform_sdl.h, so the generated main.c and gbrt.c compile
 * unchanged. What changed vs. desktop, and what was kept:
 *
 * KEPT from platform_sdl.cpp (same behavior, trimmed of desktop-only parts):
 *   - g_joypad_buttons / g_joypad_dpad globals (active low), read by gbrt.c
 *     for the FF00 JOYPAD register; gb_platform_get_joypad() = buttons & dpad.
 *   - Audio ring buffer: 16384 stereo int16 frames, 32-frame publish batch,
 *     SDL audio callback, 44.1 kHz S16 stereo, 2048-sample device buffer.
 *     Producer is on_audio_sample() (GBPlatformCallbacks); consumer is the
 *     SDL audio thread. Volume fixed at 100% (no menu on Switch).
 *   - Video: streaming texture 160x144 SDL_PIXELFORMAT_ARGB8888, nearest
 *     neighbor, integer scale only. Same texture format as desktop.
 *   - Frame pacing: wall-clock pacing at 70224 cycles / 4.194304 MHz
 *     (~59.73 FPS), sleep-in-chunks + spin tail, reset if >3 frames behind.
 *   - Persistence: exact-size battery load, atomic temp+fsync+rename save
 *     (write_persistence_transaction equivalent lives in save.c).
 *   - Save-on-destroy: gb_context_destroy() flushes the battery RAM through
 *     the registered callback; gb_platform_shutdown() flushes explicitly too.
 *
 * DROPPED (desktop-only, no Switch equivalent in this build):
 *   - Dear ImGui menu, settings/preferences UI, savestates (10 slots),
 *     input binding editor, input scripts/recording, screenshot dumping,
 *     port-module UI, benchmark/headless modes, multi-window handling,
 *     audio device enumeration UI. Stubs below return honest no-ops.
 *   - Keyboard input. The Switch has no keyboard in play.
 *
 * SWITCH-SPECIFIC (SPEC-004/006/007/008/010):
 *   - Video: fixed 1280x720 fullscreen; game centered per widescreen.h —
 *     integer scale, nearest neighbor, side bars (art in WIDESCREEN mode,
 *     black otherwise). Never stretched to 16:9. The presentation size is
 *     DYNAMIC: handheld 1280x720, docked 1920x1080, and a dock/undock while
 *     running recomputes the viewport via applet OnOperationMode and SDL
 *     resize events without touching game state (SPEC-004 AC-004.6/7/8,
 *     SPEC-008 AC-008.6). The 160x144 framebuffer is never recreated.
 *   - Input: SDL_GameController (Joy-Con / Pro Controller via hid) polled
 *     once per frame; mapping in input_switch.h (A->A, B->B, +->Start,
 *     -->Select, D-pad->D-pad; analog off by default).
 *   - Save: one 8 KiB tetrisdx.sav per libnx account profile under
 *     sdmc:/switch/tetrisdx/profiles/<uid-hex>/ (save.c). Profile chosen at
 *     startup via accountGetPreselectedUser() or pselShowUserSelector().
 *   - ROM: never embedded. switch_fill_rom() reads the player's ROM from
 *     sdmc:/switch/tetrisdx/ and verifies SHA-256 + CRC32 (rom_verify.h).
 *   - Lifecycle: appletHook (OnFocusState/OnResume/OnExitRequest) +
 *     appletMainLoop() in poll_events; focus loss flushes the save and
 *     suspends the clock; resume resets the pacing clock. Runs as a normal
 *     application; Title Takeover (hold R on a title) is a launch method,
 *     not a code property — see README.md.
 *
 * All libnx calls are under #ifdef __SWITCH__. Without it (host smoke
 * build against desktop SDL2) the same file compiles with stdio fallbacks:
 * profile base "./tetrisdx-profiles", ROM from $TETRISDX_ROM. That keeps
 * the SDL logic checkable without the devkitPro toolchain.
 */

#include "platform_sdl.h"

#include "gbrt.h"
#include "ppu.h"
#include "audio_stats.h"
#include "gbrt_debug.h"

#include <SDL.h>

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>

#ifdef __SWITCH__
#include <switch.h>
#include <switch/applets/psel.h>
#endif

#include "border.h"
#include "border_sample.h"
#include "input_switch.h"
#include "lifecycle.h"
#include "platform_switch.h"
#include "presentation.h"
#include "rom_verify.h"
#include "save.h"
#include "widescreen.h"

/* ------------------------------------------------------------------ */
/* Joypad state (active low). Read directly by gbrt.c (FF00).          */
/* ------------------------------------------------------------------ */

uint8_t g_joypad_buttons = 0xFF; /* Active low: Start, Select, B, A */
uint8_t g_joypad_dpad = 0xFF;    /* Active low: Down, Up, Left, Right */

/* ------------------------------------------------------------------ */
/* Audio: ring buffer (desktop design, trimmed).                        */
/* ------------------------------------------------------------------ */

#define SWITCH_AUDIO_SAMPLE_RATE 44100
#define SWITCH_AUDIO_RING_SIZE 16384   /* ~370 ms of stereo frames */
#define SWITCH_AUDIO_WRITE_BATCH_FRAMES 32
#define SWITCH_AUDIO_DEVICE_SAMPLES 2048
#define SWITCH_AUDIO_LATENCY_MS 40     /* TetroidDX value, vs 80 desktop */

static SDL_AudioDeviceID g_audio_device = 0;
static int16_t g_audio_ring[SWITCH_AUDIO_RING_SIZE * 2];
static std::atomic<uint32_t> g_audio_write_pos{0};
static std::atomic<uint32_t> g_audio_read_pos{0};
static uint32_t g_audio_producer_write_pos = 0;
static uint32_t g_audio_pending_write_frames = 0;
static std::atomic<uint32_t> g_audio_underruns{0};
static bool g_audio_started = false;
static uint32_t g_audio_start_threshold = 0;
static uint32_t g_audio_low_watermark = 0;

static uint32_t switch_audio_ring_fill_samples(void) {
    const uint32_t write_pos = g_audio_write_pos.load(std::memory_order_acquire);
    const uint32_t read_pos = g_audio_read_pos.load(std::memory_order_relaxed);
    return (write_pos >= read_pos)
               ? (write_pos - read_pos)
               : (SWITCH_AUDIO_RING_SIZE - read_pos + write_pos);
}

static void switch_audio_callback(void* userdata, Uint8* stream, int len) {
    (void)userdata;
    int16_t* out = (int16_t*)stream;
    const uint32_t samples_needed = (uint32_t)(len / 4);
    const uint32_t write_pos = g_audio_write_pos.load(std::memory_order_acquire);
    uint32_t read_pos = g_audio_read_pos.load(std::memory_order_relaxed);
    const uint32_t available = (write_pos >= read_pos)
        ? (write_pos - read_pos)
        : (SWITCH_AUDIO_RING_SIZE - read_pos + write_pos);
    const uint32_t samples_to_copy =
        available < samples_needed ? available : samples_needed;
    uint32_t copied = 0;

    while (copied < samples_to_copy) {
        uint32_t contiguous = SWITCH_AUDIO_RING_SIZE - read_pos;
        const uint32_t remaining = samples_to_copy - copied;
        if (contiguous > remaining) contiguous = remaining;
        memcpy(out + copied * 2, g_audio_ring + read_pos * 2,
               (size_t)contiguous * 2u * sizeof(int16_t));
        copied += contiguous;
        read_pos = (read_pos + contiguous) % SWITCH_AUDIO_RING_SIZE;
    }
    if (samples_needed > copied) {
        const uint32_t underruns = samples_needed - copied;
        memset(out + copied * 2, 0,
               (size_t)underruns * 2u * sizeof(int16_t));
        g_audio_underruns.fetch_add(underruns, std::memory_order_relaxed);
    }
    g_audio_read_pos.store(read_pos, std::memory_order_release);
}

static void switch_audio_publish_batch(void) {
    if (g_audio_pending_write_frames == 0) return;
    g_audio_write_pos.store(g_audio_producer_write_pos,
                            std::memory_order_release);
    audio_stats_samples_queued(g_audio_pending_write_frames);
    g_audio_pending_write_frames = 0;
    if (!g_audio_started &&
        switch_audio_ring_fill_samples() >= g_audio_start_threshold) {
        g_audio_started = true;
        if (g_audio_device != 0) {
            SDL_PauseAudioDevice(g_audio_device, 0);
        }
    }
}

static bool switch_audio_enqueue(int16_t left, int16_t right) {
    const uint32_t next_write =
        (g_audio_producer_write_pos + 1) % SWITCH_AUDIO_RING_SIZE;
    if (next_write == g_audio_read_pos.load(std::memory_order_acquire)) {
        switch_audio_publish_batch();
        audio_stats_samples_dropped(1);
        return false;
    }
    g_audio_ring[g_audio_producer_write_pos * 2] = left;
    g_audio_ring[g_audio_producer_write_pos * 2 + 1] = right;
    g_audio_producer_write_pos = next_write;
    g_audio_pending_write_frames++;
    if (g_audio_pending_write_frames >= SWITCH_AUDIO_WRITE_BATCH_FRAMES) {
        switch_audio_publish_batch();
    }
    return true;
}

static void switch_on_audio_sample(GBContext* ctx, int16_t left,
                                   int16_t right) {
    (void)ctx;
    if (g_audio_device == 0) return;
    (void)switch_audio_enqueue(left, right);
}

static bool switch_audio_open(void) {
    SDL_AudioSpec want;
    SDL_AudioSpec have;
    SDL_memset(&want, 0, sizeof(want));
    want.freq = SWITCH_AUDIO_SAMPLE_RATE;
    want.format = AUDIO_S16LSB;
    want.channels = 2;
    want.samples = SWITCH_AUDIO_DEVICE_SAMPLES;
    want.callback = switch_audio_callback;
    g_audio_device = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g_audio_device == 0) {
        fprintf(stderr, "[SWITCH] SDL_OpenAudioDevice failed: %s\n",
                SDL_GetError());
        return false;
    }
    /* Start paused; unpause once the ring holds the latency target. */
    SDL_PauseAudioDevice(g_audio_device, 1);
    return true;
}

/* ------------------------------------------------------------------ */
/* Video: fixed 1280x720, integer scale, side bars (SPEC-004).         */
/* ------------------------------------------------------------------ */

static SDL_Window* g_window = NULL;
static SDL_Renderer* g_renderer = NULL;
static SDL_Texture* g_texture = NULL;
/* Current presentation size. NOT fixed at boot: the console can switch
 * between handheld (1280x720) and docked (1920x1080) while the game runs
 * (SPEC-004 AC-004.8, SPEC-008 AC-008.6). The game framebuffer stays
 * 160x144; only this viewport is recomputed. */
static int g_screen_w = TETRISDX_SWITCH_HANDHELD_WIDTH;
static int g_screen_h = TETRISDX_SWITCH_HANDHELD_HEIGHT;
static SwitchOperationMode g_operation_mode = SWITCH_OP_HANDHELD;
static SDL_Rect g_game_viewport = {0, 0, TETRISDX_GB_SCREEN_WIDTH * 5,
                                   TETRISDX_GB_SCREEN_HEIGHT * 5};
static SwitchDisplayMode g_display_mode = SWITCH_DISPLAY_WIDESCREEN;
static uint32_t g_last_guest_framebuffer[GB_FRAMEBUFFER_SIZE];
static bool g_last_guest_framebuffer_valid = false;
static uint32_t g_lcd_off_framebuffer[GB_FRAMEBUFFER_SIZE];
static bool g_lcd_off_framebuffer_initialized = false;
static uint64_t g_present_count = 0;
static uint64_t g_frame_count = 0;
static bool g_benchmark_mode = false;
static bool g_smooth_lcd_transitions = true;
static GBPlatformTimingInfo g_last_timing = {};
static GBContext* g_registered_ctx = NULL;

/* Procedural border extension (SPEC-004 AC-004.12..15): the motif is
 * sampled once from the game's own BG map (border_sample.h) and baked into
 * a small atlas texture (motif_len x motif_len cells of 8x8 px). The atlas
 * is built once and reused across dock/handheld switches: on a switch only
 * the dest rects are recomputed, nothing is reloaded and nothing leaks.
 * If no stable periodic border is found within the attempt budget
 * (1800 frames, ~30 s), sampling gives up and the flat-panel fallback
 * (v1 art) stays. A solid row (period 1, e.g. the blank boot/logo
 * screens) is rejected, and a row must be bit-identical for 30 frames
 * before it is trusted, so the sampler cannot lock in a transitional
 * row (the boot->title cut, or map/attr writes landing on different
 * frames) instead of the real frame. */
static SwitchBorderPattern g_border_pattern = {};
static bool g_border_ready = false;
static bool g_border_gave_up = false;
static SwitchBorderSampler g_border_sampler = {};
static SDL_Texture* g_border_atlas = NULL;
/* Palette RAM the atlas pixels were built from, plus the motif tiles'
 * bytes; the atlas is rebuilt (same texture) whenever either changes, so
 * the extension stays in sync with the title screen's animation (it
 * rewrites the border tiles' graphics and cycles the palettes). */
static uint8_t g_border_atlas_pal[0x40] = {};
static bool g_border_atlas_pal_valid = false;
static uint8_t g_border_atlas_tiles[TETRISDX_BORDER_MAX_MOTIF][16] = {};
static bool g_border_atlas_tiles_valid = false;

static bool switch_recreate_texture(void) {
    if (!g_renderer || g_benchmark_mode) return true;
    if (g_texture) {
        SDL_DestroyTexture(g_texture);
        g_texture = NULL;
    }
    g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ARGB8888,
                                  SDL_TEXTUREACCESS_STREAMING,
                                  GB_SCREEN_WIDTH, GB_SCREEN_HEIGHT);
    if (!g_texture) {
        fprintf(stderr, "[SWITCH] SDL_CreateTexture failed: %s\n",
                SDL_GetError());
        return false;
    }
#if SDL_VERSION_ATLEAST(2, 0, 12)
    SDL_SetTextureScaleMode(g_texture, SDL_ScaleModeNearest);
#else
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
#endif
    return true;
}

static void switch_update_viewport(void) {
    const SwitchWidescreenLayout layout = switch_widescreen_layout(
        g_screen_w, g_screen_h, g_display_mode);
    g_game_viewport.x = layout.x;
    g_game_viewport.y = layout.y;
    g_game_viewport.w = layout.w;
    g_game_viewport.h = layout.h;
}

/**
 * Apply a new presentation resolution (docked/handheld switch).
 * Pure presentation work: recompute the integer-scale viewport from the new
 * size. Game state (PC, cycles, SRAM, framebuffer) is untouched — the
 * layout functions take only (screen, display mode) and keep no state.
 * Safe to call mid-frame: the next present already uses the new geometry,
 * and the last guest framebuffer is preserved, so no frame is lost.
 */
static void switch_apply_screen_size(int screen_w, int screen_h) {
    if (screen_w < 1 || screen_h < 1) return; /* transient zero size: ignore */
    if (screen_w == g_screen_w && screen_h == g_screen_h) return;
    g_screen_w = screen_w;
    g_screen_h = screen_h;
    if (screen_w == TETRISDX_SWITCH_DOCKED_WIDTH &&
        screen_h == TETRISDX_SWITCH_DOCKED_HEIGHT) {
        g_operation_mode = SWITCH_OP_DOCKED;
    } else if (screen_w == TETRISDX_SWITCH_HANDHELD_WIDTH &&
               screen_h == TETRISDX_SWITCH_HANDHELD_HEIGHT) {
        g_operation_mode = SWITCH_OP_HANDHELD;
    }
    switch_update_viewport();
    fprintf(stderr,
            "[SWITCH] Presentation size now %dx%d (%s), game %dx%d @%d,%d scale %dx\n",
            g_screen_w, g_screen_h,
            g_operation_mode == SWITCH_OP_DOCKED ? "docked" : "handheld",
            g_game_viewport.w, g_game_viewport.h, g_game_viewport.x,
            g_game_viewport.y,
            g_game_viewport.w / TETRISDX_GB_SCREEN_WIDTH);
}

#ifdef __SWITCH__
/* libnx-only: converts AppletOperationMode to a presentation size. On the
 * host the mode never changes (no libnx), so this stays Switch-only. */
static void switch_apply_operation_mode(SwitchOperationMode mode) {
    int w = 0, h = 0;
    switch_operation_mode_resolution(mode, &w, &h);
    switch_apply_screen_size(w, h);
}
#endif

/**
 * Sample the original border from the game's BG map and bake the motif
 * atlas. Called (cheaply) once per frame until it succeeds or gives up.
 * Read-only on the context: sampling never writes VRAM or disturbs the
 * game. Returns true once the extension is ready.
 */
static bool switch_sample_border(void) {
    if (g_border_ready || g_border_gave_up || !g_renderer) return g_border_ready;
    if (!g_registered_ctx || !g_registered_ctx->vram ||
        !g_registered_ctx->ppu) {
        return false;
    }
    {
        GBPPU* ppu = (GBPPU*)g_registered_ctx->ppu;
        SwitchVramSnapshot snap;
        SwitchBorderPattern pat;
        int step;
        snap.vram = g_registered_ctx->vram;
        snap.bg_palette_ram = ppu->bg_palette_ram;
        snap.lcdc = ppu->lcdc;
        snap.scx = ppu->scx;
        snap.scy = ppu->scy;
        /* Stability-gated: the row must be bit-identical for 30 frames
         * before it is trusted (the boot->title cut and the map/attr
         * writes do not land on the same frame). */
        step = switch_border_sampler_step(&g_border_sampler, &snap, &pat);
        if (step < 0) {
            g_border_gave_up = true;
            fprintf(stderr,
                    "[SWITCH] No stable periodic border found in %d "
                    "attempts; keeping flat side panels\n",
                    TETRISDX_BORDER_MAX_ATTEMPTS);
            return false;
        }
        if (step == 0) return false;

        /* Atlas: cell (tile_idx, pal_idx) at x = (tile_idx*N + pal_idx)*8,
         * each 8x8 px, decoded from indices with the CURRENT palette RAM.
         * Colors come from palette RAM via the cells' palette_index, so
         * the atlas is rebuilt (same texture, SDL_UpdateTexture) whenever
         * the game's palettes animate -- the side bars stay in sync with
         * the game's own border animation. N<=8, so the atlas is at most
         * 512x8 px. */
        {
            const int atlas_w = switch_border_atlas_width(&pat);
            uint32_t* pixels = (uint32_t*)malloc(
                (size_t)atlas_w * TETRISDX_BORDER_TILE_PX * sizeof(uint32_t));
            SDL_Texture* atlas = NULL;
            if (!pixels || atlas_w < 1) {
                free(pixels);
                return false;
            }
            switch_border_build_atlas(&pat, g_registered_ctx->vram,
                                      ppu->bg_palette_ram, pixels);
            atlas = SDL_CreateTexture(
                g_renderer, SDL_PIXELFORMAT_ARGB8888,
                SDL_TEXTUREACCESS_STATIC, atlas_w, TETRISDX_BORDER_TILE_PX);
            if (!atlas) {
                free(pixels);
                return false;
            }
#if SDL_VERSION_ATLEAST(2, 0, 12)
            SDL_SetTextureScaleMode(atlas, SDL_ScaleModeNearest);
#else
            SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
#endif
            if (SDL_UpdateTexture(atlas, NULL, pixels,
                                  atlas_w * (int)sizeof(uint32_t)) != 0) {
                SDL_DestroyTexture(atlas);
                free(pixels);
                return false;
            }
            free(pixels);
            g_border_atlas = atlas;
            memcpy(g_border_atlas_pal, ppu->bg_palette_ram,
                   sizeof(g_border_atlas_pal));
            g_border_atlas_pal_valid = true;
            for (int i = 0; i < pat.motif_len; i++) {
                memcpy(g_border_atlas_tiles[i],
                       g_registered_ctx->vram + pat.motif[i].tile_addr, 16);
            }
            g_border_atlas_tiles_valid = true;
            pat.edge_color = switch_border_pattern_edge_color(
                &pat, g_registered_ctx->vram, ppu->bg_palette_ram);
        }
        g_border_pattern = pat;
        g_border_ready = true;
        fprintf(stderr,
                "[SWITCH] Border extension ready: motif_len=%d mode=%s "
                "edge=0x%08X (sampled from the game's BG map)\n",
                pat.motif_len,
                pat.mode == SWITCH_BORDER_MIRROR ? "mirror" : "repeat",
                pat.edge_color);
        return true;
    }
}

/**
 * Keep the atlas in sync with the game's animation. The title screen
 * rewrites the border tiles' graphics (solid <-> quadrant checker) and
 * cycles the CGB palettes, so the atlas pixels are rebuilt (same texture,
 * no reallocation, no leak) whenever the motif tiles' bytes or the
 * palette RAM changed. Cheap: runs only on actual change; the edge color
 * is refreshed too.
 */
static void switch_sync_border_palette(void) {
    int atlas_w;
    uint32_t* pixels;
    GBPPU* ppu;
    bool changed = false;
    if (!g_border_ready || !g_border_atlas || !g_registered_ctx ||
        !g_registered_ctx->vram || !g_registered_ctx->ppu) {
        return;
    }
    ppu = (GBPPU*)g_registered_ctx->ppu;
    if (!g_border_atlas_pal_valid ||
        memcmp(ppu->bg_palette_ram, g_border_atlas_pal,
               sizeof(g_border_atlas_pal)) != 0) {
        changed = true;
    }
    if (!changed && g_border_atlas_tiles_valid) {
        for (int i = 0; i < g_border_pattern.motif_len; i++) {
            if (memcmp(g_registered_ctx->vram +
                           g_border_pattern.motif[i].tile_addr,
                       g_border_atlas_tiles[i], 16) != 0) {
                changed = true;
                break;
            }
        }
    } else if (!g_border_atlas_tiles_valid) {
        changed = true;
    }
    if (!changed) return;
    atlas_w = switch_border_atlas_width(&g_border_pattern);
    if (atlas_w < 1) return;
    pixels = (uint32_t*)malloc((size_t)atlas_w * TETRISDX_BORDER_TILE_PX *
                               sizeof(uint32_t));
    if (!pixels) return;
    switch_border_build_atlas(&g_border_pattern, g_registered_ctx->vram,
                              ppu->bg_palette_ram, pixels);
    if (SDL_UpdateTexture(g_border_atlas, NULL, pixels,
                          atlas_w * (int)sizeof(uint32_t)) == 0) {
        memcpy(g_border_atlas_pal, ppu->bg_palette_ram,
               sizeof(g_border_atlas_pal));
        g_border_atlas_pal_valid = true;
        for (int i = 0; i < g_border_pattern.motif_len; i++) {
            memcpy(g_border_atlas_tiles[i],
                   g_registered_ctx->vram +
                       g_border_pattern.motif[i].tile_addr,
                   16);
        }
        g_border_atlas_tiles_valid = true;
        g_border_pattern.edge_color = switch_border_pattern_edge_color(
            &g_border_pattern, g_registered_ctx->vram,
            ppu->bg_palette_ram);
    }
    free(pixels);
}

/**
 * Draw the procedural border extension into both side bars with the atlas.
 * Tiles are anchored to each bar's inner edge (next to the game); the
 * remainder strip (< 1 tile) is painted in the edge color at the screen's
 * outer edge, and the vertical remainder at the bottom. No tile is ever
 * cut, stretched, or reloaded: dest rects are recomputed per frame from
 * the current screen size, so a dock/handheld switch just re-lays out.
 */
static void switch_draw_border_extension(
    const SwitchWidescreenLayout& layout) {
    const SwitchBorderLayout bl = switch_border_layout(
        g_screen_w, g_screen_h, g_display_mode);
    const int tile_px = bl.tile_px;
    const int n = g_border_pattern.motif_len;
    const uint8_t er = (uint8_t)((g_border_pattern.edge_color >> 16) & 0xFF);
    const uint8_t eg = (uint8_t)((g_border_pattern.edge_color >> 8) & 0xFF);
    const uint8_t eb = (uint8_t)(g_border_pattern.edge_color & 0xFF);
    SDL_Rect bars[2];
    bool anchor_right[2];
    bars[0].x = 0;
    bars[0].y = 0;
    bars[0].w = layout.bar_left_w;
    bars[0].h = g_screen_h;
    anchor_right[0] = true; /* left bar: tiles anchored to the game edge */
    bars[1].x = layout.x + layout.w;
    bars[1].y = 0;
    bars[1].w = layout.bar_right_w;
    bars[1].h = g_screen_h;
    anchor_right[1] = false; /* right bar: tiles anchored to the game edge */
    SDL_SetRenderDrawColor(g_renderer, er, eg, eb, 255);
    for (int b = 0; b < 2; b++) {
        SDL_Rect bar = bars[b];
        int x0;
        if (bar.w < 1 || !g_border_atlas || tile_px < 1) continue;
        /* Remainder strips in the edge color (outer edge + bottom). */
        if (bl.rem_px > 0) {
            SDL_Rect strip;
            strip.y = 0;
            strip.w = bl.rem_px;
            strip.h = g_screen_h;
            strip.x = anchor_right[b] ? bar.x : bar.x + bar.w - bl.rem_px;
            SDL_RenderFillRect(g_renderer, &strip);
        }
        if (bl.rem_bottom_px > 0) {
            SDL_Rect strip = {bar.x, bl.rows * tile_px, bar.w,
                              bl.rem_bottom_px};
            SDL_RenderFillRect(g_renderer, &strip);
        }
        x0 = anchor_right[b] ? bar.x + bl.rem_px : bar.x;
        for (int r = 0; r < bl.rows; r++) {
            for (int c = 0; c < bl.cols; c++) {
                const SwitchBorderCell* tile_cell = NULL;
                const SwitchBorderCell* pal_cell = NULL;
                int ti, pi;
                SDL_Rect src;
                SDL_Rect dst;
                switch_border_cell_at(&g_border_pattern, c, r, &tile_cell,
                                      &pal_cell);
                if (!tile_cell || !pal_cell) continue;
                ti = (int)(tile_cell - g_border_pattern.motif);
                pi = (int)(pal_cell - g_border_pattern.motif);
                src.x = (ti * n + pi) * TETRISDX_BORDER_TILE_PX;
                src.y = 0;
                src.w = TETRISDX_BORDER_TILE_PX;
                src.h = TETRISDX_BORDER_TILE_PX;
                dst.x = x0 + c * tile_px;
                dst.y = r * tile_px;
                dst.w = tile_px;
                dst.h = tile_px;
                SDL_RenderCopy(g_renderer, g_border_atlas, &src, &dst);
            }
        }
    }
}

static void switch_draw_side_bars(void) {
    const SwitchWidescreenLayout layout = switch_widescreen_layout(
        g_screen_w, g_screen_h, g_display_mode);
    /* Outside the game area everything starts black. */
    SDL_SetRenderDrawColor(g_renderer, 0, 0, 0, 255);
    SDL_RenderClear(g_renderer);
    if (!layout.has_side_art) return;
    switch_sample_border();
    switch_sync_border_palette();
    if (g_border_ready && g_border_atlas) {
        /* Procedural extension of the ORIGINAL border (border.h): tiles
         * from the game's BG map, rendered from indices. Falls back to the
         * flat panels below until sampling succeeds. */
        switch_draw_border_extension(layout);
        return;
    }
    /* WIDESCREEN mode fallback (v1): flat side art — dark panels with a
     * pink accent line at the game edge. Used until the border motif is
     * sampled (or if sampling gives up). The geometry (never stretched)
     * is what SPEC-004 pins down. */
    SDL_Rect left = {0, 0, layout.bar_left_w, g_screen_h};
    SDL_Rect right = {layout.x + layout.w, 0, layout.bar_right_w,
                      g_screen_h};
    SDL_SetRenderDrawColor(g_renderer, 0x14, 0x1A, 0x2E, 255);
    if (left.w > 0) SDL_RenderFillRect(g_renderer, &left);
    if (right.w > 0) SDL_RenderFillRect(g_renderer, &right);
    /* Procedural art scales with resolution: 2 px accent @720p, 3 px @1080p
     * (presentation.h). No texture is (re)loaded on a mode switch — only
     * these rects are recomputed, so a switch allocates nothing. */
    {
        const int accent = switch_ui_accent_px(g_screen_h);
        SDL_SetRenderDrawColor(g_renderer, 0xD9, 0x46, 0x7F, 255);
        SDL_Rect edge_l = {layout.x - accent, 0, accent, g_screen_h};
        SDL_Rect edge_r = {layout.x + layout.w, 0, accent, g_screen_h};
        if (layout.x >= accent) SDL_RenderFillRect(g_renderer, &edge_l);
        SDL_RenderFillRect(g_renderer, &edge_r);
    }
}

static void switch_render_frame_internal(const uint32_t* framebuffer,
                                         bool count_guest_frame) {
    if (!framebuffer) return;
    g_present_count++;
    if (count_guest_frame) {
        g_frame_count++;
        memcpy(g_last_guest_framebuffer, framebuffer,
               sizeof(g_last_guest_framebuffer));
        g_last_guest_framebuffer_valid = true;
    }
    if (g_benchmark_mode || !g_renderer || !g_texture) {
        g_last_timing.upload_ms = 0.0;
        g_last_timing.compose_ms = 0.0;
        g_last_timing.present_ms = 0.0;
        g_last_timing.total_render_ms = 0.0;
        return;
    }
    if (g_screen_w < 1 || g_screen_h < 1) {
        /* Transient zero size during a dock/handheld switch: pause the
         * PRESENTATION only (never the game logic). The last guest
         * framebuffer is kept and presented again once the new size
         * arrives; no frame or state is lost (SPEC-008 AC-008.6). */
        g_last_timing.upload_ms = 0.0;
        g_last_timing.compose_ms = 0.0;
        g_last_timing.present_ms = 0.0;
        g_last_timing.total_render_ms = 0.0;
        return;
    }

    const double total_start_ms = (double)SDL_GetTicks64();
    double upload_start_ms = (double)SDL_GetTicks64();
    void* pixels = NULL;
    int pitch = 0;
    /* Tetris DX is a CGB game: the runtime framebuffer is already final RGB,
     * so this is a plain row copy (desktop copy_display_frame with
     * palette_idx 0 does the same memcpy). */
    if (SDL_LockTexture(g_texture, NULL, &pixels, &pitch) == 0) {
        for (int y = 0; y < GB_SCREEN_HEIGHT; ++y) {
            memcpy((uint8_t*)pixels + y * pitch,
                   framebuffer + y * GB_SCREEN_WIDTH,
                   GB_SCREEN_WIDTH * sizeof(uint32_t));
        }
        SDL_UnlockTexture(g_texture);
    }
    g_last_timing.upload_ms = (double)SDL_GetTicks64() - upload_start_ms;

    const double compose_start_ms = (double)SDL_GetTicks64();
    switch_draw_side_bars();
    SDL_RenderCopy(g_renderer, g_texture, NULL, &g_game_viewport);
    g_last_timing.compose_ms = (double)SDL_GetTicks64() - compose_start_ms;

    const double present_start_ms = (double)SDL_GetTicks64();
    SDL_RenderPresent(g_renderer);
    g_last_timing.present_ms = (double)SDL_GetTicks64() - present_start_ms;
    g_last_timing.total_render_ms = (double)SDL_GetTicks64() - total_start_ms;
}

/* ------------------------------------------------------------------ */
/* Input: SDL_GameController polled once per frame (SPEC-006).          */
/* ------------------------------------------------------------------ */

static SDL_GameController* g_controller = NULL;
static int g_analog_enabled = 0;
static int g_rumble_enabled = 0;

static void switch_open_first_controller(void) {
    if (g_controller) return;
    for (int i = 0; i < SDL_NumJoysticks(); ++i) {
        if (!SDL_IsGameController(i)) continue;
        g_controller = SDL_GameControllerOpen(i);
        if (g_controller) {
            fprintf(stderr, "[SWITCH] Controller: %s\n",
                    SDL_GameControllerName(g_controller));
            return;
        }
    }
}

static void switch_close_controller(void) {
    if (!g_controller) return;
    SDL_GameControllerClose(g_controller);
    g_controller = NULL;
}

static void switch_poll_controller_state(void) {
    uint8_t pressed[SWITCH_PAD_MAX];
    size_t pressed_count = 0;
    int16_t axis_x = 0;
    int16_t axis_y = 0;
    uint8_t dpad = 0xFF;
    uint8_t buttons = 0xFF;

    if (!g_controller) {
        g_joypad_dpad = dpad;
        g_joypad_buttons = buttons;
        return;
    }
    for (int b = 0; b < SWITCH_PAD_MAX; ++b) {
        if (SDL_GameControllerGetButton(
                g_controller, (SDL_GameControllerButton)b)) {
            pressed[pressed_count++] = (uint8_t)b;
        }
    }
    axis_x = SDL_GameControllerGetAxis(g_controller,
                                       SDL_CONTROLLER_AXIS_LEFTX);
    axis_y = SDL_GameControllerGetAxis(g_controller,
                                       SDL_CONTROLLER_AXIS_LEFTY);
    switch_input_to_joypad(pressed, pressed_count, g_analog_enabled, axis_x,
                           axis_y, &dpad, &buttons);
    g_joypad_dpad = dpad;
    g_joypad_buttons = buttons;
}

/* ------------------------------------------------------------------ */
/* Profile + save paths (SPEC-007/008).                                */
/* ------------------------------------------------------------------ */

static char g_profile_base_dir[512] = TETRISDX_SAVE_BASE_DIR_SWITCH;
static char g_profile_uid_hex[33] = "default";
static char g_profile_dir[1024] = "";
static char g_save_path[1024] = "";
static char g_prefs_path[1024] = "";
static std::string g_persistence_dir_override;
static int g_save_corrupt_detected = 0;

static void switch_refresh_profile_paths(void) {
    if (switch_save_profile_dir(g_profile_base_dir, g_profile_uid_hex,
                                g_profile_dir, sizeof(g_profile_dir)) != 0) {
        g_profile_dir[0] = '\0';
    }
    if (switch_save_path(g_profile_base_dir, g_profile_uid_hex, g_save_path,
                         sizeof(g_save_path)) != 0) {
        g_save_path[0] = '\0';
    }
    if (switch_save_prefs_path(g_profile_base_dir, g_profile_uid_hex,
                               g_prefs_path, sizeof(g_prefs_path)) != 0) {
        g_prefs_path[0] = '\0';
    }
}

static void switch_load_profile_prefs(void) {
    SwitchProfilePrefs prefs;
    switch_profile_prefs_defaults(&prefs);
    if (g_prefs_path[0] &&
        switch_profile_prefs_load(g_prefs_path, &prefs) == 0) {
        g_display_mode = prefs.display_mode;
        g_analog_enabled = prefs.analog_enabled;
    }
    switch_update_viewport();
}

static void switch_save_profile_prefs(void) {
    SwitchProfilePrefs prefs;
    prefs.display_mode = g_display_mode;
    prefs.analog_enabled = g_analog_enabled;
    if (g_prefs_path[0]) {
        switch_save_mkdir_p(g_profile_dir);
        (void)switch_profile_prefs_save(g_prefs_path, &prefs);
    }
}

#ifdef __SWITCH__
static SwitchLifecycle g_lifecycle;
static AppletHookCookie g_applet_hook_cookie;

static void switch_applet_hook(AppletHookType hook, void* param) {
    (void)param;
    switch (hook) {
        case AppletHookType_OnFocusState: {
            const AppletFocusState focus = appletGetFocusState();
            if (focus == AppletFocusState_InFocus) {
                switch_lifecycle_on_resume(&g_lifecycle);
            } else {
                /* HOME opened / console sleeping: flush now, the process
                 * is about to be frozen (SPEC-008 AC-008.2). */
                switch_lifecycle_on_focus_lost(&g_lifecycle);
                if (g_registered_ctx) {
                    gb_context_save_ram(g_registered_ctx);
                }
            }
            break;
        }
        case AppletHookType_OnResume:
            switch_lifecycle_on_resume(&g_lifecycle);
            break;
        case AppletHookType_OnOperationMode: {
            /* Docked <-> handheld switch while running (SPEC-008 AC-008.6).
             * Hooks run inside appletMainLoop(), which we call from
             * gb_platform_poll_events() on the main thread, so touching
             * SDL state here is safe. Only the presentation changes: the
             * viewport is recomputed, game state is untouched, nothing
             * restarts. */
            const AppletOperationMode mode = appletGetOperationMode();
            switch_apply_operation_mode(
                mode == AppletOperationMode_Console ? SWITCH_OP_DOCKED
                                                    : SWITCH_OP_HANDHELD);
            break;
        }
        case AppletHookType_OnExitRequest:
            switch_lifecycle_on_exit_request(&g_lifecycle);
            if (g_registered_ctx) {
                gb_context_save_ram(g_registered_ctx);
            }
            break;
        default:
            break;
    }
}

static void switch_select_profile(void) {
    AccountUid uid = {0, 0};
    Result rc;

    switch_lifecycle_init(&g_lifecycle);
    appletSetFocusHandlingMode(AppletFocusHandlingMode_SuspendHomeSleep);
    appletHook(&g_applet_hook_cookie, switch_applet_hook, NULL);

    rc = accountInitialize(AccountServiceType_Application);
    if (R_FAILED(rc)) {
        fprintf(stderr,
                "[SWITCH] accountInitialize failed: 0x%x; using 'default' profile\n",
                rc);
        return;
    }
    /* Launched from the HOME menu after a user was picked: use that user. */
    rc = accountGetPreselectedUser(&uid);
    if (R_FAILED(rc) || !accountUidIsValid(&uid)) {
        /* No preselected user: show the system user selector (SPEC-008.1). */
        PselUserSelectionSettings settings;
        memset(&settings, 0, sizeof(settings));
        rc = pselShowUserSelector(&uid, &settings);
        if (R_FAILED(rc) || !accountUidIsValid(&uid)) {
            fprintf(stderr,
                    "[SWITCH] user selection failed/cancelled: 0x%x; using 'default' profile\n",
                    rc);
            accountExit();
            return;
        }
    }
    /* Nickname/avatar are read-only and only for the records screen
     * (SPEC-008 AC-008.4); nothing is written to the system profile. */
    switch_save_uid_hex(uid.uid[0], uid.uid[1], g_profile_uid_hex);
    fprintf(stderr, "[SWITCH] Profile: %s\n", g_profile_uid_hex);
    accountExit();
}
#else
/* Host fallback: no libnx. Profile "default" under ./tetrisdx-profiles,
 * overridable with $TETRISDX_PROFILE_BASE. Same layout, same code paths. */
static SwitchLifecycle g_lifecycle;

static void switch_select_profile(void) {
    const char* base = getenv("TETRISDX_PROFILE_BASE");
    switch_lifecycle_init(&g_lifecycle);
    if (base && base[0]) {
        snprintf(g_profile_base_dir, sizeof(g_profile_base_dir), "%s", base);
    } else {
        snprintf(g_profile_base_dir, sizeof(g_profile_base_dir), "%s",
                 "./tetrisdx-profiles");
    }
    snprintf(g_profile_uid_hex, sizeof(g_profile_uid_hex), "%s", "default");
}
#endif

/* ------------------------------------------------------------------ */
/* ROM fill (called from the generated *_init; see patch script).      */
/* ------------------------------------------------------------------ */

static char g_rom_path[1024] = "";

const char* switch_rom_path(void) {
    return g_rom_path;
}

int switch_fill_rom(uint8_t* dst, size_t size) {
    FILE* file = NULL;
    long file_size = 0;
    TetrisdxRomVerifyResult reason = TETRISDX_ROM_OK;

    if (!dst || size != TETRISDX_ROM_SIZE) {
        fprintf(stderr, "[SWITCH] ROM buffer wrong size: %zu\n", size);
        return 0;
    }
#ifdef __SWITCH__
    snprintf(g_rom_path, sizeof(g_rom_path), "%s/%s",
             TETRISDX_SAVE_BASE_DIR_SWITCH, TETRISDX_SWITCH_ROM_FILE_NAME);
#else
    {
        const char* env = getenv("TETRISDX_ROM");
        snprintf(g_rom_path, sizeof(g_rom_path), "%s",
                 env && env[0] ? env : TETRISDX_SWITCH_ROM_FILE_NAME);
    }
#endif
    file = fopen(g_rom_path, "rb");
    if (!file) {
        fprintf(stderr,
                "[SWITCH] ROM not found: %s\n"
                "[SWITCH] Place your Tetris DX .gbc next to the NRO as:\n"
                "[SWITCH]   sdmc:/switch/tetrisdx/%s\n",
                g_rom_path, TETRISDX_SWITCH_ROM_FILE_NAME);
        return 0;
    }
    if (fseek(file, 0, SEEK_END) != 0 || (file_size = ftell(file)) < 0 ||
        fseek(file, 0, SEEK_SET) != 0) {
        fprintf(stderr, "[SWITCH] Could not size ROM: %s\n", g_rom_path);
        fclose(file);
        return 0;
    }
    if ((size_t)file_size != TETRISDX_ROM_SIZE) {
        fprintf(stderr, "[SWITCH] ROM wrong size: %ld (expected %u)\n",
                file_size, TETRISDX_ROM_SIZE);
        fclose(file);
        return 0;
    }
    if (fread(dst, 1, TETRISDX_ROM_SIZE, file) != TETRISDX_ROM_SIZE) {
        fprintf(stderr, "[SWITCH] Could not read ROM: %s\n", g_rom_path);
        fclose(file);
        return 0;
    }
    fclose(file);
    if (!tetrisdx_rom_verify(dst, TETRISDX_ROM_SIZE, &reason)) {
        fprintf(stderr, "[SWITCH] ROM verification failed: %s\n",
                tetrisdx_rom_verify_reason_string(reason));
        memset(dst, 0, TETRISDX_ROM_SIZE);
        return 0;
    }
    fprintf(stderr, "[SWITCH] ROM verified: %s\n", g_rom_path);
    return 1;
}

/* ------------------------------------------------------------------ */
/* Battery / RTC callbacks (registered in gb_platform_register_context).*/
/* ------------------------------------------------------------------ */

static void switch_get_battery_path(char* buffer, size_t size) {
    if (!g_persistence_dir_override.empty()) {
        snprintf(buffer, size, "%s/%s",
                 g_persistence_dir_override.c_str(), TETRISDX_SAVE_FILE_NAME);
        return;
    }
    snprintf(buffer, size, "%s", g_save_path);
}

static bool switch_load_battery_ram(GBContext* ctx, const char* rom_name,
                                    void* data, size_t size) {
    char filename[1024];
    int rc;
    (void)rom_name; /* one game, one canonical file name per profile */
    switch_get_battery_path(filename, sizeof(filename));
    if (!filename[0]) return false;
    rc = switch_save_load_exact(filename, data, size);
    if (rc == TETRISDX_SAVE_LOAD_OK) return true;
    if (rc == TETRISDX_SAVE_LOAD_NOT_FOUND) return false;
    if (rc == TETRISDX_SAVE_LOAD_WRONG_SIZE) {
        /* SPEC-007 AC-007.5: never delete a corrupt save. Back it up,
         * mark the load failed so the runtime will not overwrite it,
         * and start with default SRAM. */
        g_save_corrupt_detected = 1;
        (void)switch_save_backup_corrupt(filename);
        if (ctx) ctx->persistence_load_failed = true;
        fprintf(stderr,
                "[SWITCH] Save '%s' has the wrong size; backed up to '%s%s' "
                "and starting with blank SRAM\n",
                filename, filename, TETRISDX_SAVE_CORRUPT_SUFFIX);
        return false;
    }
    return false;
}

static bool switch_save_battery_ram(GBContext* ctx, const char* rom_name,
                                    const void* data, size_t size) {
    char filename[1024];
    (void)ctx;
    (void)rom_name;
    switch_get_battery_path(filename, sizeof(filename));
    if (!filename[0]) return false;
    if (switch_save_mkdir_p(g_profile_dir) != 0) return false;
    return switch_save_write_atomic(filename, data, size) == 0;
}

static bool switch_load_rtc_data(GBContext* ctx, const char* rom_name,
                                 void* data, size_t size) {
    (void)ctx;
    (void)rom_name;
    (void)data;
    (void)size;
    return false; /* MBC1 cart type 0x03 has no RTC. */
}

static bool switch_save_rtc_data(GBContext* ctx, const char* rom_name,
                                 const void* data, size_t size) {
    (void)ctx;
    (void)rom_name;
    (void)data;
    (void)size;
    return false; /* MBC1 cart type 0x03 has no RTC. */
}

/* ------------------------------------------------------------------ */
/* Public Switch-layer accessors (platform_switch.h).                  */
/* ------------------------------------------------------------------ */

int switch_platform_save_corrupt_detected(void) {
    return g_save_corrupt_detected;
}

SwitchDisplayMode switch_platform_get_display_mode(void) {
    return g_display_mode;
}

void switch_platform_set_display_mode(SwitchDisplayMode mode) {
    if (mode < 0 || mode >= SWITCH_DISPLAY_MODE_COUNT) return;
    g_display_mode = mode;
    switch_update_viewport();
    switch_save_profile_prefs();
}

int switch_platform_get_analog_enabled(void) {
    return g_analog_enabled;
}

void switch_platform_set_analog_enabled(int enabled) {
    g_analog_enabled = enabled ? 1 : 0;
    switch_save_profile_prefs();
}

void switch_platform_set_rumble_enabled(int enabled) {
    g_rumble_enabled = enabled ? 1 : 0;
}

void switch_platform_rumble_short(void) {
    /* SPEC-006 AC-006.4: short HD Rumble pulse, optional, never continuous.
     * PENDING: no game event (lock / Tetris) is wired yet — there is no
     * semantic anchor for it in this build, so this is capability only. */
    if (!g_rumble_enabled || !g_controller) return;
    (void)SDL_GameControllerRumble(g_controller, 0x4000, 0x4000, 80);
}

/* ------------------------------------------------------------------ */
/* gb_platform_* API (platform_sdl.h).                                 */
/* ------------------------------------------------------------------ */

bool gb_platform_init(int scale) {
    (void)scale; /* fixed 1280x720 on Switch; scale is a desktop concept */

    g_joypad_buttons = 0xFF;
    g_joypad_dpad = 0xFF;
    g_frame_count = 0;
    g_present_count = 0;
    g_last_guest_framebuffer_valid = false;
    g_lcd_off_framebuffer_initialized = false;
    g_last_timing = {};
    g_audio_started = false;
    g_audio_write_pos.store(0, std::memory_order_relaxed);
    g_audio_read_pos.store(0, std::memory_order_relaxed);
    g_audio_producer_write_pos = 0;
    g_audio_pending_write_frames = 0;
    g_audio_underruns.store(0, std::memory_order_relaxed);
    memset(g_audio_ring, 0, sizeof(g_audio_ring));
    audio_stats_init();

    const uint32_t latency_frames =
        (SWITCH_AUDIO_LATENCY_MS * SWITCH_AUDIO_SAMPLE_RATE) / 1000;
    g_audio_start_threshold = latency_frames;
    g_audio_low_watermark = latency_frames;

    /* Profile first: no profile, no save and no game (SPEC-008 AC-008.1). */
    switch_select_profile();
    switch_refresh_profile_paths();
    switch_load_profile_prefs();

#ifdef __SWITCH__
    /* Presentation size follows the current operation mode at boot — but it
     * is not fixed: OnOperationMode / SDL resize events update it later. */
    switch_apply_operation_mode(
        appletGetOperationMode() == AppletOperationMode_Console
            ? SWITCH_OP_DOCKED
            : SWITCH_OP_HANDHELD);
#endif

    if (g_benchmark_mode) {
        if (SDL_Init(SDL_INIT_TIMER) < 0) {
            fprintf(stderr, "[SWITCH] SDL_Init failed: %s\n", SDL_GetError());
            return false;
        }
        return true;
    }

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO |
                 SDL_INIT_GAMECONTROLLER) < 0) {
        fprintf(stderr, "[SWITCH] SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    switch_open_first_controller();
    if (!switch_audio_open()) {
        /* Audio is nice-to-have; a failed audio device must not block boot. */
        fprintf(stderr, "[SWITCH] Continuing without audio\n");
    }

    g_window = SDL_CreateWindow("Tetris DX", SDL_WINDOWPOS_CENTERED,
                                SDL_WINDOWPOS_CENTERED,
                                g_screen_w, g_screen_h,
                                SDL_WINDOW_SHOWN | SDL_WINDOW_FULLSCREEN);
    if (!g_window) {
        fprintf(stderr, "[SWITCH] SDL_CreateWindow failed: %s\n",
                SDL_GetError());
        SDL_Quit();
        return false;
    }
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) {
        fprintf(stderr,
                "[SWITCH] Accelerated renderer failed, trying software\n");
        g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (!g_renderer) {
        fprintf(stderr, "[SWITCH] SDL_CreateRenderer failed: %s\n",
                SDL_GetError());
        SDL_DestroyWindow(g_window);
        SDL_Quit();
        return false;
    }
    if (!switch_recreate_texture()) {
        SDL_DestroyRenderer(g_renderer);
        SDL_DestroyWindow(g_window);
        SDL_Quit();
        return false;
    }
    switch_update_viewport();
    return true;
}

void gb_platform_register_context(GBContext* ctx) {
    g_registered_ctx = ctx;
    GBPlatformCallbacks callbacks = {};
    callbacks.on_audio_sample = switch_on_audio_sample;
    callbacks.load_battery_ram = switch_load_battery_ram;
    callbacks.save_battery_ram = switch_save_battery_ram;
    callbacks.load_rtc_data = switch_load_rtc_data;
    callbacks.save_rtc_data = switch_save_rtc_data;
    gb_set_platform_callbacks(ctx, &callbacks);
}

void gb_platform_shutdown(void) {
    /* SPEC-008 AC-008.3: save before closing; gb_context_destroy() below
     * (called by main after this) saves again through the same callback. */
    if (g_registered_ctx) {
        gb_context_save_ram(g_registered_ctx);
    }
    switch_save_profile_prefs();
    if (g_audio_device != 0) {
        SDL_CloseAudioDevice(g_audio_device);
        g_audio_device = 0;
    }
    switch_close_controller();
    if (g_texture) {
        SDL_DestroyTexture(g_texture);
        g_texture = NULL;
    }
    if (g_border_atlas) {
        SDL_DestroyTexture(g_border_atlas);
        g_border_atlas = NULL;
    }
    if (g_renderer) {
        SDL_DestroyRenderer(g_renderer);
        g_renderer = NULL;
    }
    if (g_window) {
        SDL_DestroyWindow(g_window);
        g_window = NULL;
    }
    SDL_Quit();
}

bool gb_platform_poll_events(GBContext* ctx) {
    SDL_Event event;
    (void)ctx; /* only used by the __SWITCH__ lifecycle flush below */

#ifdef __SWITCH__
    /* Processes applet messages; false means the system asked us to exit. */
    if (!appletMainLoop()) {
        return false;
    }
    if (switch_lifecycle_should_exit(&g_lifecycle)) {
        return false;
    }
    if (switch_lifecycle_take_flush_request(&g_lifecycle) && ctx) {
        gb_context_save_ram(ctx);
    }
#endif

    if (!g_benchmark_mode) {
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
                case SDL_QUIT:
                    return false;
                case SDL_WINDOWEVENT:
                    if (event.window.event == SDL_WINDOWEVENT_CLOSE) {
                        return false;
                    }
                    if (event.window.event == SDL_WINDOWEVENT_RESIZED ||
                        event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                        /* Docked <-> handheld (or any display change): the
                         * SDL event carries the new size. Recompute the
                         * integer-scale viewport; the game keeps running
                         * from the same frame and state (SPEC-008 AC-008.6).
                         * This is the path that fires on switch-sdl2 when
                         * the console is docked/undocked; the libnx
                         * OnOperationMode hook above is the second signal. */
                        int w = 0, h = 0;
                        if (g_window) {
                            SDL_GetWindowSize(g_window, &w, &h);
                            switch_apply_screen_size(w, h);
                        }
                    }
                    break;
                case SDL_RENDER_TARGETS_RESET:
                case SDL_RENDER_DEVICE_RESET:
                    (void)switch_recreate_texture();
                    break;
                case SDL_CONTROLLERDEVICEADDED:
                    switch_open_first_controller();
                    break;
                case SDL_CONTROLLERDEVICEREMOVED:
                    switch_close_controller();
                    switch_open_first_controller();
                    break;
                default:
                    break;
            }
        }
    }

#ifdef __SWITCH__
    /* Suspended (HOME / sleep): wait for resume instead of spinning.
     * The process is frozen by the OS in this state; this loop only runs
     * when focus handling lets us execute. */
    while (switch_lifecycle_is_suspended(&g_lifecycle)) {
        if (!appletMainLoop()) {
            return false;
        }
        if (switch_lifecycle_should_exit(&g_lifecycle)) {
            return false;
        }
        if (SDL_WaitEventTimeout(&event, 100) && event.type == SDL_QUIT) {
            return false;
        }
    }
    if (switch_lifecycle_take_flush_request(&g_lifecycle) && ctx) {
        gb_context_save_ram(ctx);
    }
#endif

    switch_poll_controller_state();
    return true;
}

void gb_platform_render_frame(const uint32_t* framebuffer) {
    switch_render_frame_internal(framebuffer, true);
}

void gb_platform_present_framebuffer(const uint32_t* framebuffer) {
    const uint32_t* stable = g_last_guest_framebuffer_valid
                                 ? g_last_guest_framebuffer
                                 : framebuffer;
    switch_render_frame_internal(stable, false);
}

void gb_platform_render_lcd_off_frame(void) {
    if (!g_lcd_off_framebuffer_initialized) {
        for (size_t i = 0; i < GB_FRAMEBUFFER_SIZE; ++i) {
            g_lcd_off_framebuffer[i] = 0xFFE0F8D0u; /* desktop LCD-off white */
        }
        g_lcd_off_framebuffer_initialized = true;
    }
    const uint32_t* stable = g_last_guest_framebuffer_valid
                                 ? g_last_guest_framebuffer
                                 : g_lcd_off_framebuffer;
    switch_render_frame_internal(stable, false);
}

void gb_platform_submit_port_frame(void* user, const GBPortFrame* frame) {
    /* No port-module UI on Switch; the frame is accepted and dropped. */
    (void)user;
    (void)frame;
}

void gb_platform_get_timing_info(GBPlatformTimingInfo* out) {
    if (!out) return;
    *out = g_last_timing;
}

uint8_t gb_platform_get_joypad(void) {
    return (uint8_t)(g_joypad_buttons & g_joypad_dpad);
}

void gb_platform_vsync(uint32_t frame_cycles) {
    if (g_benchmark_mode || switch_lifecycle_is_suspended(&g_lifecycle)) {
        g_last_timing.pacing_cycles =
            (frame_cycles > 0) ? frame_cycles : 70224u;
        g_last_timing.pacing_ms = 0.0;
        return;
    }
    /* Desktop pacing, unchanged: 70224 cycles at 4.194304 MHz (~59.73 FPS).
     * The accumulated target advances by the frame's own cycle count; if we
     * fall more than 3 frames behind, the clock resets instead of catching up.
     * On resume the pacing clock is reset (SPEC-008 AC-008.2). */
    static uint64_t next_frame_time = 0;
    static uint64_t frame_remainder = 0;
    const uint64_t gb_frame_cycles =
        (frame_cycles > 0) ? (uint64_t)frame_cycles : 70224ull;
    const uint64_t gb_cpu_hz = 4194304;
    const uint64_t freq = SDL_GetPerformanceFrequency();
    uint64_t now = SDL_GetPerformanceCounter();
    const uint64_t frame_ticks_num =
        (freq * gb_frame_cycles * 100ull) + frame_remainder;
    const uint64_t frame_ticks_den = gb_cpu_hz * 100ull;
    uint64_t frame_ticks = frame_ticks_num / frame_ticks_den;
    const double pacing_start_ms = (double)SDL_GetTicks64();

    if (frame_ticks == 0) frame_ticks = 1;
    if (next_frame_time == 0 ||
        switch_lifecycle_take_pacing_reset(&g_lifecycle)) {
        next_frame_time = now;
        frame_remainder = 0;
    }
    frame_remainder = frame_ticks_num % frame_ticks_den;
    next_frame_time += frame_ticks;
    const uint64_t target_frame_time = next_frame_time;

    const uint32_t audio_fill = switch_audio_ring_fill_samples();
    const bool audio_starved =
        g_audio_device != 0 && g_audio_started && audio_fill < g_audio_low_watermark;
    if (!audio_starved && now < target_frame_time) {
        for (;;) {
            const uint64_t wait_ticks = target_frame_time - now;
            const uint32_t wait_us = (uint32_t)((wait_ticks * 1000000) / freq);
            if (wait_us > 4000) {
                SDL_Delay((wait_us / 1000) - 2);
            } else if (wait_us > 1500) {
                SDL_Delay(1);
            } else {
                break;
            }
            now = SDL_GetPerformanceCounter();
            if (now >= target_frame_time) break;
        }
        while (SDL_GetPerformanceCounter() < target_frame_time) {
            /* spin the tail for stable pacing */
        }
        now = SDL_GetPerformanceCounter();
    }
    const uint64_t max_frame_lag = frame_ticks * 3;
    if (now > target_frame_time + max_frame_lag) {
        next_frame_time = now;
        frame_remainder = 0;
    }
    audio_stats_tick(SDL_GetTicks64());
    g_last_timing.pacing_cycles = (uint32_t)gb_frame_cycles;
    g_last_timing.pacing_ms = (double)SDL_GetTicks64() - pacing_start_ms;
}

bool gb_platform_get_smooth_lcd_transitions(void) {
    return g_smooth_lcd_transitions;
}

void gb_platform_set_smooth_lcd_transitions(bool enabled) {
    g_smooth_lcd_transitions = enabled;
}

void gb_platform_set_title(const char* title) {
    (void)title;
    if (g_window) SDL_SetWindowTitle(g_window, title);
}

void gb_platform_set_benchmark_mode(bool enabled) {
    g_benchmark_mode = enabled;
}

void gb_platform_set_launcher_return_enabled(bool enabled) {
    (void)enabled; /* no launcher on Switch; exit always quits to hbmenu */
}

GBPlatformExitAction gb_platform_get_exit_action(void) {
    return GB_PLATFORM_EXIT_QUIT;
}

bool gb_platform_set_persistence_dir(const char* path) {
    struct stat st;
    if (!path || !path[0]) {
        g_persistence_dir_override.clear();
        return true;
    }
    /* Must be an existing directory (desktop rule). On Switch this is the
     * --save-dir CLI override; the profile dir is the default. */
    if (stat(path, &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    g_persistence_dir_override = path;
    return true;
}

/* --- Desktop-only diagnostics: honest no-ops on Switch. --- */

bool gb_platform_set_input_script(const char* script) {
    /* Input scripts are a host differential-testing tool (SPEC-006 AC-006.3
     * replay runs on the host). Not supported on the device. */
    return script == NULL || *script == '\0';
}

void gb_platform_set_input_record_file(const char* path) {
    (void)path;
}

void gb_platform_set_dump_frames(const char* frames) {
    (void)frames;
}

void gb_platform_set_dump_present_frames(const char* frames) {
    (void)frames;
}

void gb_platform_set_screenshot_prefix(const char* prefix) {
    (void)prefix;
}

void gb_platform_test_inject_persistence_fault(
    GBPersistenceTestTarget target, GBPersistenceTestFault fault) {
    (void)target;
    (void)fault;
}

/* SDL_GameControllerButton value check: input_switch.h mirrors the SDL2 ABI
 * numbers so it stays SDL-free; prove the mirror here, where SDL exists. */
static_assert(SWITCH_PAD_A == (int)SDL_CONTROLLER_BUTTON_A, "pad A mismatch");
static_assert(SWITCH_PAD_B == (int)SDL_CONTROLLER_BUTTON_B, "pad B mismatch");
static_assert(SWITCH_PAD_BACK == (int)SDL_CONTROLLER_BUTTON_BACK,
              "pad BACK mismatch");
static_assert(SWITCH_PAD_START == (int)SDL_CONTROLLER_BUTTON_START,
              "pad START mismatch");
static_assert(SWITCH_PAD_DPAD_UP == (int)SDL_CONTROLLER_BUTTON_DPAD_UP,
              "pad DPAD_UP mismatch");
static_assert(SWITCH_PAD_DPAD_DOWN == (int)SDL_CONTROLLER_BUTTON_DPAD_DOWN,
              "pad DPAD_DOWN mismatch");
static_assert(SWITCH_PAD_DPAD_LEFT == (int)SDL_CONTROLLER_BUTTON_DPAD_LEFT,
              "pad DPAD_LEFT mismatch");
static_assert(SWITCH_PAD_DPAD_RIGHT == (int)SDL_CONTROLLER_BUTTON_DPAD_RIGHT,
              "pad DPAD_RIGHT mismatch");
