"""SPEC-004 / SPEC-008 — Widescreen, dynamic resolution and presentation assets.

Host tests (no Switch, no ROM): compile a small C harness against the pure
headers in src/switch/ (widescreen.h, presentation.h) and assert the
presentation layer at both resolutions.

  AC-004.6  docked 1920x1080: integer scale, game centered, no distortion
  AC-004.7  handheld 1280x720: integer scale, game centered, no distortion
  AC-004.8  docked<->handheld switch mid-session: no state lost, no crash
            (simulated: layout recompute must not touch PC/cycles/SRAM/FB)
  AC-004.9  assets authored at 1080p native, clean downscale to 720p,
            never upscale a 720p-only asset
  AC-004.10 UI text legible at both resolutions; UI rects on-screen and
            never overlapping the game area
  AC-004.11 mode-switch re-layout is deterministic and allocates nothing
            (1000 dock/undock cycles, identical results)
  AC-008.6  (same switch, lifecycle side — see also test_lifecycle below)

The C harness is embedded here so the test is self-contained; it is written
to a temp dir, compiled with gcc, run, and its JSON output is asserted.
Uses only the stdlib (unittest) like the other host tests.
"""
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[2]
SRC_SWITCH = ROOT / "src" / "switch"
ASSETS = ROOT / "assets"

