/**
 * @file border_sample.h
 * @brief Sample the original border from a VRAM snapshot (pure, host-testable).
 *
 * The sampler reads the game's own BG layer — the same data the PPU renders
 * — so the extension is built from the ORIGINAL border tiles, not from a
 * rasterized screenshot:
 *   - BG map select / tile-data select from LCDC (0xFF40)
 *   - visible row from SCY (scroll), columns from SCX
 *   - CGB tile attributes (palette, bank, flips) from VRAM bank 1
 *   - CGB palettes from BG palette RAM (15-bit BGR -> ARGB8888, same
 *     rounding as the runtime's framebuffer: (v*255+15)/31 per channel)
 *
 * Sampling rule: take the top visible BG row's first 20 cells, decode each
 * to (8x8 indices + palette), and detect the smallest period over
 * (tile,palette) pairs. On the title screen (frame 600, SCY=112) the row is
 * tiles 89/88 alternating with palettes [2,2,1,1] -> period 4:
 *   [(89,pal2),(88,pal2),(89,pal1),(88,pal1)]
 * If the row is not periodic (gameplay content, no frame), sampling fails
 * and the platform layer keeps the flat-panel fallback and retries later.
 * A solid row (period 1, e.g. the blank boot/logo screens) is also
 * rejected: it carries no border information and would lock in a solid
 * color instead of the real frame. The sampler never writes to VRAM and
 * never disturbs the game.
 *
 * SGB border (alternative, NOT used): the game does send SGB packets
 * (detect/send at ROM 0:130B/12C9; MLT_REQ packets at $1360/$1370; a DATA_SND
 * upload program at bank 0x1E $4000, packets $40BE-$412E; MASK_EN $4198/$41A8),
 * but the runtime implements no SGB, so the border never exists in runtime
 * state, and the CHR/PCT source ROM offsets are not pinned (a 4 KB copy to
 * VRAM $8800 exists in a bank-0 routine near 0:1239, source set by caller).
 * Next step to enable it: trace the VRAM fill for the SNES upload program
 * and read those ROM ranges at runtime, like the ROM itself. The in-game
 * frame was preferred because it is available now, verifiable, and extends
 * with the same algorithm.
 */

#ifndef TETRISDX_BORDER_SAMPLE_SWITCH_H
#define TETRISDX_BORDER_SAMPLE_SWITCH_H

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "border.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TETRISDX_BORDER_SAMPLE_CELLS 20

typedef struct SwitchVramSnapshot {
    const uint8_t *vram;           /* 0x4000 bytes: bank 0 @0, bank 1 @0x2000 */
    const uint8_t *bg_palette_ram; /* 0x40 bytes: 8 palettes x 4 colors x 2 */
    uint8_t lcdc;
    uint8_t scx;
    uint8_t scy;
} SwitchVramSnapshot;

/**
 * Decode the top visible BG row into 20 cells (8x8 indices + palette).
 * Returns false when LCD is off or inputs are bad. This is the raw row:
 * it can be blank (boot/logo), mid-update (map new, attrs old) or the
 * real frame -- the caller decides when it is stable enough to trust
 * (see SwitchBorderSampler below).
 */
static inline bool switch_border_decode_row(
    const SwitchVramSnapshot *snap, SwitchBorderCell *cells_out) {
    int map_base, attr_base, top_row;
    bool signed_tiles;
    if (!snap || !snap->vram || !snap->bg_palette_ram || !cells_out) {
        return false;
    }
    if (!(snap->lcdc & 0x80)) return false; /* LCD off: no BG to sample */
    map_base = (snap->lcdc & 0x08) ? 0x1C00 : 0x1800;
    attr_base = 0x2000 + map_base;
    signed_tiles = !(snap->lcdc & 0x10);
    top_row = (snap->scy / 8) % 32;

    for (int i = 0; i < TETRISDX_BORDER_SAMPLE_CELLS; i++) {
        int tx = ((snap->scx / 8) + i) % 32;
        int map_off = map_base + top_row * 32 + tx;
        int attr_off = attr_base + top_row * 32 + tx;
        uint8_t tile_id = snap->vram[map_off];
        uint8_t attr = snap->vram[attr_off];
        uint8_t pal = (uint8_t)(attr & 7u);
        uint8_t bank = (uint8_t)((attr >> 3) & 1u);
        bool flip_x = (attr & 0x20) != 0;
        bool flip_y = (attr & 0x40) != 0;
        int tile_off;
        const uint8_t *tile16;
        if (signed_tiles) {
            tile_off = tile_id < 128 ? 0x1000 + tile_id * 16
                                     : (tile_id - 128) * 16;
        } else {
            tile_off = tile_id * 16;
        }
        tile16 = snap->vram + (bank ? 0x2000 : 0) + tile_off;
        cells_out[i].tile_id = tile_id;
        cells_out[i].tile_addr = (uint16_t)((bank ? 0x2000 : 0) + tile_off);
        cells_out[i].flip_x = flip_x;
        cells_out[i].flip_y = flip_y;
        switch_border_decode_tile(tile16, flip_x, flip_y,
                                  cells_out[i].px);
        cells_out[i].palette_index = pal;
        for (int c = 0; c < 4; c++) {
            uint16_t v = (uint16_t)(snap->bg_palette_ram[pal * 8 + c * 2] |
                                    (snap->bg_palette_ram[pal * 8 + c * 2 + 1]
                                     << 8));
            cells_out[i].palette[c] = switch_border_cgb_color(v);
        }
    }
    return true;
}

