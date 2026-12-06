#!/usr/bin/env python3
"""Portão de entrada dos testes: ROM + suíte unittest.

Uso: python3 tools/run_tests.py
Saída 0 = verde (inclui expectedFailures, que são RED documentado).
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    r1 = subprocess.run([sys.executable, str(ROOT / "tools" / "check_rom.py"),
                         str(ROOT / "rom" / "original" / "Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc")])
    if r1.returncode != 0:
        print("FAIL: ROM não confere (SPEC-001)")
        return 1
    r2 = subprocess.run([sys.executable, "-m", "unittest", "discover", "-s", "tests", "-v"],
                        cwd=ROOT)
    return r2.returncode


if __name__ == "__main__":
    raise SystemExit(main())
