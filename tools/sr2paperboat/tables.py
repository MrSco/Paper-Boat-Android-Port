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

# Default US 1.0 ROM offsets (verified against vanilla ROM before diffing).
US_ITEM_TABLE_OFFSET = 0x062A20
US_MOVE_TABLE_OFFSET = 0x0657C0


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


def diff_item_table(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    table_offset: int = US_ITEM_TABLE_OFFSET,
) -> Tuple[Dict[str, Any], int]:
    """Return a paperboat-item-table JSON dict containing only modified entries."""
    diffs: Dict[str, Dict[str, int]] = {}
    for item_id in range(NUM_ITEMS):
        off = table_offset + item_id * ITEM_STRUCT_SIZE
        if off + ITEM_STRUCT_SIZE > len(vanilla_rom) or off + ITEM_STRUCT_SIZE > len(patched_rom):
            break
        v = unpack_item(vanilla_rom, off)
        p = unpack_item(patched_rom, off)
        delta = {k: p[k] for k in p if p[k] != v[k]}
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
) -> Tuple[Dict[str, Any], int]:
    """Return a paperboat-move-table JSON dict containing only modified entries."""
    diffs: Dict[str, Dict[str, int]] = {}
    for move_id in range(NUM_MOVES):
        off = table_offset + move_id * MOVE_STRUCT_SIZE
        if off + MOVE_STRUCT_SIZE > len(vanilla_rom) or off + MOVE_STRUCT_SIZE > len(patched_rom):
            break
        v = unpack_move(vanilla_rom, off)
        p = unpack_move(patched_rom, off)
        delta = {k: p[k] for k in p if p[k] != v[k]}
        if delta:
            diffs[str(move_id)] = delta

    payload = {
        "format": "paperboat-move-table",
        "version": 1,
        "moves": diffs,
    }
    return payload, len(diffs)
