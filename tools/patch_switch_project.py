#!/usr/bin/env python3
"""Patch a gbrecomp project for the Tetris DX Switch build.

Usage:
    patch_switch_project.py [--check] [--dry-run]
                            [--entry-point 4:4000]
                            [generated_project_dir] [output_dir]

Defaults: generated_project_dir = build/generated-tetrisdx-4000
          output_dir             = build/switch

Copies the generated project, then:
  1. Strips the embedded ROM bytes from *_rom.c (the buffer stays, empty,
     and is filled at startup from the player's ROM — see switch_fill_rom).
  2. Injects the switch_fill_rom() call (with SHA-256 + CRC32 verification)
     into the generated *_init, before gb_context_load_rom().
  3. Replaces runtime/src/platform_sdl.cpp with the Switch layer
     (src/switch/platform_switch.cpp + the pure helpers in src/switch/),
     removes the vendored ImGui subset, and installs src/switch/CMakeLists.txt
     as the project CMakeLists (devkitA64, elf2nro -> tetrisdx.nro).
  4. Writes PATCH_MANIFEST.json recording provenance (entry point, ROM hash).

Every edit asserts how many times it matched, TetroidDX-style
(sub_exact/replace_exact): an upstream change fails loudly instead of
silently doing nothing. --check only verifies the anchors in the source
tree and writes nothing. --dry-run applies everything to a temp copy and
prints the summary without writing the output dir.

The script never touches the ROM: it only reads the generated project's
metadata JSON (rom.sha256/size) and compares it to the pinned SPEC-001
identity. No ROM bytes are copied into build/switch/; the final tree is
scanned for the 16-byte Nintendo logo prefix as a leak check.
"""
import argparse
import glob
import hashlib
import json
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
SRC_SWITCH = os.path.join(ROOT, "src", "switch")

EXPECTED_ROM_SHA256 = "d349dc93423c6abcd775d3b6a8797df715a44a42ec837afb21bf17ae43b40a9e"
EXPECTED_ROM_SIZE = 524288
EXPECTED_ENTRY_POINT = "4:4000"
# Nintendo logo prefix (ROM offset 0x104): only exists as ROM data.
ROM_LOGO_PREFIX = bytes.fromhex("ceed6666cc0d000b03730083000c000d")

PATCH_VERSION = 1


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def fail(msg):
    sys.exit(f"PATCH FAILED: {msg}")


def sub_exact(text, pattern, repl, expected, label, flags=0):
    new, n = re.subn(pattern, repl, text, flags=flags)
    if n != expected:
        fail(f"[{label}]: expected {expected} match(es), got {n}")
    print(f"patched [{label}] x{n}")
    return new


def replace_exact(text, old, new, expected, label):
    n = text.count(old)
    if n != expected:
        fail(f"[{label}]: expected {expected} match(es), got {n}")
    print(f"patched [{label}] x{n}")
    return text.replace(old, new)


def check_metadata(proj, entry_point):
    """Verify the generated project is the Tetris DX one (SPEC-001) and that
    the --add-entry-point function exists in it."""
    metas = glob.glob(os.path.join(proj, "*_metadata.json"))
    if len(metas) != 1:
        fail(f"[metadata]: expected 1 *_metadata.json, found {metas}")
    with open(metas[0], encoding="utf-8") as f:
        meta = json.load(f)
    rom = meta.get("rom", {})
    if rom.get("sha256") != EXPECTED_ROM_SHA256:
        fail(f"[metadata]: rom.sha256 {rom.get('sha256')} != pinned SPEC-001")
    if rom.get("size") != EXPECTED_ROM_SIZE:
        fail(f"[metadata]: rom.size {rom.get('size')} != {EXPECTED_ROM_SIZE}")
    bank, _, addr = entry_point.partition(":")
    try:
        bank_n = int(bank)
        addr_n = int(addr, 16)
    except ValueError:
        fail(f"[entry-point]: malformed '{entry_point}' (want bank:hexaddr)")
    hit = [fn for fn in meta.get("functions", [])
           if fn.get("bank") == bank_n
           and fn.get("address") == f"0x{addr_n:04X}"]
    if not hit:
        fail(f"[entry-point]: no generated function at bank {bank_n} "
             f"address 0x{addr_n:04X} (was --add-entry-point {entry_point} used?)")
    print(f"metadata: ROM sha256/size pinned OK, entry point {entry_point} "
          f"-> {hit[0].get('emitted_name')}")
    return os.path.basename(metas[0])