/**
 * Sample the border motif from the top visible BG row.
 * Returns false when LCD is off, inputs are bad, or the row is not a
 * repeating border (period detection fails). On success `out` holds the
 * motif (REPEAT), the edge color (motif[0] pixel (0,0)), and is ready to
 * render. `out_cells` (optional) receives the 20 decoded row cells.
 */
static inline bool switch_border_sample_frame(
    const SwitchVramSnapshot *snap, SwitchBorderPattern *out,
    SwitchBorderCell *out_cells) {
    SwitchBorderCell cells[TETRISDX_BORDER_SAMPLE_CELLS];
    int period;
    if (!switch_border_decode_row(snap, cells)) return false;
    period = switch_border_detect_period(cells, TETRISDX_BORDER_SAMPLE_CELLS);
    /* A period-1 "motif" is a solid row, not a border: the boot/logo
     * screens are blank (period 1), and locking one in would paint the
     * side bars solid white instead of the real frame. Require a real
     * repeating pattern (>= 2 cells) and keep retrying. */
    if (period < 2 || period > TETRISDX_BORDER_MAX_MOTIF) return false;
    out->motif_len = period;
    for (int i = 0; i < period; i++) out->motif[i] = cells[i];
    out->mode = SWITCH_BORDER_REPEAT;
    out->edge_color = switch_border_tile_pixel(&out->motif[0], &out->motif[0],
                                               0, 0);
    if (out_cells) {
        for (int i = 0; i < TETRISDX_BORDER_SAMPLE_CELLS; i++)
            out_cells[i] = cells[i];
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Stability-gated sampler (pure state machine).                      */
/* ------------------------------------------------------------------ */

/** Frames the top row must stay bit-identical before it is trusted. */
#define TETRISDX_BORDER_STABLE_FRAMES 30
/** Max sampling attempts before giving up (flat-panel fallback stays). */
#define TETRISDX_BORDER_MAX_ATTEMPTS 1800

typedef struct SwitchBorderSampler {
    SwitchBorderCell prev[TETRISDX_BORDER_SAMPLE_CELLS];
    bool have_prev;
    int stable_frames;
    int calls;
} SwitchBorderSampler;

/**
 * One sampling step (call once per rendered frame).
 * Returns 1 and fills `out` when the top row has been bit-identical for
 * TETRISDX_BORDER_STABLE_FRAMES frames AND is a periodic border
 * (period >= 2); 0 to keep waiting; -1 when the attempt budget is spent
 * (caller should stop sampling and keep the flat-panel fallback).
 *
 * Why stability: the game cuts from the boot/logo screens (blank row,
 * period 1) to the title screen (checker, period 4) at frame ~595, and
 * the map and attribute writes do not land on the same frame -- the very
 * first periodic row can be a transitional mix (e.g. checker tiles with
 * stale uniform palettes, period 2, white edge). Accepting it would lock
 * in the wrong motif. Waiting for 30 structurally identical frames
 * accepts only the settled title frame.
 *
 * Stability is STRUCTURAL (tile id + palette number per cell), not
 * pixels or colors: the title screen animates its border at two levels
 * below the layout -- it rewrites the border tiles' graphics (solid <->
 * quadrant checker, on an ~8-frame step; tile 88 is all-zeros at frame
 * 600 but a checker at frame 1200) and cycles the CGB palette colors (a
 * fade over ~300 frames). Neither pixels nor colors are stable, so they
 * cannot gate acceptance. What IS stable from the cut on is the BG map
 * layout itself (tile ids [89,88], palettes [2,2,1,1], identical at
 * frames 600/900/1200). Colors and tile graphics are animation state,
 * synced live by the platform (atlas rebuild on VRAM/palette change).
 */
static inline int switch_border_sampler_step(SwitchBorderSampler *s,
                                             const SwitchVramSnapshot *snap,
                                             SwitchBorderPattern *out) {
    SwitchBorderCell cells[TETRISDX_BORDER_SAMPLE_CELLS];
    bool same = false;
    if (!s || !snap || !out) return -1;
    if (++s->calls > TETRISDX_BORDER_MAX_ATTEMPTS) return -1;
    if (!switch_border_decode_row(snap, cells)) {
        s->have_prev = false;
        s->stable_frames = 0;
        return 0;
    }
    if (s->have_prev) {
        same = true;
        for (int i = 0; i < TETRISDX_BORDER_SAMPLE_CELLS; i++) {
            if (!switch_border_cells_struct_equal(&cells[i], &s->prev[i])) {
                same = false;
                break;
            }
        }
    }
    if (same) {
        s->stable_frames++;
    } else {
        s->stable_frames = 0;
    }
    memcpy(s->prev, cells, sizeof(cells));
    s->have_prev = true;
    if (s->stable_frames < TETRISDX_BORDER_STABLE_FRAMES) return 0;
    return switch_border_sample_frame(snap, out, NULL) ? 1 : 0;
}

#ifdef __cplusplus
}
#endif

#endif /* TETRISDX_BORDER_SAMPLE_SWITCH_H */
