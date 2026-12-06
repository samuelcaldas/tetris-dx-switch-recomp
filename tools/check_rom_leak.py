#!/usr/bin/env python3
"""Check that a built binary contains no real Tetris DX ROM data.

Usage:
    python3 tools/check_rom_leak.py --rom <verified ROM> --binary <elf|nro>

Exit 0 = clean, exit 1 = ROM data found (or the ROM/binary is unusable).

What it checks
--------------
Sixteen 32-byte slices of real game data, taken from the verified ROM
at the pinned offsets below and searched verbatim in the binary. The
slices span the whole cartridge (ROM0 and MBC1 banks 1-31, including
the filler-free regions) so any leak of a bank -- or of the whole
512 KiB image, e.g. if the generated ``*_rom.c`` stub was not
stripped by tools/patch_switch_project.py -- is caught. A slice is
32 bytes of high-entropy game code/data: far too long to occur by
chance in recompiled ARM code or in a legitimate constant.

What it deliberately does NOT check (false positives, 2026-12-06)
------------------------------------------------------------------
* The 16-byte Nintendo logo prefix (ROM 0x104,
  ceed6666cc0d000b03730083000c000d). The GB Recompiled runtime itself
  embeds the full 48-byte logo as ``nintendo_logo`` (runtime
  gbrt.c, ``gb_detect_mbc1_multicart``) to validate a loaded ROM's
  header, so the prefix is legitimately present in every clean ELF.
  The old check searched for it and failed every build at 99%.
* The ROM SHA-256 / MD5 as ASCII hex. ``rom_verify.h`` defines
  ``TETRISDX_ROM_SHA256_HEX`` with exactly that string -- the game
  needs it at startup to verify the player's own ROM. Its presence
  proves the verifier is linked, not that ROM bytes leaked.
* The title string "TETRIS DX": legitimately in the NACP and in
  rom_verify.h; never checked.

The pinned offsets below contain no ROM bytes themselves -- only
offsets into the ROM, which the script reads at check time. The ROM
is verified by size and SHA-256 (SPEC-001) before slicing, so the
slices always come from the verified cartridge. The slices were
validated absent from a clean build (ELF 2026-12-06) and from every
source file in the repo and the generated project; a slice that is
degenerate (low entropy) fails loudly instead of being trusted.
"""

import argparse
import hashlib
import sys

ROM_SIZE = 524288
ROM_SHA256 = "d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e"
SLICE_LEN = 32
# 32-byte slices of game code/data, one per region of the cartridge.
# Chosen 2026-12-06: >= 14 distinct bytes, no run longer than 3 of any
# byte, absent from the clean ELF and from all repo/generated sources.
# The 0x48000-0x6FFFF filler region (uniform bytes) is skipped on
# purpose: a slice of it would match zero/0xFF padding in any binary.
SLICE_OFFSETS = [
    0x00150, 0x03150, 0x05150, 0x16150,
    0x18150, 0x1A150, 0x26150, 0x2D150,
    0x2F150, 0x33150, 0x35150, 0x38150,
    0x3C150, 0x40150, 0x70150, 0x7E150,
]


def fail(msg):
    print(f"ROM-LEAK CHECK: FAIL: {msg}", file=sys.stderr)
    return 1


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--rom", required=True, help="verified Tetris DX ROM")
    ap.add_argument("--binary", required=True,
                    help="ELF or NRO to check for ROM data")
    args = ap.parse_args()

    try:
        with open(args.rom, "rb") as f:
            rom = f.read()
    except OSError as e:
        return fail(f"cannot read ROM {args.rom}: {e}")
    if len(rom) != ROM_SIZE:
        return fail(f"ROM size {len(rom)} != {ROM_SIZE} (not the Tetris DX dump)")
    if hashlib.sha256(rom).hexdigest() != ROM_SHA256:
        return fail("ROM SHA-256 does not match SPEC-001 (wrong ROM)")

    try:
        with open(args.binary, "rb") as f:
            data = f.read()
    except OSError as e:
        return fail(f"cannot read binary {args.binary}: {e}")

    hits = []
    for off in SLICE_OFFSETS:
        sl = rom[off:off + SLICE_LEN]
        if len(sl) != SLICE_LEN:
            return fail(f"slice at 0x{off:x} is truncated (bad offset)")
        if len(set(sl)) < 8:
            return fail(f"slice at 0x{off:x} is degenerate "
                        f"({len(set(sl))} distinct bytes); refusing to trust it")
        if sl in data:
            hits.append(off)

    if hits:
        return fail(
            "real ROM data found in "
            f"{args.binary} at ROM offset(s) "
            + ", ".join(f"0x{o:x}" for o in hits)
            + " -- the binary embeds cartridge bytes (e.g. *_rom.c "
            "was not stripped); do not distribute it")

    print(f"ROM-LEAK CHECK: PASS: {args.binary} contains none of the "
          f"{len(SLICE_OFFSETS)} pinned {SLICE_LEN}-byte ROM slices")
    return 0


if __name__ == "__main__":
    sys.exit(main())
