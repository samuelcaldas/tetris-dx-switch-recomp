/**
 * @file border.h
 * @brief Procedural border extension (SPEC-004 AC-004.12..15).
 *
 * The original game already draws a border: the title screen's BG map has
 * a checkered frame (top row, bottom rows, edge columns) made of 8x8 tiles
 * with CGB palettes. Instead of inventing new side art, this module
 * EXTENDS that original border procedurally to fill the widescreen side
 * bars, responsively at 1280x720 and 1920x1080.
 *
 * Source (verified against the real run, see border_sample.h and
 * tests/evidence/2026-12-06-vram-title-600.json, frame 600):
 *   - top visible BG row: tiles 89/88 alternating, palettes [2,2,1,1]
 *     repeating -> motif of 4 cells [(89,pal2),(88,pal2),(89,pal1),(88,pal1)]
 *   - the framebuffer re-rendered from those indices matches the real
 *     title framebuffer 0/1280 px on the top row (and 0/23040 on the whole
 *     frame vs the VRAM dump) -- index rendering is exact.
 *
 * Rendering is ALWAYS from tile indices, never from a rasterized bitmap:
 * each pixel of a tile becomes a (tile_px/8) x (tile_px/8) solid block
 * (nearest / recalculated per index) with the CGB palette color. No blur,
 * no interpolation, no stretch: tile_px is uniform (game scale * 8).
 *
 * 2D tiling rule (verified against the real frame, map rows 14 and 31:
 * 0 mismatches over all 20 columns each):
 *   tile(col,row) = motif[(col + row) % N].tile   (diagonal phase: checker)
 *   pal (col,row) = motif[col % N].palette        (column-aligned palettes)
 * REPEAT tiles the motif; MIRROR alternates the motif direction each
 * repetition (triangle wave), which hides seams on asymmetric motifs.
 *
 * Whole tiles only, no cut tiles: the bar is filled with
 * floor(bar_w / tile_px) whole tiles; the remainder (< 1 tile) is a solid
 * strip in the edge color (the color of the motif's outermost pixel),
 * anchored at the screen's outer edge. Same vertically (remainder at the
 * bottom). The bar is therefore always fully painted to the screen edge:
 * no gap, no cut tile, no stretch.
 *
 * All functions here are pure (no globals, no malloc, no I/O).
 */

#ifndef TETRISDX_BORDER_SWITCH_H
#define TETRISDX_BORDER_SWITCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "presentation.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TETRISDX_BORDER_TILE_PX 8
#define TETRISDX_BORDER_MAX_MOTIF 8

typedef struct SwitchBorderCell {
    /* Stable identity (what the motif IS -- the BG map layout): */
    uint8_t tile_id;      /* VRAM tile number from the BG map */
    uint8_t palette_index; /* CGB palette number 0..7 (attr & 7) */
    /* How to find the tile's current graphics in VRAM: */
    uint16_t tile_addr;   /* VRAM offset of the 16 tile bytes (bank incl.) */
    bool flip_x;
    bool flip_y;
    /* Last decoded state (animation state -- NOT identity): */
    uint8_t px[TETRISDX_BORDER_TILE_PX][TETRISDX_BORDER_TILE_PX];
    uint32_t palette[4]; /* ARGB8888, 0xFFRRGGBB (colors at sample time) */
} SwitchBorderCell;

typedef enum SwitchBorderMode {
    SWITCH_BORDER_REPEAT = 0,
    SWITCH_BORDER_MIRROR = 1
} SwitchBorderMode;

typedef struct SwitchBorderPattern {
    SwitchBorderCell motif[TETRISDX_BORDER_MAX_MOTIF];
    int motif_len; /* 1..TETRISDX_BORDER_MAX_MOTIF */
    SwitchBorderMode mode;
    uint32_t edge_color; /* ARGB8888 for remainder strips */
} SwitchBorderPattern;

typedef struct SwitchBorderLayout {
    int tile_px;    /* output px per tile = game scale * 8 */
    int cols;       /* whole tiles across the bar width */
    int rem_px;     /* horizontal remainder (< tile_px), edge-color strip */
    int rows;       /* whole tile rows down the bar height */
    int rem_bottom_px; /* vertical remainder (< tile_px), edge-color strip */
} SwitchBorderLayout;

/** Structural equality of two cells: tile id + palette INDEX.
 * The game's border is ANIMATED at two levels below the layout: it
 * rewrites the border tiles' graphics (solid <-> quadrant checker, on
 * an ~8-frame step) and cycles the CGB palette colors (a fade over
 * ~300 frames). Neither the pixel data nor the colors are stable, so
 * they cannot be part of the motif's identity. What IS stable is the BG
 * map layout -- which tile, which palette number -- verified identical
 * at frames 600/900/1200. The motif's identity is therefore
 * (tile_id, palette_index); pixel data and colors are animation state,
 * resolved live from VRAM/palette RAM when the atlas is built. */
static inline bool switch_border_cells_struct_equal(
    const SwitchBorderCell *a, const SwitchBorderCell *b) {
    return a->tile_id == b->tile_id &&
           a->palette_index == b->palette_index;
}

/** 15-bit BGR (CGB palette RAM) -> ARGB8888. Same rounding as the
 * runtime's framebuffer: (v*255+15)/31 per channel (verified 0/1280 px
 * on the title screen's top row). */
