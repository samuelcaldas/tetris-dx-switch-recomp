#!/usr/bin/env python3
"""Render the procedural border-extension evidence screenshots.

Runs the same host harness as tests/unit/test_border_switch.py and copies
its PPMs (full presentation at 1920x1080 and 1280x720, motif sampled from
the real title-screen VRAM) into tests/evidence/.

Usage: python3 tools/render_border_evidence.py
"""
import pathlib
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))

from tests.unit.test_border_switch import _run_harness  # noqa: E402

EVIDENCE = ROOT / "tests" / "evidence"


def main():
    data = _run_harness()
    out1080 = EVIDENCE / "2026-12-06-border-1080p.ppm"
    out720 = EVIDENCE / "2026-12-06-border-720p.ppm"
    shutil.copyfile(data["_ppm1080"], out1080)
    shutil.copyfile(data["_ppm720"], out720)
    print(f"motif_len={data['motif_len']} edge_color=0x{data['edge_color']:08X}")
    print(f"layout_1080={data['layout_1080']}")
    print(f"layout_720={data['layout_720']}")
    print(f"wrote {out1080} ({out1080.stat().st_size} bytes)")
    print(f"wrote {out720} ({out720.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
