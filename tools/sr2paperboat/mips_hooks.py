"""Extract and classify Expanded-RAM MIPS J/JAL hooks from Star Rod PMSR records."""

from __future__ import annotations

import struct
from dataclasses import dataclass
from typing import Any, Dict, List, Optional

from .pmsr import PatchRecord

# Approximate US 1.0 ROM clusters for classifying Star Rod hook sites.
HOOK_CLUSTERS = [
    (0x001000, 0x00A000, "boot_dma_boilerplate"),
    (0x00A000, 0x062000, "core_engine"),
    (0x062000, 0x0CA000, "world_and_tables"),
    (0x0CA000, 0x100000, "menus_and_hud"),
    (0x100000, 0x160000, "battle_menus_and_commands"),
    (0x160000, 0x19E000, "battle_damage_and_calc"),
    (0x19E000, 0x2AC000, "battle_moves_and_badges"),
    (0x2AC000, 0x500000, "battle_areas"),
    (0x500000, 0x900000, "world_areas"),
]


@dataclass(frozen=True)
class MipsHook:
    rom_offset: int
    vram_hint: Optional[int]
    mnemonic: str
    target: int
    cluster: str
    record_length: int

    def to_dict(self) -> Dict[str, Any]:
        return {
            "romOffset": f"0x{self.rom_offset:06x}",
            "vramHint": f"0x{self.vram_hint:08x}" if self.vram_hint is not None else None,
            "mnemonic": self.mnemonic,
            "target": f"0x{self.target:08x}",
            "cluster": self.cluster,
            "recordLength": self.record_length,
        }


def _classify_cluster(rom_offset: int) -> str:
    for start, end, name in HOOK_CLUSTERS:
        if start <= rom_offset < end:
            return name
    return "other"


def extract_mips_hooks(records: List[PatchRecord]) -> List[MipsHook]:
    """Return every MIPS J/JAL instruction in <0x900000 jumping into Expanded RAM."""
    hooks: List[MipsHook] = []
    for rec in records:
        if not (0x001000 <= rec.offset < 0x900000):
            continue
        align = (4 - (rec.offset % 4)) % 4
        for i in range(align, rec.length - 3, 4):
            word = struct.unpack_from(">I", rec.data, i)[0]
            op = word >> 26
            if op not in (2, 3):
                continue
            target = 0x80000000 | ((word & 0x03FFFFFF) << 2)
            if not (0x80400000 <= target < 0x80800000):
                continue
            off = rec.offset + i
            # US 1.0 main segment maps ROM 0x1000 -> VRAM 0x80025C00 (+0x80024C00).
            vram_hint = (off + 0x80024C00) if off < 0xCA000 else None
            hooks.append(
                MipsHook(
                    rom_offset=off,
                    vram_hint=vram_hint,
                    mnemonic="JAL" if op == 3 else "J",
                    target=target,
                    cluster=_classify_cluster(off),
                    record_length=rec.length,
                )
            )
    hooks.sort(key=lambda h: h.rom_offset)
    return hooks


def summarize_hooks_by_cluster(hooks: List[MipsHook]) -> Dict[str, int]:
    counts: Dict[str, int] = {}
    for h in hooks:
        counts[h.cluster] = counts.get(h.cluster, 0) + 1
    return counts
