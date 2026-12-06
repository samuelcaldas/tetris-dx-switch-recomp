"""SPEC-004 — Procedural border extension (AC-004.12..15).

Host tests (no Switch, no ROM): compile a small C harness against the pure
headers in src/switch/ (border.h, border_sample.h) and assert:

  AC-004.12 source: the motif comes from the ORIGINAL border -- the game's
            own BG map at the title screen (VRAM snapshot in
            tests/evidence/2026-12-06-vram-title-600.json, frame 600).
            Expected motif: tiles 89/88 alternating, palettes [2,2,1,1],
            period 4. The SGB border is the documented alternative (see
            border_sample.h); it is NOT used.
  AC-004.13 index rendering: tiles render from 2bpp indices + CGB palette,
            each tile pixel a (scale x scale) solid block (nearest, no
            blur, no interpolation). The re-render matches the real title
            framebuffer pixel-for-pixel (checked via the VRAM dump).
  AC-004.14 extension: whole tiles only (no cut tile), no stretch, bar
            filled to the screen edge (no gap); remainder < 1 tile is a
            solid edge-color strip. REPEAT and MIRROR modes.
  AC-004.15 responsive: layout recomputed per resolution; a dock<->handheld
            switch re-lays out with no state carried (identical re-renders).

The C harness is embedded here; the VRAM snapshot is read from the evidence
JSON and written into a generated header in a temp dir. The Python side is
the independent oracle: it recomputes the expected presentation image from
the motif + layout rules and compares pixel-by-pixel with the harness PPMs.
"""
import json
import pathlib
import subprocess
import tempfile
import unittest

from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC_SWITCH = ROOT / "src" / "switch"
VRAM_EVIDENCE = ROOT / "tests" / "evidence" / "2026-12-06-vram-title-600.json"

HARNESS_C = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "border.h"
#include "border_sample.h"
#include "pattern_gen.h"