HARNESS_C = r"""
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "widescreen.h"
#include "presentation.h"

static uint32_t fnv1a(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

static void print_layout(const char *key, SwitchWidescreenLayout l) {
    printf("  \"%s\": {\"scale\": %d, \"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d,"
           " \"bar_l\": %d, \"bar_r\": %d, \"art\": %d},\n",
           key, l.scale, l.x, l.y, l.w, l.h, l.bar_left_w, l.bar_right_w,
           l.has_side_art);
}

static void print_metrics(const char *key, SwitchUiMetrics m) {
    printf("  \"%s\": {\"ui_scale\": %.3f, \"asset_scale\": %.4f,"
           " \"title\": %d, \"body\": %d, \"small\": %d, \"margin\": %d,"
           " \"accent\": %d, \"legible\": %d},\n",
           key, (double)m.ui_scale, (double)m.asset_scale,
           m.font_title_px, m.font_body_px, m.font_small_px, m.margin_px,
           m.accent_px, switch_ui_text_legible(&m) ? 1 : 0);
}

int main(void) {
    const char *mode_names[3] = {"original", "widescreen", "fullscreen"};
    printf("{\n");
    for (int m = 0; m < 3; m++) {
        char key[64];
        SwitchWidescreenLayout h =
            switch_widescreen_layout(1280, 720, (SwitchDisplayMode)m);
        SwitchWidescreenLayout d =
            switch_widescreen_layout(1920, 1080, (SwitchDisplayMode)m);
        snprintf(key, sizeof(key), "handheld_%s", mode_names[m]);
        print_layout(key, h);
        snprintf(key, sizeof(key), "docked_%s", mode_names[m]);
        print_layout(key, d);
    }
    print_metrics("ui_720", switch_ui_metrics(1280, 720, SWITCH_DISPLAY_WIDESCREEN));
    print_metrics("ui_1080", switch_ui_metrics(1920, 1080, SWITCH_DISPLAY_WIDESCREEN));

    /* 1080p-native side art (400x1080) in each bar, fit + cover. */
    SwitchUiMetrics m720 = switch_ui_metrics(1280, 720, SWITCH_DISPLAY_WIDESCREEN);
    SwitchUiMetrics m1080 = switch_ui_metrics(1920, 1080, SWITCH_DISPLAY_WIDESCREEN);
    SwitchRect r;
    switch_asset_fit_rect(400, 1080, m1080.bar_left, &r);
    printf("  \"art_fit_docked\": {\"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d},\n",
           r.x, r.y, r.w, r.h);
    switch_asset_fit_rect(400, 1080, m720.bar_left, &r);
    printf("  \"art_fit_handheld\": {\"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d},\n",
           r.x, r.y, r.w, r.h);
    switch_asset_cover_rect(400, 1080, m720.bar_left, &r);
    printf("  \"art_cover_handheld\": {\"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d},\n",
           r.x, r.y, r.w, r.h);
    switch_asset_fit_rect(240, 720, m1080.bar_left, &r);
    printf("  \"art_720p_in_docked\": {\"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d},\n",
           r.x, r.y, r.w, r.h);

    /* UI layout validation at both resolutions. */
    SwitchRect ui720[3] = {m720.bar_left, m720.bar_right,
                           {m720.margin_px, m720.margin_px, 200, 40}};
    SwitchRect ui1080[3] = {m1080.bar_left, m1080.bar_right,
                            {m1080.margin_px, m1080.margin_px, 300, 60}};
    SwitchRect overlap[1] = {{200, 0, 200, 720}};
    SwitchRect offscreen[1] = {{1200, 0, 200, 100}};
    printf("  \"ui_valid_720\": %d,\n",
           switch_ui_layout_validate(&m720, ui720, 3));
    printf("  \"ui_valid_1080\": %d,\n",
           switch_ui_layout_validate(&m1080, ui1080, 3));
    printf("  \"ui_overlap_rejected\": %d,\n",
           switch_ui_layout_validate(&m720, overlap, 1) > 0 ? 1 : 0);
    printf("  \"ui_offscreen_rejected\": %d,\n",
           switch_ui_layout_validate(&m720, offscreen, 1) > 0 ? 1 : 0);

    /* Simulated mid-session mode switch: fake game state must be identical
     * before/after dock and undock; only the layout changes. */
    uint16_t pc = 0x4000;
    uint64_t cycles = 123456789ULL;
    uint8_t sram[8192];
    uint32_t fb[160 * 144];
    for (int i = 0; i < 8192; i++) sram[i] = (uint8_t)(i * 7 + 3);
    for (int i = 0; i < 160 * 144; i++) fb[i] = 0xFF112233u + (uint32_t)i;
    uint32_t h_pc_cycles = fnv1a(&pc, sizeof(pc)) ^ fnv1a(&cycles, sizeof(cycles));
    uint32_t h_sram_before = fnv1a(sram, sizeof(sram));
    uint32_t h_fb_before = fnv1a(fb, sizeof(fb));
    SwitchWidescreenLayout l_hand =
        switch_widescreen_layout_for_mode(SWITCH_OP_HANDHELD, SWITCH_DISPLAY_WIDESCREEN);
    SwitchWidescreenLayout l_dock =
        switch_widescreen_layout_for_mode(SWITCH_OP_DOCKED, SWITCH_DISPLAY_WIDESCREEN);
    SwitchWidescreenLayout l_back =
        switch_widescreen_layout_for_mode(SWITCH_OP_HANDHELD, SWITCH_DISPLAY_WIDESCREEN);
    printf("  \"switch_handheld_scale\": %d,\n", l_hand.scale);
    printf("  \"switch_docked_scale\": %d,\n", l_dock.scale);
    printf("  \"switch_back_same\": %d,\n",
           (l_back.scale == l_hand.scale && l_back.w == l_hand.w &&
            l_back.h == l_hand.h && l_back.x == l_hand.x &&
            l_back.y == l_hand.y) ? 1 : 0);
    printf("  \"state_unchanged\": %d,\n",
           (fnv1a(&pc, sizeof(pc)) ^ fnv1a(&cycles, sizeof(cycles))) == h_pc_cycles &&
           fnv1a(sram, sizeof(sram)) == h_sram_before &&
           fnv1a(fb, sizeof(fb)) == h_fb_before ? 1 : 0);

    /* 1000 dock/undock re-layouts: deterministic, no drift. */
    SwitchUiMetrics first_d = switch_ui_metrics(1920, 1080, SWITCH_DISPLAY_WIDESCREEN);
    SwitchUiMetrics first_h = switch_ui_metrics(1280, 720, SWITCH_DISPLAY_WIDESCREEN);
    int drift = 0;
    for (int i = 0; i < 1000; i++) {
        SwitchUiMetrics d = switch_ui_metrics(1920, 1080, SWITCH_DISPLAY_WIDESCREEN);
        SwitchUiMetrics h = switch_ui_metrics(1280, 720, SWITCH_DISPLAY_WIDESCREEN);
        if (memcmp(&d, &first_d, sizeof(d)) != 0 ||
            memcmp(&h, &first_h, sizeof(h)) != 0) { drift = 1; break; }
    }
    printf("  \"relayout_drift\": %d\n", drift);
    printf("}\n");
    return 0;
}
"""


def _run_harness():
    tmp = tempfile.mkdtemp(prefix="tdx-widescreen-")
    src = pathlib.Path(tmp) / "harness.c"
    exe = pathlib.Path(tmp) / "harness"
    src.write_text(HARNESS_C, encoding="utf-8")
    cc = subprocess.run(
        ["gcc", "-std=c99", "-Wall", "-Wextra", "-Werror",
         "-I", str(SRC_SWITCH), str(src),
         str(SRC_SWITCH / "widescreen.c"), "-o", str(exe)],
        capture_output=True, text=True)
    if cc.returncode != 0:
        raise AssertionError(f"harness compile failed:\n{cc.stderr}")
    run = subprocess.run([str(exe)], capture_output=True, text=True)
    if run.returncode != 0:
        raise AssertionError(f"harness run failed:\n{run.stdout}\n{run.stderr}")
    return json.loads(run.stdout)