def check_cmake_anchors(proj):
    """Fail high if the generated CMakeLists drifted from what we expect to
    replace. The Switch CMakeLists (src/switch/CMakeLists.txt) is installed
    over it, so any new upstream runtime source must be noticed here."""
    path = os.path.join(proj, "CMakeLists.txt")
    text = read(path)
    expected_runtime_sources = [
        "gbrt.c", "gbrt_data_mod.c", "gbrt_hash.c",
        "gbrt_host_configuration.c", "gbrt_port.c", "gbrt_presentation.c",
        "gbrt_semantic.c", "differential.c", "ppu.c", "audio.c",
        "audio_stats.c", "interpreter.c", "platform_sdl.cpp",
    ]
    for src in expected_runtime_sources:
        n = text.count("${GBRT_DIR}/src/" + src)
        if n != 1:
            fail(f"[cmake runtime sources]: {src} appears {n} times, want 1")
    if text.count("# Vendored Dear ImGui subset") != 1:
        fail("[cmake imgui]: ImGui block anchor missing/changed")
    if text.count("find_package(SDL2 REQUIRED)") != 1:
        fail("[cmake sdl2]: find_package(SDL2 REQUIRED) anchor missing/changed")
    if text.count("target_link_libraries(gbrt PUBLIC SDL2::SDL2)") != 1:
        fail("[cmake sdl2 link]: gbrt SDL2 link anchor missing/changed")
    print("cmake: generated CMakeLists anchors OK "
          f"({len(expected_runtime_sources)} runtime sources)")
    return text


def check_rom_stub_anchors(proj):
    rom_files = glob.glob(os.path.join(proj, "*_rom.c"))
    if len(rom_files) != 1:
        fail(f"[rom file]: expected 1 *_rom.c, found {rom_files}")
    rom_c = rom_files[0]
    text = read(rom_c)
    m = re.search(r"const uint8_t (\w+)\[(\d+)\] = \{", text)
    if not m:
        fail("[rom array]: array declaration not found")
    if int(m.group(2)) != EXPECTED_ROM_SIZE:
        fail(f"[rom array]: size {m.group(2)} != {EXPECTED_ROM_SIZE}")
    return rom_c, m.group(1)


def check_init_anchors(proj, rom_sym):
    hits = []
    for path in glob.glob(os.path.join(proj, "*.c")):
        if path.endswith("_rom.c"):
            continue
        if f"extern const uint8_t {rom_sym}[];" in read(path):
            hits.append(path)
    if len(hits) != 1:
        fail(f"[rom extern]: expected 1 file, found {hits}")
    init_c = hits[0]
    text = read(init_c)
    if "#include <stdlib.h>" not in text:
        fail("[rom loader]: generated init lacks <stdlib.h> for exit()")
    if text.count(f"gb_context_load_rom(ctx, {rom_sym}, rom_size);") != 1:
        fail("[rom loader]: gb_context_load_rom call anchor missing/changed")
    return init_c


def check_main_anchors(proj):
    mains = glob.glob(os.path.join(proj, "*_main.c"))
    if len(mains) != 1:
        fail(f"[main]: expected 1 *_main.c, found {mains}")
    text = read(mains[0])
    if text.count("gb_platform_init(5)") != 1:
        fail("[main]: gb_platform_init(5) anchor missing/changed")
    if '#include "platform_sdl.h"' not in text:
        fail("[main]: platform_sdl.h include anchor missing/changed")
    print("main: generated main.c anchors OK (platform API unchanged)")


def check_switch_sources():
    """The Switch layer files that get copied into the patched tree."""
    need = ["platform_switch.cpp", "platform_switch.h", "rom_verify.h",
            "input_switch.h", "widescreen.h", "widescreen.c", "save.h",
            "save.c", "lifecycle.h", "presentation.h", "border.h",
            "border.c", "border_sample.h",
            "set_nacp_local_comm_id.py", "CMakeLists.txt",
            "link/serial_link.h", "link/serial_link.c",
            "link/transport.h", "link/transport_mem.h",
            "link/transport_mem.c", "link/link_config.h",
            "link/link_packet.h", "link/link_packet.c",
            "link/link_net.h", "link/link_net.c",
            "link/socket_transport.h", "link/socket_transport.c",
            "link/ldn_transport.h", "link/ldn_transport.c"]
    missing = [n for n in need
               if not os.path.isfile(os.path.join(SRC_SWITCH, n))]
    if missing:
        fail(f"[switch sources]: missing in src/switch/: {missing}")
    print(f"switch sources: {len(need)} files present in src/switch/")


