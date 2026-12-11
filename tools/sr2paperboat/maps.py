"""Extract newly added world maps from Star Rod's relocated gAreas into paperboat-map-registry JSON."""

from __future__ import annotations

import struct
from typing import Any, Dict, List, Optional, Tuple

from .evt_lifter import LiftedScript, build_evt_bundle, lift_evt_script

US_VANILLA_AREAS_OFFSET = 0x06E900
US_MAIN_VRAM_DELTA = 0x80024C00  # ROM 0x1000 -> VRAM 0x80025C00
EXPANDED_ROM_BASE = 0x02800000
EXPANDED_VRAM_BASE = 0x80400000

AREA_CONFIG_FMT = ">4I"  # mapCount, mapsPtr, idPtr, namePtr
AREA_CONFIG_SIZE = 0x10
MAP_CONFIG_FMT = ">8I"  # id, settings, dmaStart, dmaEnd, dmaDest, bgName, init, songVariation
MAP_CONFIG_SIZE = 0x20


def _vram_to_rom(vram: int, rom_len: int) -> int:
    if EXPANDED_VRAM_BASE <= vram < EXPANDED_VRAM_BASE + (rom_len - EXPANDED_ROM_BASE):
        return EXPANDED_ROM_BASE + (vram - EXPANDED_VRAM_BASE)
    if 0x80025C00 <= vram < 0x80100000:
        return vram - US_MAIN_VRAM_DELTA
    return -1


def _read_cstr(rom: bytes | bytearray, vram: int) -> str:
    if vram == 0:
        return ""
    off = _vram_to_rom(vram, len(rom))
    if off < 0 or off >= len(rom):
        return ""
    end = rom.find(b"\x00", off, min(len(rom), off + 32))
    if end == -1:
        return ""
    return rom[off:end].decode("ascii", errors="ignore")


def find_areas_offset(rom: bytes | bytearray, default_offset: int = US_VANILLA_AREAS_OFFSET) -> int:
    """Locate gAreas, auto-detecting Star Rod's relocated AreaConfig table in expanded ROM."""
    if len(rom) > EXPANDED_ROM_BASE + 0x1000:
        search_end = min(len(rom) - 0x40, EXPANDED_ROM_BASE + 0x20000)
        for off in range(EXPANDED_ROM_BASE, search_end, 4):
            mc0, m0, id0, n0 = struct.unpack_from(AREA_CONFIG_FMT, rom, off)
            mc1, m1, _id1, _n1 = struct.unpack_from(AREA_CONFIG_FMT, rom, off + 0x10)
            mc2, m2, _id2, _n2 = struct.unpack_from(AREA_CONFIG_FMT, rom, off + 0x20)
            if (
                8 <= mc0 <= 40
                and 20 <= mc1 <= 80
                and 1 <= mc2 <= 10
                and EXPANDED_VRAM_BASE <= m0 < 0x80480000
                and EXPANDED_VRAM_BASE <= m1 < 0x80480000
                and EXPANDED_VRAM_BASE <= m2 < 0x80480000
                and EXPANDED_VRAM_BASE <= id0 < 0x80480000
            ):
                return off
    return default_offset


def parse_areas_from_rom(
    rom: bytes | bytearray,
    areas_offset: Optional[int] = None,
    max_areas: int = 32,
) -> Dict[str, Dict[str, Any]]:
    """Parse AreaConfig/MapConfig entries into {map_id: {areaID, mapID, id, bgName, songVariation, ...}}."""
    if areas_offset is None:
        areas_offset = find_areas_offset(rom)

    maps: Dict[str, Dict[str, Any]] = {}
    rom_len = len(rom)

    for area_id in range(max_areas):
        a_off = areas_offset + area_id * AREA_CONFIG_SIZE
        if a_off + AREA_CONFIG_SIZE > rom_len:
            break
        map_count, maps_vram, _id_vram, _name_vram = struct.unpack_from(AREA_CONFIG_FMT, rom, a_off)
        if map_count == 0 or maps_vram == 0 or map_count > 128:
            break
        m_base = _vram_to_rom(maps_vram, rom_len)
        if m_base < 0:
            break

        for map_id in range(map_count):
            m_off = m_base + map_id * MAP_CONFIG_SIZE
            if m_off + MAP_CONFIG_SIZE > rom_len:
                break
            id_vram, settings_vram, dma_start, dma_end, dma_dest, bg_vram, _init, song_var = struct.unpack_from(
                MAP_CONFIG_FMT, rom, m_off
            )
            map_name = _read_cstr(rom, id_vram)
            if not map_name or len(map_name) > 15:
                continue
            bg_name = _read_cstr(rom, bg_vram)

            entries: List[List[float]] = []
            tattle_msg = 0
            # Parse MapSettings (0x40 bytes, include/map.h):
            #   0x10: main, 0x14: entryList, 0x18: entryCount, 0x3C: tattle.msgID
            if dma_start > 0 and dma_end > dma_start and dma_end <= rom_len and dma_dest <= settings_vram < dma_dest + (dma_end - dma_start):
                s_off = dma_start + (settings_vram - dma_dest)
                if s_off + 0x40 <= dma_end:
                    entry_list_vram, entry_count = struct.unpack_from(">Ii", rom, s_off + 0x14)
                    tattle_msg = struct.unpack_from(">i", rom, s_off + 0x3C)[0]
                    if 0 < entry_count <= 32 and dma_dest <= entry_list_vram < dma_dest + (dma_end - dma_start):
                        e_off = dma_start + (entry_list_vram - dma_dest)
                        for e_idx in range(entry_count):
                            if e_off + (e_idx + 1) * 16 <= dma_end:
                                x, y, z, yaw = struct.unpack_from(">4f", rom, e_off + e_idx * 16)
                                entries.append([round(x, 3), round(y, 3), round(z, 3), round(yaw, 3)])

            maps[map_name] = {
                "areaID": area_id,
                "mapID": map_id,
                "id": map_name,
                "bgName": bg_name,
                "songVariation": song_var,
                "tattleMsg": tattle_msg,
                "entries": entries,
            }

    return maps


