/**
 * @file border.c
 * @brief Procedural border extension: layout + index-based rendering.
 * See border.h for the design and the verified tiling rule.
 */

#include "border.h"

#include <string.h>

static bool border_cells_equal(const SwitchBorderCell *a,
                               const SwitchBorderCell *b) {
    return switch_border_cells_struct_equal(a, b);
}

int switch_border_detect_period(const SwitchBorderCell *cells, int n) {
    int p, i;
    if (!cells || n < 1) return 0;
    for (p = 1; p <= n; p++) {
        bool ok = true;
        for (i = 0; i < n; i++) {
            if (!border_cells_equal(&cells[i], &cells[i % p])) {
                ok = false;
                break;
            }
        }
        if (ok) return p;
    }
    return 0;
}

int switch_border_atlas_width(const SwitchBorderPattern *pat) {
    if (!pat || pat->motif_len < 1) return 0;
    return pat->motif_len * pat->motif_len * TETRISDX_BORDER_TILE_PX;
}

void switch_border_build_atlas(const SwitchBorderPattern *pat,
                               const uint8_t *vram,
                               const uint8_t *bg_palette_ram,
                               uint32_t *pixels_out) {
    int n, atlas_w, t, p, y, x;
    if (!pat || pat->motif_len < 1 || !vram || !bg_palette_ram ||
        !pixels_out) {
        return;
    }
    n = pat->motif_len;
    atlas_w = switch_border_atlas_width(pat);
    for (t = 0; t < n; t++) {
        uint8_t tile_px[TETRISDX_BORDER_TILE_PX][TETRISDX_BORDER_TILE_PX];
        switch_border_decode_tile(vram + pat->motif[t].tile_addr,
                                  pat->motif[t].flip_x,
                                  pat->motif[t].flip_y, tile_px);
        for (p = 0; p < n; p++) {
            uint8_t pal_idx = pat->motif[p].palette_index;
            for (y = 0; y < TETRISDX_BORDER_TILE_PX; y++) {
                for (x = 0; x < TETRISDX_BORDER_TILE_PX; x++) {
                    uint8_t idx = tile_px[y][x] & 3u;
                    uint16_t v = (uint16_t)(
                        bg_palette_ram[pal_idx * 8 + idx * 2] |
                        (bg_palette_ram[pal_idx * 8 + idx * 2 + 1] << 8));
                    pixels_out[y * atlas_w + (t * n + p) *
                                   TETRISDX_BORDER_TILE_PX +
                               x] = switch_border_cgb_color(v);
                }
            }
        }
    }
}

uint32_t switch_border_pattern_edge_color(const SwitchBorderPattern *pat,
                                         const uint8_t *vram,
                                         const uint8_t *bg_palette_ram) {
    uint8_t tile_px[TETRISDX_BORDER_TILE_PX][TETRISDX_BORDER_TILE_PX];
    uint8_t idx;
    uint16_t v;
    if (!pat || pat->motif_len < 1 || !vram || !bg_palette_ram) {
        return 0xFF000000u;
    }
    switch_border_decode_tile(vram + pat->motif[0].tile_addr,
                              pat->motif[0].flip_x,
                              pat->motif[0].flip_y, tile_px);
    idx = tile_px[0][0] & 3u;
    v = (uint16_t)(bg_palette_ram[pat->motif[0].palette_index * 8 +
                                  idx * 2] |
                   (bg_palette_ram[pat->motif[0].palette_index * 8 +
                                   idx * 2 + 1]
                    << 8));
    return switch_border_cgb_color(v);
}

