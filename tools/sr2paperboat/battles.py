"""Extract newly added battle formations & stages from Star Rod's relocated gBattleAreas."""

from __future__ import annotations

import struct
from typing import Any, Dict, List, Tuple

from .actors import (
    ACTOR_BP_FMT,
    ACTOR_BP_SIZE,
    BATTLE_AREA_COUNT,
    BATTLE_AREA_FMT,
    BATTLE_AREA_SIZE,
    BATTLE_AREA_VRAM,
    BATTLE_FMT,
    BATTLE_SIZE,
    FORMATION_ROW_FMT,
    FORMATION_ROW_SIZE,
    US_BATTLE_AREAS_OFFSET,
    find_battle_areas_offset,
)

STAGE_FMT = ">IIIIIIIIiIi"  # 0x2C bytes; fields up to 0x28: texture, shape, hit, pre, post, bg, fg, ...


def _vram_to_rom(vram: int, dma_start: int, dma_end: int, dma_dest: int) -> int:
    seg_len = dma_end - dma_start
    if dma_dest <= vram < dma_dest + seg_len:
        return dma_start + (vram - dma_dest)
    return -1


def _read_cstr_seg(rom: bytes | bytearray, vram: int, dma_start: int, dma_end: int, dma_dest: int) -> str:
    if vram == 0:
        return ""
    off = _vram_to_rom(vram, dma_start, dma_end, dma_dest)
    if off < 0 or off >= len(rom):
        return ""
    end = rom.find(b"\x00", off, min(len(rom), off + 32))
    if end == -1:
        return ""
    return rom[off:end].decode("ascii", errors="ignore")


def parse_battle_counts(rom: bytes | bytearray, battle_areas_offset: int, area_count: int) -> Dict[int, int]:
    """Return {areaIdx: numBattles} for each valid BattleArea."""
    counts: Dict[int, int] = {}
    rom_len = len(rom)
    for k in range(area_count):
        ba_off = battle_areas_offset + k * BATTLE_AREA_SIZE
        if ba_off + BATTLE_AREA_SIZE > rom_len:
            break
        _name, ds, de, dd, btls_vram, _stgs, _unk, _dmat = struct.unpack_from(BATTLE_AREA_FMT, rom, ba_off)
        if dd != BATTLE_AREA_VRAM:
            break
        if ds == 0 or de <= ds or de > rom_len or btls_vram == 0:
            counts[k] = 0
            continue
        bo = _vram_to_rom(btls_vram, ds, de, dd)
        if bo < 0:
            counts[k] = 0
            continue
        n = 0
        while n < 128 and bo + BATTLE_SIZE <= de:
            b_name, fsize, _fptr, _sptr, _ob = struct.unpack_from(BATTLE_FMT, rom, bo)
            bo += BATTLE_SIZE
            if b_name == 0 and fsize == 0:
                break
            n += 1
        counts[k] = n
    return counts


def diff_added_battles(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
) -> Tuple[Dict[str, Any], int]:
    """Extract battles added beyond vanilla counts in each BattleArea into paperboat-battle-registry JSON."""
    v_off = find_battle_areas_offset(vanilla_rom, US_BATTLE_AREAS_OFFSET)
    p_off = find_battle_areas_offset(patched_rom, US_BATTLE_AREAS_OFFSET)
    v_counts = parse_battle_counts(vanilla_rom, v_off, BATTLE_AREA_COUNT)

    rom_len = len(patched_rom)
    stages: Dict[str, Dict[str, Any]] = {}
    battles: List[Dict[str, Any]] = []

    for area_idx in range(64):
        ba_off = p_off + area_idx * BATTLE_AREA_SIZE
        if ba_off + BATTLE_AREA_SIZE > rom_len:
            break
        _name, ds, de, dd, btls_vram, _stgs_vram, _unk, _dmat = struct.unpack_from(
            BATTLE_AREA_FMT, patched_rom, ba_off
        )
        if dd != BATTLE_AREA_VRAM:
            break
        if ds == 0 or de <= ds or de > rom_len or btls_vram == 0:
            continue

        bo = _vram_to_rom(btls_vram, ds, de, dd)
        if bo < 0:
            continue

        v_limit = v_counts.get(area_idx, 0)
        for btl_idx in range(128):
            if bo + BATTLE_SIZE > de:
                break
            b_name, fsize, fptr, sptr, _ob = struct.unpack_from(BATTLE_FMT, patched_rom, bo)
            bo += BATTLE_SIZE
            if b_name == 0 and fsize == 0:
                break
            if btl_idx < v_limit:
                continue
            if fsize <= 0 or fsize > 16 or fptr == 0:
                continue

            fo = _vram_to_rom(fptr, ds, de, dd)
            if fo < 0:
                continue

            formation: List[Dict[str, Any]] = []
            for r in range(fsize):
                ro = fo + r * FORMATION_ROW_SIZE
                if ro + FORMATION_ROW_SIZE > de:
                    break
                aptr, home, prio, var0, var1, var2, var3 = struct.unpack_from(FORMATION_ROW_FMT, patched_rom, ro)
                ao = _vram_to_rom(aptr, ds, de, dd)
                if ao < 0 or ao + ACTOR_BP_SIZE > de:
                    continue
                unpacked = struct.unpack_from(ACTOR_BP_FMT, patched_rom, ao)
                actor_type = unpacked[2]
                row_entry: Dict[str, Any] = {
                    "actorType": actor_type,
                    "priority": prio,
                    "var0": var0,
                    "var1": var1,
                    "var2": var2,
                    "var3": var3,
                }
                if dd <= home < dd + (de - ds):
                    ho = _vram_to_rom(home, ds, de, dd)
                    if ho >= 0 and ho + 12 <= de:
                        hx, hy, hz = struct.unpack_from(">iii", patched_rom, ho)
                        row_entry["homePos"] = [hx, hy, hz]
                else:
                    row_entry["homeIndex"] = home
                formation.append(row_entry)

            if not formation:
                continue

            stage_id = ""
            if sptr != 0:
                so = _vram_to_rom(sptr, ds, de, dd)
                if so >= 0 and so + 0x28 <= de:
                    tex_v, shp_v, hit_v, _pre, _post, bg_v = struct.unpack_from(">6I", patched_rom, so)
                    shp = _read_cstr_seg(patched_rom, shp_v, ds, de, dd)
                    if shp:
                        stage_id = shp
                        if stage_id not in stages:
                            stages[stage_id] = {
                                "texture": _read_cstr_seg(patched_rom, tex_v, ds, de, dd),
                                "shape": shp,
                                "hit": _read_cstr_seg(patched_rom, hit_v, ds, de, dd),
                                "bg": _read_cstr_seg(patched_rom, bg_v, ds, de, dd),
                            }

            battle_id = (area_idx << 8) | btl_idx
            battles.append(
                {
                    "battleID": battle_id,
                    "name": f"mod_btl_{area_idx:02X}_{btl_idx:02X}",
                    "stageId": stage_id,
                    "formation": formation,
                }
            )

    payload = {
        "format": "paperboat-battle-registry",
        "version": 1,
        "stages": stages,
        "battles": battles,
    }
    return payload, len(battles)