static inline uint32_t switch_border_cgb_color(uint16_t v) {
    uint32_t r = (uint32_t)(v & 31u);
    uint32_t g = (uint32_t)((v >> 5) & 31u);
    uint32_t b = (uint32_t)((v >> 10) & 31u);
    r = (r * 255u + 15u) / 31u;
    g = (g * 255u + 15u) / 31u;
    b = (b * 255u + 15u) / 31u;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

/** Decode one 2bpp tile (16 bytes) into 8x8 indices, applying CGB flips. */
static inline void switch_border_decode_tile(const uint8_t *tile16,
                                             bool flip_x, bool flip_y,
                                             uint8_t out[8][8]) {
    for (int y = 0; y < 8; y++) {
        int sy = flip_y ? 7 - y : y;
        uint8_t lo = tile16[sy * 2];
        uint8_t hi = tile16[sy * 2 + 1];
        for (int x = 0; x < 8; x++) {
            int sx = flip_x ? x : 7 - x;
            out[y][x] = (uint8_t)(((hi >> sx) & 1) * 2 + ((lo >> sx) & 1));
        }
    }
}

/** Smallest period p (1..n) with cells[i] == cells[i % p] for all i, else 0.
 * Comparison is structural (tile id + palette index, not pixels/colors). */
int switch_border_detect_period(const SwitchBorderCell *cells, int n);

/** Mirror (triangle-wave) index: 0..n-1, n-1..0, 0..n-1, ... */
static inline int switch_border_mirror_index(int k, int n) {
    int period;
    int m;
    if (n <= 1) return 0;
    period = 2 * n;
    m = k % period;
    if (m < 0) m += period;
    return m < n ? m : period - 1 - m;
}

/**
 * Cell (tile + palette) at grid position (col, row) of the extension.
 * REPEAT: tile = motif[(col+row) % N], palette = motif[col % N].
 * MIRROR: same, with mirror_index() applied to both phases.
 */
static inline void switch_border_cell_at(const SwitchBorderPattern *pat,
                                         int col, int row,
                                         const SwitchBorderCell **tile_cell,
                                         const SwitchBorderCell **pal_cell) {
    int ti, pi;
    if (!pat || pat->motif_len < 1) {
        *tile_cell = NULL;
        *pal_cell = NULL;
        return;
    }
    if (pat->mode == SWITCH_BORDER_MIRROR) {
        ti = switch_border_mirror_index(col + row, pat->motif_len);
        pi = switch_border_mirror_index(col, pat->motif_len);
    } else {
        ti = (col + row) % pat->motif_len;
        if (ti < 0) ti += pat->motif_len;
        pi = col % pat->motif_len;
        if (pi < 0) pi += pat->motif_len;
    }
    *tile_cell = &pat->motif[ti];
    *pal_cell = &pat->motif[pi];
}

/** Layout of the tile extension inside one side bar. */
SwitchBorderLayout switch_border_layout(int screen_w, int screen_h,
                                        SwitchDisplayMode mode);

/**
 * Render one side bar into an RGBA32 framebuffer (fb_w x fb_h).
 * `anchor_right`: tiles are anchored to the bar's right (inner) edge and
 * the remainder strip goes to the left (screen edge); otherwise tiles
 * start at the bar's left edge and the remainder goes right.
 * The bar rect must be inside the framebuffer. Writes only inside it.
 */
void switch_border_render_bar(const SwitchBorderPattern *pat,
                              SwitchRect bar, int tile_px, bool anchor_right,
                              uint32_t *fb, int fb_w, int fb_h);

/** Pixel color of one tile pixel: palette[index]. */
static inline uint32_t switch_border_tile_pixel(
    const SwitchBorderCell *tile_cell, const SwitchBorderCell *pal_cell,
    int px, int py) {
    if (!tile_cell || !pal_cell) return 0xFF000000u;
    return pal_cell->palette[tile_cell->px[py][px] & 3u];
}

/**
 * Build the motif atlas pixels from the pattern + CURRENT VRAM and palette
 * RAM. The atlas is (motif_len * motif_len) cells of 8x8 px, one row tall:
 * cell (tile_idx, pal_idx) sits at x = (tile_idx*N + pal_idx)*8. Tile
 * graphics are decoded fresh from VRAM (via each cell's tile_addr +
 * flips) and colors from palette RAM (via palette_index), so the atlas
 * can be rebuilt whenever the game's tile graphics or palettes animate,
 * without re-sampling the motif. `pixels_out` must hold
 * (N*N*8) * 8 uint32_t. `atlas_w` is N*N*8 (returned by the helper).
 */
int switch_border_atlas_width(const SwitchBorderPattern *pat);
void switch_border_build_atlas(const SwitchBorderPattern *pat,
                               const uint8_t *vram,
                               const uint8_t *bg_palette_ram,
                               uint32_t *pixels_out);

/** Edge color of the pattern with LIVE VRAM/palette RAM: the color of
 * motif[0] pixel (0,0). Used for the remainder strips. */
uint32_t switch_border_pattern_edge_color(const SwitchBorderPattern *pat,
                                         const uint8_t *vram,
                                         const uint8_t *bg_palette_ram);

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_BORDER_SWITCH_H */