def verify_anchors(proj, entry_point):
    check_metadata(proj, entry_point)
    check_cmake_anchors(proj)
    rom_c, rom_sym = check_rom_stub_anchors(proj)
    check_init_anchors(proj, rom_sym)
    check_main_anchors(proj)
    check_switch_sources()


def patch_rom_stub(proj, rom_sym):
    rom_c = glob.glob(os.path.join(proj, "*_rom.c"))[0]
    text = read(rom_c)
    text = sub_exact(
        text,
        r"const uint8_t " + re.escape(rom_sym) + r"\[\d+\] = \{.*?\n\};",
        "uint8_t " + rom_sym + "[" + str(EXPECTED_ROM_SIZE) + "];\n"
        "/* Filled from the player's ROM at startup by switch_fill_rom()\n"
        " * (SPEC-001: SHA-256 + CRC32 verified). No ROM data is embedded\n"
        " * in this build. */",
        1, "rom bytes removed", flags=re.S)
    if "const size_t rom_size = 524288;" not in text:
        fail("[rom size]: rom_size declaration missing after stub patch")
    write(rom_c, text)
    if len(text) > 2048:
        fail("[rom stub]: *_rom.c still large after stripping "
             f"({len(text)} bytes)")
    if ROM_LOGO_PREFIX in text.encode("utf-8", "ignore"):
        fail("[rom stub]: ROM logo bytes still present in *_rom.c")


def patch_init(proj, rom_sym):
    init_c = None
    for path in glob.glob(os.path.join(proj, "*.c")):
        if path.endswith("_rom.c"):
            continue
        if f"extern const uint8_t {rom_sym}[];" in read(path):
            init_c = path
            break
    text = read(init_c)
    text = replace_exact(
        text,
        f"extern const uint8_t {rom_sym}[];",
        f"extern uint8_t {rom_sym}[];\n"
        "extern int switch_fill_rom(uint8_t* dst, size_t size);",
        1, "rom extern")
    text = sub_exact(
        text,
        r"( *)gb_context_load_rom\(ctx, " + re.escape(rom_sym) +
        r", rom_size\);",
        r"\1if (!switch_fill_rom(" + rom_sym + r", rom_size)) { exit(1); }\n"
        r"\1gb_context_load_rom(ctx, " + rom_sym + r", rom_size);",
        1, "rom loader call")
    write(init_c, text)


def patch_platform(proj):
    """Swap the desktop platform layer for the Switch one."""
    runtime_src = os.path.join(proj, "runtime", "src")
    desktop = os.path.join(runtime_src, "platform_sdl.cpp")
    if not os.path.isfile(desktop):
        fail("[platform]: runtime/src/platform_sdl.cpp missing")
    os.remove(desktop)
    print("removed [platform_sdl.cpp] (desktop layer)")

    shutil.copyfile(os.path.join(SRC_SWITCH, "platform_switch.cpp"),
                    os.path.join(runtime_src, "platform_switch.cpp"))
    print("copied [platform_switch.cpp]")

    switch_dir = os.path.join(runtime_src, "switch")
    os.makedirs(switch_dir, exist_ok=True)
    for name in ("platform_switch.h", "rom_verify.h", "input_switch.h",
                 "widescreen.h", "widescreen.c", "save.h", "save.c",
                 "lifecycle.h", "presentation.h", "border.h", "border.c",
                 "border_sample.h", "set_nacp_local_comm_id.py"):
        shutil.copyfile(os.path.join(SRC_SWITCH, name),
                        os.path.join(switch_dir, name))
    print(f"copied [switch/ helpers] x13 -> runtime/src/switch/")

    link_dir = os.path.join(switch_dir, "link")
    os.makedirs(link_dir, exist_ok=True)
    for name in ("serial_link.h", "serial_link.c", "transport.h",
                 "transport_mem.h", "transport_mem.c", "link_config.h",
                 "link_packet.h", "link_packet.c", "link_net.h",
                 "link_net.c", "socket_transport.h", "socket_transport.c",
                 "ldn_transport.h", "ldn_transport.c"):
        shutil.copyfile(os.path.join(SRC_SWITCH, "link", name),
                        os.path.join(link_dir, name))
    print(f"copied [switch/link/ 2P] x14 -> runtime/src/switch/link/")

    imgui_dir = os.path.join(proj, "runtime", "vendor", "imgui")
    if os.path.isdir(imgui_dir):
        shutil.rmtree(imgui_dir)
        print("removed [vendor/imgui] (no menu on Switch)")
    vendor_dir = os.path.join(proj, "runtime", "vendor")
    if os.path.isdir(vendor_dir) and not os.listdir(vendor_dir):
        os.rmdir(vendor_dir)


