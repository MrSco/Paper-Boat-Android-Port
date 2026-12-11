"""Lift 32-bit N64 EVT bytecode into portable PaperBoat .pbevt.json bundles."""

from __future__ import annotations

import struct
from dataclasses import dataclass, field
from typing import Any, Dict, List, Mapping, Optional

# Canonical EVT opcodes (exact 0-indexed enum values from include/evt.h)
EVT_OP_END = 1
EVT_OP_USE_BUF = 48
EVT_OP_USE_FBUF = 54
EVT_OP_CALL = 67
EVT_OP_EXEC = 68
EVT_OP_EXEC_GET_TID = 69
EVT_OP_EXEC_WAIT = 70
EVT_OP_BIND_TRIGGER = 71
EVT_OP_JUMP = 74
EVT_OP_BIND_PADLOCK = 78

# Opcodes whose first argument (arg 0) is an N64 pointer to a child EvtScript.
SCRIPT_PTR_OPCODES = {
    EVT_OP_EXEC,
    EVT_OP_EXEC_GET_TID,
    EVT_OP_EXEC_WAIT,
    EVT_OP_BIND_TRIGGER,
    EVT_OP_JUMP,
    EVT_OP_BIND_PADLOCK,
}

# Opcodes whose first argument (arg 0) is an N64 pointer to a data buffer.
DATA_PTR_OPCODES = {
    EVT_OP_USE_BUF,
    EVT_OP_USE_FBUF,
}


def is_n64_ram_pointer(word: int) -> bool:
    u32 = word & 0xFFFFFFFF
    return 0x80000000 <= u32 < 0x80800000


@dataclass
class LiftedScript:
    name: str
    words: List[int] = field(default_factory=list)
    relocs: List[Dict[str, Any]] = field(default_factory=list)
    unresolved_calls: List[str] = field(default_factory=list)
    referenced_scripts: List[int] = field(default_factory=list)
    referenced_buffers: List[int] = field(default_factory=list)


def lift_evt_script(
    rom_or_segment: bytes | bytearray,
    start_offset: int,
    *,
    name: str,
    api_symbols: Optional[Mapping[int, str]] = None,
    script_names: Optional[Mapping[int, str]] = None,
    buffer_names: Optional[Mapping[int, str]] = None,
    max_words: int = 8192,
) -> LiftedScript:
    """Parse a 32-bit big-endian N64 EVT script and emit portable words + relocs."""
    api_symbols = api_symbols or {}
    script_names = script_names or {}
    buffer_names = buffer_names or {}

    result = LiftedScript(name=name)
    pos = start_offset
    limit = len(rom_or_segment)

    while len(result.words) < max_words and pos + 8 <= limit:
        op, argc = struct.unpack_from(">ii", rom_or_segment, pos)
        if argc < 0 or argc > 64 or pos + (2 + argc) * 4 > limit:
            raise ValueError(
                f"Malformed EVT command at offset 0x{pos:x}: op={op}, argc={argc}"
            )

        base_idx = len(result.words)
        result.words.append(op)
        result.words.append(argc)

        args: List[int] = []
        for i in range(argc):
            w = struct.unpack_from(">i", rom_or_segment, pos + (2 + i) * 4)[0]
            args.append(w)
            result.words.append(w)

        pos += (2 + argc) * 4

        if op == EVT_OP_CALL and argc >= 1:
            addr = args[0] & 0xFFFFFFFF
            word_idx = base_idx + 2
            sym = api_symbols.get(addr)
            if sym is not None:
                result.words[word_idx] = 0
                result.relocs.append(
                    {"wordIndex": word_idx, "kind": "api", "target": sym}
                )
            else:
                hex_addr = f"0x{addr:08x}"
                result.words[word_idx] = 0
                result.unresolved_calls.append(hex_addr)
                result.relocs.append(
                    {"wordIndex": word_idx, "kind": "api", "target": f"sub_{addr:08x}"}
                )
        elif op in SCRIPT_PTR_OPCODES and argc >= 1 and is_n64_ram_pointer(args[0]):
            addr = args[0] & 0xFFFFFFFF
            word_idx = base_idx + 2
            result.referenced_scripts.append(addr)
            target = script_names.get(addr, f"evt_{addr:08x}")
            result.words[word_idx] = 0
            result.relocs.append(
                {"wordIndex": word_idx, "kind": "script", "target": target}
            )
        elif op in DATA_PTR_OPCODES and argc >= 1 and is_n64_ram_pointer(args[0]):
            addr = args[0] & 0xFFFFFFFF
            word_idx = base_idx + 2
            result.referenced_buffers.append(addr)
            target = buffer_names.get(addr, f"buf_{addr:08x}")
            result.words[word_idx] = 0
            result.relocs.append(
                {"wordIndex": word_idx, "kind": "data", "target": target}
            )

        if op == EVT_OP_END:
            break

    return result


def build_evt_bundle(
    scripts: List[LiftedScript],
    buffers: Optional[Dict[str, List[int]]] = None,
) -> Dict[str, Any]:
    """Build a paperboat-evt-bundle JSON object compatible with RuntimeEvt::LoadBundleJson."""
    return {
        "format": "paperboat-evt-bundle",
        "version": 1,
        "buffers": buffers or {},
        "scripts": {
            s.name: {
                "words": s.words,
                "relocs": s.relocs,
            }
            for s in scripts
        },
    }
