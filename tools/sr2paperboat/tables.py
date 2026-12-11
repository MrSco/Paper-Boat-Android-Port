"""Extract sparse gItemTable and gMoveTable diffs from US 1.0 Paper Mario ROMs."""

from __future__ import annotations

import struct
from typing import Any, Dict, Tuple

# Canonical Paper Mario (USA 1.0) table parameters.
NUM_ITEMS = 365
ITEM_STRUCT_FMT = ">ihhih2siiHBbb3s"  # sizeof(ItemData) == 0x20
ITEM_STRUCT_SIZE = struct.calcsize(ITEM_STRUCT_FMT)
assert ITEM_STRUCT_SIZE == 0x20

NUM_MOVES = 185
MOVE_STRUCT_FMT = ">iiiibbbB"  # sizeof(MoveData) == 0x14
MOVE_STRUCT_SIZE = struct.calcsize(MOVE_STRUCT_FMT)
assert MOVE_STRUCT_SIZE == 0x14

# Canonical Paper Mario (USA 1.0) ROM offsets (verified against baserom.us.z64).
US_ITEM_TABLE_OFFSET = 0x062CE0  # VRAM 0x800878E0
US_MOVE_TABLE_OFFSET = 0x06A460  # VRAM 0x8008F060

# Star Rod remaps hudElemID to the item's own index; PaperBoat's vanilla HUD table
# does not share that mapping, so hudElemID must not be copied blindly.
EXCLUDED_ITEM_FIELDS = {"hudElemID"}
MSG_FIELDS = {"nameMsg", "fullDescMsg", "shortDescMsg"}
STAR_ROD_CUSTOM_MSG_SECTION = 0x2F


def unpack_item(buf: bytes | bytearray, offset: int) -> Dict[str, int]:
    (
        name_msg,
        hud_elem_id,
        sort_value,
        target_flags,
        sell_value,
        _pad0,
        full_desc_msg,
        short_desc_msg,
        type_flags,
        move_id,
        potency_a,
        potency_b,
        _pad1,
    ) = struct.unpack_from(ITEM_STRUCT_FMT, buf, offset)
    return {
        "nameMsg": name_msg,
        "hudElemID": hud_elem_id,
        "sortValue": sort_value,
        "targetFlags": target_flags,
        "sellValue": sell_value,
        "fullDescMsg": full_desc_msg,
        "shortDescMsg": short_desc_msg,
        "typeFlags": type_flags,
        "moveID": move_id,
        "potencyA": potency_a,
        "potencyB": potency_b,
    }


def unpack_move(buf: bytes | bytearray, offset: int) -> Dict[str, int]:
    (
        name_msg,
        flags,
        short_desc_msg,
        full_desc_msg,
        category,
        cost_fp,
        cost_bp,
        action_tip,
    ) = struct.unpack_from(MOVE_STRUCT_FMT, buf, offset)
    return {
        "nameMsg": name_msg,
        "flags": flags,
        "shortDescMsg": short_desc_msg,
        "fullDescMsg": full_desc_msg,
        "category": category,
        "costFP": cost_fp,
        "costBP": cost_bp,
        "actionTip": action_tip,
    }


def verify_us_item_table(vanilla_rom: bytes, table_offset: int = US_ITEM_TABLE_OFFSET) -> None:
    """Fail fast if table_offset does not point at the canonical US 1.0 gItemTable."""
    if table_offset + 3 * ITEM_STRUCT_SIZE > len(vanilla_rom):
        raise ValueError("Vanilla ROM too small to contain gItemTable.")
    i0 = unpack_item(vanilla_rom, table_offset)
    i1 = unpack_item(vanilla_rom, table_offset + ITEM_STRUCT_SIZE)
    i2 = unpack_item(vanilla_rom, table_offset + 2 * ITEM_STRUCT_SIZE)
    if (i0["hudElemID"], i1["hudElemID"], i2["hudElemID"]) != (320, 56, 57):
        raise ValueError(
            f"gItemTable signature mismatch at 0x{table_offset:x}: "
            f"got hudElemIDs ({i0['hudElemID']}, {i1['hudElemID']}, {i2['hudElemID']}), expected (320, 56, 57)."
        )


def verify_us_move_table(vanilla_rom: bytes, table_offset: int = US_MOVE_TABLE_OFFSET) -> None:
    """Fail fast if table_offset does not point at the canonical US 1.0 gMoveTable."""
    if table_offset + MOVE_STRUCT_SIZE > len(vanilla_rom):
        raise ValueError("Vanilla ROM too small to contain gMoveTable.")
    m0 = unpack_move(vanilla_rom, table_offset)
    if m0["actionTip"] != 0xFF or m0["nameMsg"] != 0:
        raise ValueError(
            f"gMoveTable signature mismatch at 0x{table_offset:x}: "
            f"got move[0] nameMsg={m0['nameMsg']}, actionTip=0x{m0['actionTip']:02x}."
        )


def diff_item_table(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    table_offset: int = US_ITEM_TABLE_OFFSET,
    *,
    verify_signature: bool = True,
    skip_custom_msg_section: bool = True,
) -> Tuple[Dict[str, Any], int]:
    """Return a paperboat-item-table JSON dict containing only safe modified entries."""
    if verify_signature:
        verify_us_item_table(vanilla_rom, table_offset)

    diffs: Dict[str, Dict[str, int]] = {}
    for item_id in range(NUM_ITEMS):
        off = table_offset + item_id * ITEM_STRUCT_SIZE
        if off + ITEM_STRUCT_SIZE > len(vanilla_rom) or off + ITEM_STRUCT_SIZE > len(patched_rom):
            break
        v = unpack_item(vanilla_rom, off)
        p = unpack_item(patched_rom, off)
        delta: Dict[str, int] = {}
        for k in p:
            if k in EXCLUDED_ITEM_FIELDS or p[k] == v[k]:
                continue
            if skip_custom_msg_section and k in MSG_FIELDS and ((p[k] >> 16) & 0xFFFF) == STAR_ROD_CUSTOM_MSG_SECTION:
                continue
            delta[k] = p[k]
        if delta:
            diffs[str(item_id)] = delta

    payload = {
        "format": "paperboat-item-table",
        "version": 1,
        "items": diffs,
    }
    return payload, len(diffs)


def diff_move_table(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    table_offset: int = US_MOVE_TABLE_OFFSET,
    *,
    verify_signature: bool = True,
    skip_custom_msg_section: bool = True,
) -> Tuple[Dict[str, Any], int]:
    """Return a paperboat-move-table JSON dict containing only safe modified entries."""
    if verify_signature:
        verify_us_move_table(vanilla_rom, table_offset)

    diffs: Dict[str, Dict[str, int]] = {}
    for move_id in range(NUM_MOVES):
        off = table_offset + move_id * MOVE_STRUCT_SIZE
        if off + MOVE_STRUCT_SIZE > len(vanilla_rom) or off + MOVE_STRUCT_SIZE > len(patched_rom):
            break
        v = unpack_move(vanilla_rom, off)
        p = unpack_move(patched_rom, off)
        delta: Dict[str, int] = {}
        for k in p:
            if p[k] == v[k]:
                continue
            if skip_custom_msg_section and k in MSG_FIELDS and ((p[k] >> 16) & 0xFFFF) == STAR_ROD_CUSTOM_MSG_SECTION:
                continue
            delta[k] = p[k]
        if delta:
            diffs[str(move_id)] = delta

    payload = {
        "format": "paperboat-move-table",
        "version": 1,
        "moves": diffs,
    }
    return payload, len(diffs)