def patch_cmake(proj):
    """Install the canonical Switch CMakeLists over the generated one."""
    shutil.copyfile(os.path.join(SRC_SWITCH, "CMakeLists.txt"),
                    os.path.join(proj, "CMakeLists.txt"))
    print("installed [CMakeLists.txt] (Switch, devkitA64)")


def check_no_rom_leak(proj):
    """Scan the patched tree for the ROM logo bytes (leak check, same as
    the CMake post-build check)."""
    for dirpath, dirnames, filenames in os.walk(proj):
        dirnames[:] = [d for d in dirnames if d != "build"]
        for name in filenames:
            path = os.path.join(dirpath, name)
            with open(path, "rb") as f:
                if ROM_LOGO_PREFIX in f.read():
                    fail(f"[rom leak]: ROM logo bytes found in {path}")
    print("rom leak check: clean (no Nintendo logo bytes in tree)")


def write_manifest(proj, src_proj, entry_point):
    manifest = {
        "patch": "patch_switch_project.py",
        "patch_version": PATCH_VERSION,
        "source_project": os.path.abspath(src_proj),
        "entry_point": entry_point,
        "rom": {
            "sha256": EXPECTED_ROM_SHA256,
            "size": EXPECTED_ROM_SIZE,
            "crc32": 0x69989152,  # 1771606354 decimal; "69989152" in notes is hex
        },
        "changes": [
            "stripped embedded ROM bytes from *_rom.c (buffer filled at startup)",
            "injected switch_fill_rom() call in generated *_init",
            "replaced runtime/src/platform_sdl.cpp with platform_switch.cpp",
            "copied src/switch/ pure helpers to runtime/src/switch/",
            "copied src/switch/link/ (2P serial adapter + ldn/socket transports) to runtime/src/switch/link/",
            "copied set_nacp_local_comm_id.py (ldn LocalCommunicationId for the NACP)",
            "removed runtime/vendor/imgui",
            "installed src/switch/CMakeLists.txt (devkitA64, tetrisdx.nro)",
        ],
    }
    with open(os.path.join(proj, "PATCH_MANIFEST.json"), "w",
              encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")
    print("wrote [PATCH_MANIFEST.json]")


def copy_tree(src, dst):
    if os.path.isdir(dst):
        shutil.rmtree(dst)
    shutil.copytree(
        src, dst,
        ignore=shutil.ignore_patterns("build", "__pycache__", "*.pyc"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="only verify anchors, write nothing")
    parser.add_argument("--dry-run", action="store_true",
                        help="patch a temp copy and print the summary")
    parser.add_argument("--entry-point", default=EXPECTED_ENTRY_POINT,
                        help="gbrecomp --add-entry-point used (default 4:4000)")
    parser.add_argument("generated", nargs="?",
                        default=os.path.join(ROOT, "build",
                                             "generated-tetrisdx-4000"))
    parser.add_argument("output", nargs="?",
                        default=os.path.join(ROOT, "build", "switch"))
    args = parser.parse_args()

    if not os.path.isdir(args.generated):
        fail(f"generated project not found: {args.generated}")
    if os.path.abspath(args.generated) == os.path.abspath(args.output):
        fail("output must differ from the generated project dir")

    print(f"source: {args.generated}")
    verify_anchors(args.generated, args.entry_point)
    if args.check:
        print("CHECK OK: all anchors match, nothing written.")
        return 0

    workdir = args.output
    tmpdir = None
    if args.dry_run:
        tmpdir = tempfile.mkdtemp(prefix="tetrisdx-switch-dryrun-")
        workdir = os.path.join(tmpdir, "switch")
        print(f"dry-run: patching temp copy {workdir}")

    copy_tree(args.generated, workdir)
    print(f"copied generated project -> {workdir}")

    _, rom_sym = check_rom_stub_anchors(workdir)
    patch_rom_stub(workdir, rom_sym)
    patch_init(workdir, rom_sym)
    patch_platform(workdir)
    patch_cmake(workdir)
    check_no_rom_leak(workdir)
    write_manifest(workdir, args.generated, args.entry_point)

    if args.dry_run:
        print(f"DRY-RUN OK: patches apply cleanly; nothing written to "
              f"{args.output}")
        shutil.rmtree(tmpdir, ignore_errors=True)
        return 0

    print(f"OK: Switch project ready at {workdir}")
    print("Next: configure with the devkitPro toolchain and build the NRO "
          "(see src/switch/README.md).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
