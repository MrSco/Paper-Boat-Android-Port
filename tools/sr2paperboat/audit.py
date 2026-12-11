"""Audit a Star Rod .mod file: region breakdown, MIPS hook inventory, expansion stats."""

from __future__ import annotations

import struct
from collections import Counter
from typing import Any, Dict, List, Tuple

from .pmsr import PatchRecord

US_ROM_REGIONS: List[Tuple[int, int, str]] = [
    (0x00000000, 0x00001000, "header_boot"),
    (0x00001000, 0x000CA000, "main_engine_code_and_tables"),
    (0x000CA000, 0x001A6000, "battle_engine_and_common"),
    (0x001A6000, 0x002AC000, "battle_moves_actions_menus"),
    (0x002AC000, 0x00500000, "battle_areas"),
    (0x00500000, 0x00900000, "world_areas"),
    (0x00900000, 0x00E00000, "sprites_and_effects"),
    (0x00E00000, 0x01900000, "audio_and_misc"),
    (0x01900000, 0x01E40000, "messages_fonts_textures"),
    (0x01E40000, 0x02800000, "mapfs"),
    (0x02800000, 0x04000000, "star_rod_expanded_rom"),
]


def audit_pmsr_records(records: List[PatchRecord]) -> Dict[str, Any]:
    """Produce a structured audit report from parsed PMSR PatchRecords."""
    regions: Dict[str, Dict[str, int]] = {
        name: {"patches": 0, "bytes": 0} for _, _, name in US_ROM_REGIONS
    }
    max_end = 0
    core_j_targets: Counter[int] = Counter()
    all_high_ram_targets: Counter[int] = Counter()
    expanded_yay0_blobs = 0

    for rec in records:
        if rec.end > max_end:
            max_end = rec.end

        placed = False
        for start, end, name in US_ROM_REGIONS:
            if start <= rec.offset < end:
                regions[name]["patches"] += 1
                regions[name]["bytes"] += rec.length
                placed = True
                break
        if not placed:
            regions.setdefault("other", {"patches": 0, "bytes": 0})
            regions["other"]["patches"] += 1
            regions["other"]["bytes"] += rec.length

        # Scan for MIPS J (opcode 2) and JAL (opcode 3) hooks into Expanded RAM (0x80400000..0x807FFFFF)
        if 0x00001000 <= rec.offset < 0x00900000:
            align = (4 - (rec.offset % 4)) % 4
            for i in range(align, rec.length - 3, 4):
                word = struct.unpack_from(">I", rec.data, i)[0]
                op = word >> 26
                if op in (2, 3):
                    target = 0x80000000 | ((word & 0x03FFFFFF) << 2)
                    if 0x80400000 <= target < 0x80800000:
                        all_high_ram_targets[target] += 1
                        if rec.offset < 0x002AC000:
                            core_j_targets[target] += 1

        if rec.offset >= 0x02800000:
            expanded_yay0_blobs += rec.data.count(b"Yay0")

    return {
        "recordCount": len(records),
        "totalPatchedBytes": sum(r.length for r in records),
        "maxPatchedRomEnd": max_end,
        "regions": regions,
        "mipsHooks": {
            "coreEngineHookCount": sum(core_j_targets.values()),
            "coreEngineUniqueTargets": len(core_j_targets),
            "allCodeHookCount": sum(all_high_ram_targets.values()),
            "allCodeUniqueTargets": len(all_high_ram_targets),
            "targets": [f"0x{t:08x}" for t in sorted(all_high_ram_targets.keys())],
        },
        "expandedRom": {
            "embeddedYay0Blobs": expanded_yay0_blobs,
        },
    }


def format_audit_summary(report: Dict[str, Any]) -> str:
    """Format an audit report dict for human-readable terminal output."""
    lines = [
        f"PMSR records: {report['recordCount']} ({report['totalPatchedBytes']:,} bytes)",
        f"Max ROM end:  0x{report['maxPatchedRomEnd']:08x} ({report['maxPatchedRomEnd'] / (1024 * 1024):.2f} MiB)",
        "",
        "Region breakdown:",
    ]
    for name, info in report["regions"].items():
        if info["patches"] == 0:
            continue
        lines.append(
            f"  {info['patches']:5d} patches | {info['bytes']:10,d} bytes | {name}"
        )

    hooks = report["mipsHooks"]
    lines.extend(
        [
            "",
            f"Expanded-RAM MIPS hooks (core < 0x2AC000): {hooks['coreEngineHookCount']} refs -> {hooks['coreEngineUniqueTargets']} unique targets",
            f"Expanded-RAM MIPS hooks (all  < 0x900000): {hooks['allCodeHookCount']} refs -> {hooks['allCodeUniqueTargets']} unique targets",
            f"Embedded Yay0 blobs in expanded ROM:       {report['expandedRom']['embeddedYay0Blobs']}",
        ]
    )
    return "\n".join(lines)
