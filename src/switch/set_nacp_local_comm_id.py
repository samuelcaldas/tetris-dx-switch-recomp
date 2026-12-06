#!/usr/bin/env python3
"""Write the Tetris DX LocalCommunicationId into a generated NACP file.

Usage:
    set_nacp_local_comm_id.py <nacp_path> [<local_comm_id_hex>] [<index>]

The NACP (control.nacp, "nn::ns::ApplicationControlProperty") is
0x4000 bytes; its LocalCommunicationId array (8x u64) lives at offset
0x30B0 (switchbrew.org/wiki/NACP). libnx exposes the same field as
NacpStruct.local_communication_id[8].

The ldn service requires the id used in LdnNetworkConfig.intent_id to
be one of the NACP entries when given explicitly (switchbrew.org/wiki/
LDN_services, IntentId). The default id is the one pinned in
src/switch/link/link_config.h (TETRISDX_LINK_LOCAL_COMMUNICATION_ID).

This script only patches the 8 bytes at 0x30B0 + index*8; it verifies
the file size first and refuses anything else. It is run by the Switch
CMakeLists after nacptool --create, before elf2nro embeds the NACP.
"""
import struct
import sys

NACP_SIZE = 0x4000
LOCAL_COMM_ID_OFFSET = 0x30B0
LOCAL_COMM_ID_COUNT = 8
DEFAULT_ID = 0x01005444584C0000


def main(argv):
    if len(argv) < 2 or len(argv) > 4:
        print(__doc__, file=sys.stderr)
        return 2
    path = argv[1]
    try:
        local_id = int(argv[2], 0) if len(argv) > 2 else DEFAULT_ID
    except ValueError:
        print(f"bad local communication id: {argv[2]}", file=sys.stderr)
        return 2
    index = int(argv[3], 0) if len(argv) > 3 else 0
    if not 0 <= index < LOCAL_COMM_ID_COUNT:
        print(f"index out of range: {index}", file=sys.stderr)
        return 2
    with open(path, "r+b") as f:
        data = f.read()
        if len(data) != NACP_SIZE:
            print(f"refusing: {path} is {len(data)} bytes, want "
                  f"{NACP_SIZE}", file=sys.stderr)
            return 1
        off = LOCAL_COMM_ID_OFFSET + index * 8
        f.seek(off)
        f.write(struct.pack("<Q", local_id))
    print(f"{path}: LocalCommunicationId[{index}] = 0x{local_id:016X}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
