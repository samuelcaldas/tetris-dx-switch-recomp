"""SPEC-001 — Identidade da ROM. Teste verde: é o portão de entrada.

Roda sem Switch, sem ROM externa além da verificada em rom/original/.
Usa só a stdlib (unittest) para não depender de pip.
"""
import hashlib
import pathlib
import unittest
import zlib

ROOT = pathlib.Path(__file__).resolve().parents[1]
ROM = ROOT / "rom" / "original" / "Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc"

EXPECTED_SHA256 = "d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e"
EXPECTED_MD5 = "65973d7a1446346294f8ca9d2d1b7e66"
EXPECTED_CRC32 = 0x69989152  # mesmo que o TetroidDX exige


class TestRomIdentity(unittest.TestCase):
    def setUp(self):
        self.data = ROM.read_bytes()

    def test_size_512kib(self):  # AC-001.1
        self.assertEqual(len(self.data), 524288)

    def test_sha256(self):  # AC-001.2
        self.assertEqual(hashlib.sha256(self.data).hexdigest(), EXPECTED_SHA256)

    def test_md5_and_crc32(self):  # AC-001.3
        self.assertEqual(hashlib.md5(self.data).hexdigest(), EXPECTED_MD5)
        self.assertEqual(zlib.crc32(self.data) & 0xFFFFFFFF, EXPECTED_CRC32)

    def test_header_fields(self):  # AC-001.4
        self.assertEqual(self.data[0x134:0x13D].rstrip(b"\x00"), b"TETRIS DX")
        self.assertEqual(self.data[0x143], 0x80)  # CGB enhanced
        self.assertEqual(self.data[0x146], 0x03)  # SGB enhanced
        self.assertEqual(self.data[0x147], 0x03)  # MBC1+RAM+BATTERY
        self.assertEqual(self.data[0x148], 0x04)  # 512 KiB ROM
        self.assertEqual(self.data[0x149], 0x02)  # 8 KiB SRAM
        chk = 0
        for b in self.data[0x134:0x14D]:
            chk = (chk - b - 1) & 0xFF
        self.assertEqual(chk, self.data[0x14D])
        self.assertEqual(self.data[0x14D], 0x30)

    def test_check_rom_script_rejects_other_file(self):  # AC-001.5
        import subprocess
        import sys
        import tempfile

        with tempfile.NamedTemporaryFile(delete=False) as f:
            f.write(b"not a rom")
            other = f.name
        r = subprocess.run(
            [sys.executable, str(ROOT / "tools" / "check_rom.py"), other],
            capture_output=True, text=True,
        )
        self.assertNotEqual(r.returncode, 0)


if __name__ == "__main__":
    unittest.main()