def diff_added_maps(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    api_symbols: Optional[Dict[int, str]] = None,
) -> Tuple[Dict[str, Any], Dict[str, Any], int, int]:
    """Return (map_registry_json, evt_bundle_json, added_map_count, lifted_script_count)."""
    v_maps = parse_areas_from_rom(vanilla_rom, US_VANILLA_AREAS_OFFSET)
    p_maps = parse_areas_from_rom(patched_rom)

    areas_offset = find_areas_offset(patched_rom)
    rom_len = len(patched_rom)
    lifted_scripts: List[LiftedScript] = []
    added_entries: List[Dict[str, Any]] = []

    # Build lookup of (area_id, map_id) -> DMA segment & main VRAM for added maps
    seg_info: Dict[str, Tuple[int, int, int, int]] = {}
    for area_id in range(32):
        a_off = areas_offset + area_id * AREA_CONFIG_SIZE
        if a_off + AREA_CONFIG_SIZE > rom_len:
            break
        map_count, maps_vram, _id_v, _n_v = struct.unpack_from(AREA_CONFIG_FMT, patched_rom, a_off)
        if map_count == 0 or maps_vram == 0 or map_count > 128:
            break
        m_base = _vram_to_rom(maps_vram, rom_len)
        if m_base < 0:
            break
        for map_id in range(map_count):
            m_off = m_base + map_id * MAP_CONFIG_SIZE
            if m_off + MAP_CONFIG_SIZE > rom_len:
                break
            id_v, set_v, ds, de, dd, _bg_v, _init, _sv = struct.unpack_from(MAP_CONFIG_FMT, patched_rom, m_off)
            name = _read_cstr(patched_rom, id_v)
            if name and name not in v_maps and ds > 0 and de > ds and de <= rom_len:
                if dd <= set_v < dd + (de - ds):
                    s_off = ds + (set_v - dd)
                    if s_off + 0x14 <= de:
                        main_v = struct.unpack_from(">I", patched_rom, s_off + 0x10)[0]
                        if dd <= main_v < dd + (de - ds):
                            seg_info[name] = (ds, de, dd, main_v)

    for name in sorted(p_maps.keys()):
        if name in v_maps:
            continue
        entry = dict(p_maps[name])
        if name in seg_info:
            ds, de, dd, main_v = seg_info[name]
            seg_bytes = patched_rom[ds:de]
            # Recursively lift Main + child scripts within this map segment
            queue = [(main_v, f"{name}_main")]
            seen_vrams = {main_v: f"{name}_main"}
            idx = 0
            while idx < len(queue) and len(queue) < 64:
                cur_v, cur_name = queue[idx]
                idx += 1
                try:
                    ls = lift_evt_script(
                        seg_bytes,
                        cur_v - dd,
                        name=cur_name,
                        api_symbols=api_symbols,
                        script_names=seen_vrams,
                    )
                except ValueError:
                    continue
                # Rewrite any newly discovered child script names deterministically
                for child_v in ls.referenced_scripts:
                    if dd <= child_v < dd + (de - ds) and child_v not in seen_vrams:
                        child_name = f"{name}_evt_{child_v:08x}"
                        seen_vrams[child_v] = child_name
                        queue.append((child_v, child_name))
                # Update relocs with final child script names
                for rel in ls.relocs:
                    if rel["kind"] == "script" and rel["target"].startswith("evt_"):
                        try:
                            addr = int(rel["target"][4:], 16)
                            if addr in seen_vrams:
                                rel["target"] = seen_vrams[addr]
                        except ValueError:
                            pass
                lifted_scripts.append(ls)
            if any(s.name == f"{name}_main" for s in lifted_scripts):
                entry["mainScript"] = f"{name}_main"
        added_entries.append(entry)

    map_registry = {
        "format": "paperboat-map-registry",
        "version": 1,
        "maps": added_entries,
    }
    evt_bundle = build_evt_bundle(lifted_scripts)
    return map_registry, evt_bundle, len(added_entries), len(lifted_scripts)