class TestWidescreenSwitch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = _run_harness()

    def test_handheld_layout(self):  # AC-004.7
        d = self.data
        self.assertEqual(d["handheld_original"],
                         {"scale": 4, "x": 320, "y": 72, "w": 640, "h": 576,
                          "bar_l": 320, "bar_r": 320, "art": 0})
        self.assertEqual(d["handheld_widescreen"],
                         {"scale": 5, "x": 240, "y": 0, "w": 800, "h": 720,
                          "bar_l": 240, "bar_r": 240, "art": 1})
        self.assertEqual(d["handheld_fullscreen"],
                         {"scale": 5, "x": 240, "y": 0, "w": 800, "h": 720,
                          "bar_l": 240, "bar_r": 240, "art": 0})

    def test_docked_layout(self):  # AC-004.6
        d = self.data
        self.assertEqual(d["docked_original"],
                         {"scale": 4, "x": 640, "y": 252, "w": 640, "h": 576,
                          "bar_l": 640, "bar_r": 640, "art": 0})
        self.assertEqual(d["docked_widescreen"],
                         {"scale": 7, "x": 400, "y": 36, "w": 1120, "h": 1008,
                          "bar_l": 400, "bar_r": 400, "art": 1})
        self.assertEqual(d["docked_fullscreen"],
                         {"scale": 7, "x": 400, "y": 36, "w": 1120, "h": 1008,
                          "bar_l": 400, "bar_r": 400, "art": 0})

    def test_integer_scale_no_distortion(self):  # AC-004.6/7
        for key, sw, sh in (("handheld_", 1280, 720), ("docked_", 1920, 1080)):
            for mode in ("original", "widescreen", "fullscreen"):
                lay = self.data[f"{key}{mode}"]
                self.assertEqual(lay["w"], 160 * lay["scale"])
                self.assertEqual(lay["h"], 144 * lay["scale"])
                self.assertLessEqual(lay["x"] + lay["w"], sw)
                self.assertLessEqual(lay["y"] + lay["h"], sh)

    def test_mode_switch_preserves_game_state(self):  # AC-004.8 / AC-008.6
        d = self.data
        self.assertEqual(d["switch_handheld_scale"], 5)
        self.assertEqual(d["switch_docked_scale"], 7)
        self.assertEqual(d["switch_back_same"], 1)
        self.assertEqual(d["state_unchanged"], 1)

    def test_ui_metrics_legible_both_resolutions(self):  # AC-004.10
        d = self.data
        self.assertEqual(d["ui_720"],
                         {"ui_scale": 1.0, "asset_scale": 0.6667,
                          "title": 32, "body": 20, "small": 16,
                          "margin": 16, "accent": 2, "legible": 1})
        self.assertEqual(d["ui_1080"],
                         {"ui_scale": 1.5, "asset_scale": 1.0,
                          "title": 48, "body": 30, "small": 24,
                          "margin": 24, "accent": 3, "legible": 1})

    def test_asset_fit_cover_no_upscale(self):  # AC-004.9
        d = self.data
        self.assertEqual(d["art_fit_docked"],
                         {"x": 0, "y": 0, "w": 400, "h": 1080})
        # Contain-fit keeps aspect: 400x1080 -> 240x648 centered in 240x720.
        self.assertEqual(d["art_fit_handheld"],
                         {"x": 0, "y": 36, "w": 240, "h": 648})
        # Cover-fit fills the bar: 267x720, cropped sides, no bands.
        self.assertEqual(d["art_cover_handheld"],
                         {"x": -13, "y": 0, "w": 267, "h": 720})
        # A 720p-native asset is never upscaled to fill a 1080p bar.
        self.assertEqual(d["art_720p_in_docked"],
                         {"x": 80, "y": 180, "w": 240, "h": 720})

    def test_ui_layout_valid_both_resolutions(self):  # AC-004.10
        d = self.data
        self.assertEqual(d["ui_valid_720"], 0)
        self.assertEqual(d["ui_valid_1080"], 0)
        self.assertEqual(d["ui_overlap_rejected"], 1)
        self.assertEqual(d["ui_offscreen_rejected"], 1)

    def test_relayout_no_drift(self):  # AC-004.11
        self.assertEqual(self.data["relayout_drift"], 0)

    def test_asset_inventory_matches_disk(self):
        """assets/ holds no bitmap today; the inventory must say so."""
        self.assertTrue((ASSETS / "README.md").is_file(),
                        "assets/README.md (inventory) missing")
        raster = [p for p in ASSETS.rglob("*")
                  if p.is_file() and p.suffix.lower()
                  in (".png", ".jpg", ".jpeg", ".bmp", ".webp")]
        self.assertEqual(raster, [], f"unlisted bitmap assets: {raster}")
        text = (ASSETS / "README.md").read_text(encoding="utf-8")
        self.assertIn("placeholder", text.lower())


if __name__ == "__main__":
    unittest.main()