/* Write an RGBA buffer as a binary P6 PPM (RGB, alpha dropped). */
static void write_ppm(const char *path, const uint32_t *fb, int w, int h) {
    FILE *f = fopen(path, "wb");
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        uint32_t c = fb[i];
        uint8_t rgb[3] = {(uint8_t)((c >> 16) & 0xFF),
                          (uint8_t)((c >> 8) & 0xFF),
                          (uint8_t)(c & 0xFF)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* Full presentation: black everywhere, tile extension in both side bars. */
static void render_presentation(SwitchBorderPattern *pat, int sw, int sh,
                                SwitchDisplayMode mode, uint32_t *fb) {
    SwitchWidescreenLayout wl = switch_widescreen_layout(sw, sh, mode);
    SwitchBorderLayout bl = switch_border_layout(sw, sh, mode);
    SwitchRect left = {0, 0, wl.bar_left_w, sh};
    SwitchRect right = {wl.x + wl.w, 0, wl.bar_right_w, sh};
    for (int i = 0; i < sw * sh; i++) fb[i] = 0xFF000000u;
    switch_border_render_bar(pat, left, bl.tile_px, true, fb, sw, sh);
    switch_border_render_bar(pat, right, bl.tile_px, false, fb, sw, sh);
}

int main(int argc, char **argv) {
    (void)argc;
    SwitchVramSnapshot snap = {GEN_VRAM, GEN_BG_PAL, GEN_LCDC, GEN_SCX,
                               GEN_SCY};
    SwitchBorderPattern pat;
    SwitchBorderCell cells[TETRISDX_BORDER_SAMPLE_CELLS];
    bool ok;
    printf("{\n");

    /* 1. Sampler on the real title-screen VRAM. */
    ok = switch_border_sample_frame(&snap, &pat, cells);
    printf("  \"sampler_ok\": %d,\n", ok ? 1 : 0);
    printf("  \"motif_len\": %d,\n", ok ? pat.motif_len : 0);
    printf("  \"edge_color\": %u,\n", ok ? pat.edge_color : 0);
    printf("  \"mode\": %d,\n", ok ? (int)pat.mode : -1);
    /* The 20 decoded row cells must be the alternating 89/88 + [2,2,1,1]
     * pattern: report the tile ids and palette indices for Python. */
    printf("  \"row_tiles\": [");
    for (int i = 0; i < TETRISDX_BORDER_SAMPLE_CELLS; i++) {
        /* recover the tile id by matching the solid index: tile 88 is all
         * 0s, tile 89 is all 2s; report the first pixel index instead. */
        printf("%s%d", i ? ", " : "", cells[i].px[0][0]);
    }
    printf("],\n");

    /* 2. Sampler rejection: LCD off, and a non-periodic map. */
    {
        SwitchVramSnapshot off = snap;
        off.lcdc = 0x43;
        printf("  \"sampler_lcd_off\": %d,\n",
               switch_border_sample_frame(&off, &pat, NULL) ? 0 : 1);
    }
    {
        static uint8_t rand_vram[0x4000];
        static uint8_t rand_pal[0x40];
        SwitchVramSnapshot rnd = {rand_vram, rand_pal, 0xC3, 0, 0};
        SwitchBorderPattern p2;
        memcpy(rand_vram, GEN_VRAM, sizeof(rand_vram));
        memcpy(rand_pal, GEN_BG_PAL, sizeof(rand_pal));
        /* Distinct tile ids 0..19 in the top row AND distinct tile data
         * for each id: no period can exist (deterministic, not luck). */
        for (int i = 0; i < 20; i++) {
            rand_vram[0x1800 + i] = (uint8_t)i;
            for (int k = 0; k < 16; k++)
                rand_vram[0x1000 + i * 16 + k] = (uint8_t)(i * 16 + k);
        }
        printf("  \"sampler_nonperiodic\": %d,\n",
               switch_border_sample_frame(&rnd, &p2, NULL) ? 0 : 1);
    }
    {
        /* Solid row (boot/logo screens): period 1 must be rejected, or
         * the sampler would lock in a solid color instead of the frame. */
        static uint8_t blank_vram[0x4000];
        static uint8_t blank_pal[0x40];
        SwitchVramSnapshot blank = {blank_vram, blank_pal, 0xC3, 0, 0};
        SwitchBorderPattern p3;
        memset(blank_vram, 0, sizeof(blank_vram));
        memcpy(blank_pal, GEN_BG_PAL, sizeof(blank_pal));
        printf("  \"sampler_solid_rejected\": %d,\n",
               switch_border_sample_frame(&blank, &p3, NULL) ? 0 : 1);
    }

    /* 2b. Stability-gated sampler: the real title VRAM, fed 40 times,
     * is accepted only after 30 identical frames; alternating snapshots
     * are never accepted; a solid row never becomes ready. */
    {
        SwitchBorderSampler st;
        SwitchBorderPattern p4;
        int accepted_at = 0;
        int r = 0;
        memset(&st, 0, sizeof(st));
        for (int i = 0; i < 40; i++) {
            r = switch_border_sampler_step(&st, &snap, &p4);
            if (r == 1) { accepted_at = i + 1; break; }
        }
        printf("  \"stability_accepted_at\": %d,\n", accepted_at);
        printf("  \"stability_motif_len\": %d,\n",
               accepted_at ? p4.motif_len : 0);
        printf("  \"stability_edge\": %u,\n", accepted_at ? p4.edge_color : 0);
    }
    {
        SwitchBorderSampler st;
        SwitchBorderPattern p4;
        SwitchVramSnapshot blank = {0};
        static uint8_t blank_vram[0x4000];
        static uint8_t blank_pal[0x40];
        int ever = 0;
        blank.vram = blank_vram;
        blank.bg_palette_ram = blank_pal;
        blank.lcdc = 0xC3;
        memset(blank_vram, 0, sizeof(blank_vram));
        memcpy(blank_pal, GEN_BG_PAL, sizeof(blank_pal));
        memset(&st, 0, sizeof(st));
        for (int i = 0; i < 40; i++) {
            int r = switch_border_sampler_step(&st, &blank, &p4);
            if (r == 1) ever = 1;
            /* alternate with the real snapshot every other call: the
             * row is never stable, so nothing may be accepted. */
            r = switch_border_sampler_step(&st, &snap, &p4);
            if (r == 1) ever = 1;
        }
        printf("  \"stability_alternating_accepted\": %d,\n", ever);
    }

    /* 2c. Palette animation must NOT block acceptance: same structure,
     * colors rotating every call (like the title screen's palette
     * animation) -- still accepted after 30 structurally stable frames. */
    {
        SwitchBorderSampler st;
        SwitchBorderPattern p5;
        int accepted_at = 0;
        memset(&st, 0, sizeof(st));
        for (int i = 0; i < 40; i++) {
            static uint8_t anim_pal[0x40];
            SwitchVramSnapshot anim = {GEN_VRAM, anim_pal, GEN_LCDC,
                                       GEN_SCX, GEN_SCY};
            int r;
            for (int k = 0; k < 0x40; k++)
                anim_pal[k] = GEN_BG_PAL[(k + i) % 0x40];
            r = switch_border_sampler_step(&st, &anim, &p5);
            if (r == 1) { accepted_at = i + 1; break; }
        }
        printf("  \"stability_pal_anim_accepted_at\": %d,\n", accepted_at);
        printf("  \"stability_pal_anim_motif_len\": %d,\n",
               accepted_at ? p5.motif_len : 0);
    }

    /* 2e. Tile-graphics animation must NOT block acceptance: the game
     * rewrites the border tiles (solid <-> quadrant checker) while the
     * map layout stays identical -- still accepted after 30 frames. */
    {
        SwitchBorderSampler st;
        SwitchBorderPattern p7;
        int accepted_at = 0;
        static uint8_t anim_vram[0x4000];
        memset(&st, 0, sizeof(st));
        memcpy(anim_vram, GEN_VRAM, sizeof(anim_vram));
        for (int i = 0; i < 40; i++) {
            SwitchVramSnapshot anim = {anim_vram, GEN_BG_PAL, GEN_LCDC,
                                       GEN_SCX, GEN_SCY};
            int r;
            /* Alternate tile 88/89 graphics (signed $8800 base, tiles
             * 88/89 live at 0x1000 + tid*16): solid one call, quadrant
             * checker the next. */
            for (int k = 0; k < 16; k++) {
                anim_vram[0x1000 + 88 * 16 + k] =
                    (i & 1) ? (uint8_t)((k & 1) ? 0x0F : 0x00) : 0x00;
                anim_vram[0x1000 + 89 * 16 + k] =
                    (i & 1) ? (uint8_t)((k & 1) ? 0xF0 : 0x00)
                            : (uint8_t)((k & 1) ? 0xFF : 0x00);
            }
            r = switch_border_sampler_step(&st, &anim, &p7);
            if (r == 1) { accepted_at = i + 1; break; }
        }
        printf("  \"stability_tile_anim_accepted_at\": %d,\n", accepted_at);
        printf("  \"stability_tile_anim_motif_len\": %d,\n",
               accepted_at ? p7.motif_len : 0);
    }

    /* 2d. Atlas builder: colors come from palette RAM, so a palette
     * change rebuilds the pixels without re-sampling the motif. */
    {
        SwitchBorderPattern p6;
        static uint8_t pal_b[0x40];
        static uint32_t px_a[512 * 8];
        static uint32_t px_b[512 * 8];
        int w;
        memcpy(pal_b, GEN_BG_PAL, sizeof(pal_b));
        pal_b[2 * 8 + 2 * 2] = 0x00;     /* pal 2, color 2, low byte */
        pal_b[2 * 8 + 2 * 2 + 1] = 0x00; /* pal 2, color 2, high byte */
        switch_border_sample_frame(&snap, &p6, NULL);
        w = switch_border_atlas_width(&p6);
        switch_border_build_atlas(&p6, GEN_VRAM, GEN_BG_PAL, px_a);
        switch_border_build_atlas(&p6, GEN_VRAM, pal_b, px_b);
        printf("  \"atlas_width\": %d,\n", w);
        /* cell (0,0) pixel (0,0): tile 89 solid idx 2, palette 2. */
        printf("  \"atlas_px_a\": %u,\n", px_a[0]);
        printf("  \"atlas_px_b\": %u,\n", px_b[0]);
        /* cell (0,2) pixel (0,0): same tile, palette 1 -- untouched. */
        printf("  \"atlas_same_elsewhere\": %d,\n",
               px_a[16] == px_b[16] ? 1 : 0);
    }
    {
        SwitchBorderCell c[8];
        memset(c, 0, sizeof(c));
        /* alt2: tile ids and palette indices alternate 0,1. */
        for (int i = 0; i < 8; i++) {
            c[i].tile_id = (uint8_t)(i % 2);
            c[i].palette_index = (uint8_t)(i % 2);
            c[i].px[0][0] = (uint8_t)(i % 2);
            c[i].palette[0] = 0xFF000000u + (uint32_t)(i % 2);
        }
        printf("  \"period_alt2\": %d,\n",
               switch_border_detect_period(c, 8));
        for (int i = 0; i < 8; i++) {
            c[i].tile_id = 0;
            c[i].palette_index = 0;
            c[i].px[0][0] = 0;
            c[i].palette[0] = 0xFF000000u;
        }
        printf("  \"period_solid\": %d,\n",
               switch_border_detect_period(c, 8));
        /* Structural period: same tile + same palette INDEX, but different
         * pixels and baked colors (tile-graphics + palette animation) --
         * still period 1: identity is (tile id, palette index) only. */
        for (int i = 0; i < 8; i++) {
            c[i].tile_id = 5;
            c[i].palette_index = 3;
            c[i].px[0][0] = (uint8_t)(i % 2);
            c[i].palette[0] = 0xFF000000u + (uint32_t)i;
        }
        printf("  \"period_struct_same\": %d,\n",
               switch_border_detect_period(c, 8));
    }

    /* 4. Render both resolutions with the sampled pattern. */
    if (ok) {
        static uint32_t fb1080[1920 * 1080];
        static uint32_t fb720[1280 * 720];
        SwitchBorderLayout bl1080 =
            switch_border_layout(1920, 1080, SWITCH_DISPLAY_WIDESCREEN);
        SwitchBorderLayout bl720 =
            switch_border_layout(1280, 720, SWITCH_DISPLAY_WIDESCREEN);
        render_presentation(&pat, 1920, 1080, SWITCH_DISPLAY_WIDESCREEN,
                            fb1080);
        render_presentation(&pat, 1280, 720, SWITCH_DISPLAY_WIDESCREEN,
                            fb720);
        write_ppm(argv[1], fb1080, 1920, 1080);
        write_ppm(argv[2], fb720, 1280, 720);
        printf("  \"layout_1080\": {\"tile_px\": %d, \"cols\": %d,"
               " \"rem_px\": %d, \"rows\": %d, \"rem_bottom_px\": %d},\n",
               bl1080.tile_px, bl1080.cols, bl1080.rem_px, bl1080.rows,
               bl1080.rem_bottom_px);
        printf("  \"layout_720\": {\"tile_px\": %d, \"cols\": %d,"
               " \"rem_px\": %d, \"rows\": %d, \"rem_bottom_px\": %d},\n",
               bl720.tile_px, bl720.cols, bl720.rem_px, bl720.rows,
               bl720.rem_bottom_px);
        /* Mode-switch re-layout: render 720 -> 1080 -> 720 again; the
         * second 720 render must be identical to the first (no state). */
        {
            static uint32_t fb720b[1280 * 720];
            render_presentation(&pat, 1280, 720, SWITCH_DISPLAY_WIDESCREEN,
                                fb720b);
            printf("  \"relayout_720_identical\": %d,\n",
                   memcmp(fb720, fb720b, sizeof(fb720)) == 0 ? 1 : 0);
        }
    }

    /* 5. MIRROR mode on a synthetic asymmetric pattern (diagonal tile). */
    {
        SwitchBorderPattern mp;
        static uint32_t mfb[32 * 16];
        SwitchRect bar = {0, 0, 32, 16};
        memset(&mp, 0, sizeof(mp));
        mp.motif_len = 2;
        mp.mode = SWITCH_BORDER_MIRROR;
        mp.edge_color = 0xFF000000u;
        /* cell 0: left column = index 1; cell 1: top row = index 2. */
        for (int y = 0; y < 8; y++)
            for (int x = 0; x < 8; x++) {
                mp.motif[0].px[y][x] = (uint8_t)(x == 0 ? 1 : 0);
                mp.motif[1].px[y][x] = (uint8_t)(y == 0 ? 2 : 0);
            }
        for (int c = 0; c < 4; c++) {
            mp.motif[0].palette[c] = 0xFF000000u;
            mp.motif[1].palette[c] = 0xFF000000u;
        }
        mp.motif[0].palette[1] = 0xFFFF0000u; /* red */
        mp.motif[1].palette[2] = 0xFF00FF00u; /* green */
        for (int i = 0; i < 32 * 16; i++) mfb[i] = 0xFF000000u;
        switch_border_render_bar(&mp, bar, 8, false, mfb, 32, 16);
        write_ppm(argv[3], mfb, 32, 16);
    }
    printf("  \"done\": 1\n}\n");
    return 0;
}
"""


def _c_array(name, data, ctype="uint8_t"):
    lines = []
    for i in range(0, len(data), 24):
        lines.append("    " + ", ".join(str(b) for b in data[i:i + 24]) + ",")
    return (f"static const {ctype} {name}[] = {{\n"
            + "\n".join(lines) + "\n};\n")


def _run_harness():
    ev = json.loads(VRAM_EVIDENCE.read_text(encoding="utf-8"))
    tmp = tempfile.mkdtemp(prefix="tdx-border-")
    tmpdir = pathlib.Path(tmp)
    gen = tmpdir / "pattern_gen.h"
    gen.write_text(
        _c_array("GEN_VRAM", ev["vram"])
        + _c_array("GEN_BG_PAL", ev["bg_palette_ram"])
        + f"static const uint8_t GEN_LCDC = {ev['lcdc']};\n"
        + f"static const uint8_t GEN_SCX = {ev['scx']};\n"
        + f"static const uint8_t GEN_SCY = {ev['scy']};\n",
        encoding="utf-8")
    src = tmpdir / "harness.c"
    exe = tmpdir / "harness"
    src.write_text(HARNESS_C, encoding="utf-8")
    ppm1080 = tmpdir / "border-1080p.ppm"
    ppm720 = tmpdir / "border-720p.ppm"
    ppm_mirror = tmpdir / "mirror.ppm"
    cc = subprocess.run(
        ["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
         "-I", str(SRC_SWITCH), "-I", str(tmpdir), str(src),
         str(SRC_SWITCH / "border.c"),
         str(SRC_SWITCH / "widescreen.c"), "-o", str(exe)],
        capture_output=True, text=True)
    if cc.returncode != 0:
        raise AssertionError(f"harness compile failed:\n{cc.stderr}")
    run = subprocess.run(
        [str(exe), str(ppm1080), str(ppm720), str(ppm_mirror)],
        capture_output=True, text=True)
    if run.returncode != 0:
        raise AssertionError(f"harness run failed:\n{run.stdout}\n{run.stderr}")
    data = json.loads(run.stdout)
    data["_ppm1080"] = ppm1080
    data["_ppm720"] = ppm720
    data["_ppm_mirror"] = ppm_mirror
    data["_tmpdir"] = tmpdir
    return data


def _cgb_color(pal_ram, p, c):
    v = pal_ram[p * 8 + c * 2] | (pal_ram[p * 8 + c * 2 + 1] << 8)
    r, g, b = v & 31, (v >> 5) & 31, (v >> 10) & 31
    return (r * 255 + 15) // 31, (g * 255 + 15) // 31, (b * 255 + 15) // 31


def _expected_motif(ev):
    """Independent oracle: decode the top visible row from the VRAM dump."""
    vram, pal = ev["vram"], ev["bg_palette_ram"]
    lcdc, scy = ev["lcdc"], ev["scy"]
    map_base = 0x1C00 if lcdc & 0x08 else 0x1800
    attr_base = 0x2000 + map_base
    top_row = (scy // 8) % 32
    signed_tiles = not (lcdc & 0x10)
    cells = []
    for i in range(20):
        tx = i % 32
        tid = vram[map_base + top_row * 32 + tx]
        attr = vram[attr_base + top_row * 32 + tx]
        p, bank = attr & 7, (attr >> 3) & 1
        flip_x, flip_y = bool(attr & 0x20), bool(attr & 0x40)
        off = (0x1000 + tid * 16) if (signed_tiles and tid < 128) \
            else ((tid - 128) * 16 if signed_tiles else tid * 16)
        base = (0x2000 if bank else 0) + off
        px = [[0] * 8 for _ in range(8)]
        for y in range(8):
            sy = 7 - y if flip_y else y
            lo, hi = vram[base + sy * 2], vram[base + sy * 2 + 1]
            for x in range(8):
                sx = x if flip_x else 7 - x
                px[y][x] = ((hi >> sx) & 1) * 2 + ((lo >> sx) & 1)
        palette = [_cgb_color(pal, p, c) for c in range(4)]
        cells.append((px, palette))
    # period over (tile pixels, palette)
    for period in range(1, 21):
        if all(cells[i] == cells[i % period] for i in range(20)):
            return cells[:period], period
    raise AssertionError("no period in the top row")


def _expected_presentation(motif, sw, sh):
    """Independent oracle: full presentation image from the motif + rules."""
    layouts = {(1280, 720): (5, 240, 0, 800, 720),
               (1920, 1080): (7, 400, 36, 1120, 1008)}
    scale, gx, gy, gw, gh = layouts[(sw, sh)]
    tile_px = scale * 8
    n = len(motif)
    edge = motif[0][1][motif[0][0][0][0]]  # motif[0] pixel (0,0) color
    img = Image.new("RGB", (sw, sh), (0, 0, 0))
    px = img.load()
    bars = [(0, gx, True), (gx + gw, sw, False)]  # (x0, x1, anchor_right)
    for x0, x1, anchor_right in bars:
        bar_w = x1 - x0
        cols = bar_w // tile_px
        rem = bar_w - cols * tile_px
        rows = sh // tile_px
        rem_bottom = sh - rows * tile_px
        tx0 = x0 + rem if anchor_right else x0
        for y in range(sh):
            for x in range(x0, x1):
                if (anchor_right and x < x0 + rem) or \
                   (not anchor_right and x >= x0 + cols * tile_px) or \
                   y >= rows * tile_px:
                    px[x, y] = edge
                    continue
                c = (x - tx0) // tile_px
                r = y // tile_px
                tile_px_idx = motif[(c + r) % n][0]
                pal = motif[c % n][1]
                lx = ((x - tx0) % tile_px) * 8 // tile_px
                ly = (y % tile_px) * 8 // tile_px
                px[x, y] = pal[tile_px_idx[ly][lx]]
    return img


class TestBorderSwitch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ev = json.loads(VRAM_EVIDENCE.read_text(encoding="utf-8"))
        cls.motif, cls.period = _expected_motif(cls.ev)
        cls.data = _run_harness()

    def test_sampler_finds_real_border(self):  # AC-004.12
        d = self.data
        self.assertEqual(d["sampler_ok"], 1)
        self.assertEqual(d["motif_len"], 4)
        self.assertEqual(self.period, 4)
        self.assertEqual(d["mode"], 0)  # REPEAT
        # edge color = motif[0] pixel (0,0): tile 89 solid idx 2, pal 2.
        edge_rgb = _cgb_color(self.ev["bg_palette_ram"], 2, 2)
        self.assertEqual(d["edge_color"],
                         0xFF000000 | (edge_rgb[0] << 16)
                         | (edge_rgb[1] << 8) | edge_rgb[2])
        # row cells alternate solid 0 / solid 2 (tiles 88 / 89).
        self.assertEqual(d["row_tiles"],
                         [2, 0] * 10)

    def test_sampler_rejects(self):  # AC-004.12 (negative)
        d = self.data
        self.assertEqual(d["sampler_lcd_off"], 1)
        self.assertEqual(d["sampler_nonperiodic"], 1)
        # A solid row (boot/logo screens) must not lock in as the border.
        self.assertEqual(d["sampler_solid_rejected"], 1)

    def test_sampler_stability_gate(self):  # AC-004.12/15
        d = self.data
        # Identical title row: accepted only after 30 identical frames.
        self.assertEqual(d["stability_accepted_at"], 31)
        self.assertEqual(d["stability_motif_len"], 4)
        edge_rgb = _cgb_color(self.ev["bg_palette_ram"], 2, 2)
        self.assertEqual(d["stability_edge"],
                         0xFF000000 | (edge_rgb[0] << 16)
                         | (edge_rgb[1] << 8) | edge_rgb[2])
        # A row that keeps changing is never trusted.
        self.assertEqual(d["stability_alternating_accepted"], 0)
        # A palette animation (same structure, rotating colors) must not
        # block acceptance: the motif is the structure, not the colors.
        self.assertEqual(d["stability_pal_anim_accepted_at"], 31)
        self.assertEqual(d["stability_pal_anim_motif_len"], 4)
        # A tile-graphics animation (the game rewrites the border tiles
        # solid <-> checker) must not block acceptance either: the motif
        # identity is (tile id, palette index), not the pixels.
        self.assertEqual(d["stability_tile_anim_accepted_at"], 31)
        self.assertEqual(d["stability_tile_anim_motif_len"], 4)

    def test_atlas_follows_palette_ram(self):  # AC-004.13/15
        d = self.data
        self.assertEqual(d["atlas_width"], 128)  # 4x4 cells of 8 px
        edge_rgb = _cgb_color(self.ev["bg_palette_ram"], 2, 2)
        self.assertEqual(d["atlas_px_a"],
                         0xFF000000 | (edge_rgb[0] << 16)
                         | (edge_rgb[1] << 8) | edge_rgb[2])
        # Zeroing pal 2 color 2 in palette RAM rebuilds that pixel black.
        self.assertEqual(d["atlas_px_b"], 0xFF000000)
        # A pixel using palette 1 is untouched by the pal-2 change.
        self.assertEqual(d["atlas_same_elsewhere"], 1)

    def test_period_detection(self):  # AC-004.12
        d = self.data
        self.assertEqual(d["period_alt2"], 2)
        self.assertEqual(d["period_solid"], 1)
        self.assertEqual(d["period_struct_same"], 1)

    def test_layout_both_resolutions(self):  # AC-004.14/15
        d = self.data
        self.assertEqual(d["layout_1080"],
                         {"tile_px": 56, "cols": 7, "rem_px": 8,
                          "rows": 19, "rem_bottom_px": 16})
        self.assertEqual(d["layout_720"],
                         {"tile_px": 40, "cols": 6, "rem_px": 0,
                          "rows": 18, "rem_bottom_px": 0})

    def test_render_1080p_pixel_exact(self):  # AC-004.13/14/15
        expected = _expected_presentation(self.motif, 1920, 1080)
        got = Image.open(self.data["_ppm1080"]).convert("RGB")
        self.assertEqual(got.size, (1920, 1080))
        diff = sum(1 for a, b in zip(expected.getdata(), got.getdata())
                   if a != b)
        self.assertEqual(diff, 0, f"{diff} pixels differ at 1080p")

    def test_render_720p_pixel_exact(self):  # AC-004.13/14/15
        expected = _expected_presentation(self.motif, 1280, 720)
        got = Image.open(self.data["_ppm720"]).convert("RGB")
        self.assertEqual(got.size, (1280, 720))
        diff = sum(1 for a, b in zip(expected.getdata(), got.getdata())
                   if a != b)
        self.assertEqual(diff, 0, f"{diff} pixels differ at 720p")

    def test_bars_fill_to_screen_edge(self):  # AC-004.14 (no gap)
        for key, sw, sh in (("_ppm720", 1280, 720),
                            ("_ppm1080", 1920, 1080)):
            im = Image.open(self.data[key]).convert("RGB")
            px = im.load()
            edge = self.motif[0][1][self.motif[0][0][0][0]]
            # outermost columns of both bars are painted (edge color or tile).
            for x in (0, sw - 1):
                column = {px[x, y] for y in range(0, sh, 7)}
                self.assertNotIn((0, 0, 0), column,
                                 f"gap at x={x} ({sw}x{sh})")
            # bottom rows of both bars are painted too.
            for x in (0, sw - 1):
                self.assertNotEqual(px[x, sh - 1], (0, 0, 0))

    def test_mode_switch_relayout_identical(self):  # AC-004.15
        self.assertEqual(self.data["relayout_720_identical"], 1)

    def test_mirror_mode(self):  # AC-004.14 (mirror)
        got = Image.open(self.data["_ppm_mirror"]).convert("RGB")
        px = got.load()
        # cell (c,r): tile = mirror(c+r,2), palette = mirror(c,2).
        # mirror(k,2): 0->0, 1->1, 2->1, 3->0.
        # tile0 px[0][0] = index 1; tile1 px[0][0] = index 2.
        # pal0 = [black, red, black, black]; pal1 = [black, black, green, black].
        def mirror(k):
            m = k % 4
            return m if m < 2 else 3 - m
        pal0 = [(0, 0, 0), (255, 0, 0), (0, 0, 0), (0, 0, 0)]
        pal1 = [(0, 0, 0), (0, 0, 0), (0, 255, 0), (0, 0, 0)]
        for r in range(2):
            for c in range(4):
                ti, pi = mirror(c + r), mirror(c)
                idx = 1 if ti == 0 else 2
                expected = (pal0 if pi == 0 else pal1)[idx]
                self.assertEqual(px[c * 8, r * 8], expected,
                                 f"mirror cell c={c} r={r} ti={ti} pi={pi}")
        # a non-corner pixel of tile (0,0): tile0 (1,1) is index 0 (black).
        self.assertEqual(px[1, 1], (0, 0, 0))


if __name__ == "__main__":
    unittest.main()
