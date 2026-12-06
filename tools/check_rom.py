#!/usr/bin/env python3
"""Verifica a ROM Tetris DX usada pelo projeto. Uso: python3 tools/check_rom.py <rom.gbc>"""
import hashlib, sys, pathlib
EXPECTED_SHA256="d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e"
EXPECTED_MD5="65973d7a1446346294f8ca9d2d1b7e66"
p=pathlib.Path(sys.argv[1]) if len(sys.argv)>1 else pathlib.Path("rom/original/Tetris DX (World) (SGB Enhanced) (GB Compatible).gbc")
data=p.read_bytes()
sha=hashlib.sha256(data).hexdigest(); md5=hashlib.md5(data).hexdigest()
chk=0
for b in data[0x134:0x14D]: chk=(chk-b-1)&0xFF
print(f"file: {p}  size: {len(data)}")
print(f"sha256: {sha}  match={sha==EXPECTED_SHA256}")
print(f"md5:    {md5}  match={md5==EXPECTED_MD5}")
print(f"title: {data[0x134:0x144].decode('ascii',errors='replace').strip(chr(0))}")
print(f"cart=0x{data[0x147]:02x} (03=MBC1+RAM+BATTERY) rom=0x{data[0x148]:02x} ram=0x{data[0x149]:02x} (02=8KiB SRAM)")
print(f"header checksum: calc 0x{chk:02x} stored 0x{data[0x14D]:02x} match={chk==data[0x14D]}")
ok = sha==EXPECTED_SHA256 and chk==data[0x14D] and len(data)==524288
print("OK" if ok else "FALHOU")
sys.exit(0 if ok else 1)
