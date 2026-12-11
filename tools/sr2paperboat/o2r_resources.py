"""Pack native libultraship O2R binary Blob resources and extract PM64 messages."""

from __future__ import annotations

import struct
from typing import Dict, Tuple

# libultraship Ship::ResourceType::Blob ("OBLB") and 64-byte OTR binary header.
OTR_HEADER_SIZE = 64
OTR_ENDIAN_LITTLE = 0
OTR_RESOURCE_TYPE_BLOB = 0x4F424C42

# Canonical Paper Mario (USA 1.0) message block ROM offset.
US_MSG_ROM_START = 0x01B83000


def pack_o2r_blob(payload: bytes) -> bytes:
    """Wrap raw bytes in a libultraship ResourceFactoryBinaryBlobV0 (.o2r) binary container."""
    header = bytearray(OTR_HEADER_SIZE)
    struct.pack_into(
        "<BBHIIQ",
        header,
        0,
        OTR_ENDIAN_LITTLE,
        1,  # isCustom
        0,  # reserved
        OTR_RESOURCE_TYPE_BLOB,
        0,  # ResourceVersion V0
        0xDEADBEEFDEADBEEF,  # asset ID
    )
    return bytes(header) + struct.pack("<I", len(payload)) + payload


def parse_message_table(
    rom: bytes | bytearray,
    base: int = US_MSG_ROM_START,
) -> Dict[Tuple[int, int], bytes]:
    """Parse vanilla or Star Rod message sections at `base` into {(section, index): bytes}."""
    if base + 8 > len(rom):
        raise ValueError("ROM is too small to contain the message section table.")

    sec_offs = []
    i = 0
    limit_off = 0x400
    while i * 4 < limit_off and base + (i + 1) * 4 <= len(rom):
        so = struct.unpack_from(">I", rom, base + i * 4)[0]
        if so == 0 or base + so >= len(rom):
            break
        sec_offs.append(so)
        if so < limit_off:
            limit_off = so
        i += 1

    msgs: Dict[Tuple[int, int], bytes] = {}
    for sec_idx, so in enumerate(sec_offs):
        next_so = sec_offs[sec_idx + 1] if sec_idx + 1 < len(sec_offs) else (len(rom) - base)
        idx = 0
        first_mo = 0
        while True:
            pos = base + so + idx * 4
            if pos >= base + next_so or pos + 4 > len(rom):
                break
            mo = struct.unpack_from(">I", rom, pos)[0]
            if mo == 0 or base + mo >= len(rom):
                break
            if idx == 0:
                first_mo = mo
            if first_mo > so and (so + idx * 4) >= first_mo:
                break
            abs_off = base + mo
            end = rom.find(b"\xfd", abs_off, min(len(rom), abs_off + 0x1000))
            if end != -1:
                msgs[(sec_idx, idx)] = bytes(rom[abs_off : end + 1])
            idx += 1

    return msgs


def extract_changed_message_blobs(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    base: int = US_MSG_ROM_START,
) -> Tuple[Dict[str, bytes], int, int]:
    """Return ({'messages/mod_SS_IIII': o2r_blob}, added_count, modified_count)."""
    v_msgs = parse_message_table(vanilla_rom, base)
    p_msgs = parse_message_table(patched_rom, base)

    blobs: Dict[str, bytes] = {}
    added = 0
    modified = 0
    for (sec, idx), data in p_msgs.items():
        v_data = v_msgs.get((sec, idx))
        if v_data is None:
            added += 1
        elif v_data != data:
            modified += 1
        else:
            continue
        path = f"messages/mod_{sec:02X}_{idx:04X}"
        blobs[path] = pack_o2r_blob(data)

    return blobs, added, modified