SwitchBorderLayout switch_border_layout(int screen_w, int screen_h,
                                        SwitchDisplayMode mode) {
    SwitchBorderLayout layout;
    SwitchWidescreenLayout wl;
    int bar_w;
    if (screen_w < 1) screen_w = TETRISDX_SWITCH_HANDHELD_WIDTH;
    if (screen_h < 1) screen_h = TETRISDX_SWITCH_HANDHELD_HEIGHT;
    wl = switch_widescreen_layout(screen_w, screen_h, mode);
    layout.tile_px = wl.scale * TETRISDX_BORDER_TILE_PX;
    bar_w = wl.bar_left_w > wl.bar_right_w ? wl.bar_left_w : wl.bar_right_w;
    if (bar_w < 1) bar_w = 0;
    layout.cols = layout.tile_px > 0 ? bar_w / layout.tile_px : 0;
    layout.rem_px =
        layout.tile_px > 0 ? bar_w - layout.cols * layout.tile_px : 0;
    layout.rows = layout.tile_px > 0 ? screen_h / layout.tile_px : 0;
    layout.rem_bottom_px = layout.tile_px > 0
                               ? screen_h - layout.rows * layout.tile_px
                               : 0;
    return layout;
}

void switch_border_render_bar(const SwitchBorderPattern *pat,
                              SwitchRect bar, int tile_px, bool anchor_right,
                              uint32_t *fb, int fb_w, int fb_h) {
    int scale, cols, rows, rem_px, rem_bottom_px;
    int x0, y0;
    int r, c, py, px;
    if (!pat || pat->motif_len < 1 || tile_px < TETRISDX_BORDER_TILE_PX ||
        (tile_px % TETRISDX_BORDER_TILE_PX) != 0 || !fb || fb_w < 1 ||
        fb_h < 1) {
        return;
    }
    if (bar.w < 1 || bar.h < 1 || bar.x < 0 || bar.y < 0 ||
        bar.x + bar.w > fb_w || bar.y + bar.h > fb_h) {
        return;
    }
    scale = tile_px / TETRISDX_BORDER_TILE_PX;
    cols = bar.w / tile_px;
    rem_px = bar.w - cols * tile_px;
    rows = bar.h / tile_px;
    rem_bottom_px = bar.h - rows * tile_px;
    /* Tiles anchored to the inner edge (next to the game); the remainder
     * strip goes to the screen's outer edge. */
    x0 = anchor_right ? bar.x + rem_px : bar.x;
    y0 = bar.y;

    /* Remainder strips (edge color): outer horizontal edge + bottom. */
    for (r = 0; r < bar.h; r++) {
        int y = bar.y + r;
        int x_start, x_end;
        if (anchor_right) {
            x_start = bar.x;
            x_end = bar.x + rem_px;
        } else {
            x_start = bar.x + cols * tile_px;
            x_end = bar.x + bar.w;
        }
        for (int x = x_start; x < x_end; x++) fb[y * fb_w + x] = pat->edge_color;
    }
    for (r = 0; r < rem_bottom_px; r++) {
        int y = bar.y + rows * tile_px + r;
        for (int x = bar.x; x < bar.x + bar.w; x++)
            fb[y * fb_w + x] = pat->edge_color;
    }

    /* Whole tiles, rendered from indices: each tile pixel becomes a
     * scale x scale solid block (nearest, no interpolation). */
    for (r = 0; r < rows; r++) {
        for (c = 0; c < cols; c++) {
            const SwitchBorderCell *tile_cell;
            const SwitchBorderCell *pal_cell;
            switch_border_cell_at(pat, c, r, &tile_cell, &pal_cell);
            if (!tile_cell || !pal_cell) continue;
            for (py = 0; py < TETRISDX_BORDER_TILE_PX; py++) {
                for (px = 0; px < TETRISDX_BORDER_TILE_PX; px++) {
                    uint32_t color = switch_border_tile_pixel(
                        tile_cell, pal_cell, px, py);
                    int bx = x0 + c * tile_px + px * scale;
                    int by = y0 + r * tile_px + py * scale;
                    for (int dy = 0; dy < scale; dy++) {
                        for (int dx = 0; dx < scale; dx++) {
                            fb[(by + dy) * fb_w + (bx + dx)] = color;
                        }
                    }
                }
            }
        }
    }
}
