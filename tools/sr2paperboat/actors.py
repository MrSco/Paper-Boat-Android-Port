"""Extract enemy ActorBlueprint stat diffs from US 1.0 gBattleAreas into paperboat-actor-blueprints JSON."""

from __future__ import annotations

import struct
from typing import Any, Dict, List, Tuple

US_BATTLE_AREAS_OFFSET = 0x070E30
BATTLE_AREA_COUNT = 47
BATTLE_AREA_FMT = ">8I"
BATTLE_AREA_SIZE = 0x20

BATTLE_FMT = ">IiIII"  # name, formationSize, formationPtr, stagePtr, onBattleStart
BATTLE_SIZE = 0x14

FORMATION_ROW_FMT = ">IIIIIII"  # actorPtr, home, priority, var0..var3
FORMATION_ROW_SIZE = 0x1C

# N64 US 1.0 ROM ActorBlueprint layout (0x28 bytes):
#   0x00: s32 flags
#   0x04: u8  pad / unk_04
#   0x05: u8  type
#   0x06: u8  level
#   0x07: u8  maxHP
#   0x08: s16 partCount
#   0x0A: 2B  pad
#   0x0C: u32 partsData, 0x10: u32 initScript, 0x14: u32 statusTable
#   0x18..0x1F: escape, airLift, hurricane, spook, upAndAway, spinSmashReq, powerBounce, coinReward
ACTOR_BP_FMT = ">iBBBBh2sIII8B8b"  # sizeof(ActorBlueprint) == 0x28
ACTOR_BP_SIZE = struct.calcsize(ACTOR_BP_FMT)
assert ACTOR_BP_SIZE == 0x28

SPIN_SMASH_IMMUNE_ROM = 255
SPIN_SMASH_IMMUNE_UI = 5
BATTLE_AREA_VRAM = 0x80218000


def find_battle_areas_offset(rom: bytes | bytearray, default_offset: int = US_BATTLE_AREAS_OFFSET) -> int:
    """Locate gBattleAreas, detecting Star Rod's relocated table in expanded ROM (>= 0x2800000)."""
    needle = struct.pack(">I", BATTLE_AREA_VRAM)
    if len(rom) > 0x02800000:
        pos = rom.find(needle, 0x02800000)
        while pos != -1:
            if pos + BATTLE_AREA_SIZE * 5 < len(rom) and all(
                struct.unpack_from(">I", rom, pos + k * BATTLE_AREA_SIZE)[0] == BATTLE_AREA_VRAM
                for k in range(5)
            ):
                return pos - 0x0C
            pos = rom.find(needle, pos + 4)
    return default_offset


def _vram_to_rom(vram: int, dma_start: int, dma_end: int, dma_dest: int) -> int:
    seg_len = dma_end - dma_start
    if dma_dest <= vram < dma_dest + seg_len:
        return dma_start + (vram - dma_dest)
    return -1


def parse_actor_blueprints_from_rom(
    rom: bytes | bytearray,
    battle_areas_offset: int = US_BATTLE_AREAS_OFFSET,
    area_count: int = BATTLE_AREA_COUNT,
) -> Dict[int, Dict[str, int]]:
    """Walk gBattleAreas -> BattleList -> FormationRow -> ActorBlueprint and return {actorType: stats}."""
    by_type: Dict[int, Dict[str, int]] = {}
    rom_len = len(rom)

    for k in range(area_count):
        ba_off = battle_areas_offset + k * BATTLE_AREA_SIZE
        if ba_off + BATTLE_AREA_SIZE > rom_len:
            break
        _name, dma_start, dma_end, dma_dest, battles_vram, _stages, _unk, _dmat = struct.unpack_from(
            BATTLE_AREA_FMT, rom, ba_off
        )
        if dma_dest != BATTLE_AREA_VRAM:
            break
        if dma_start == 0 or dma_end <= dma_start or dma_end > rom_len or battles_vram == 0:
            continue

        btl_off = _vram_to_rom(battles_vram, dma_start, dma_end, dma_dest)
        if btl_off < 0:
            continue

        for _ in range(128):
            if btl_off + BATTLE_SIZE > dma_end:
                break
            b_name, form_size, form_vram, _stage_vram, _start_vram = struct.unpack_from(
                BATTLE_FMT, rom, btl_off
            )
            btl_off += BATTLE_SIZE
            if b_name == 0 and form_size == 0:
                break
            if form_size <= 0 or form_size > 16 or form_vram == 0:
                continue

            form_off = _vram_to_rom(form_vram, dma_start, dma_end, dma_dest)
            if form_off < 0:
                continue

            for r in range(form_size):
                row_off = form_off + r * FORMATION_ROW_SIZE
                if row_off + FORMATION_ROW_SIZE > dma_end:
                    break
                actor_vram = struct.unpack_from(">I", rom, row_off)[0]
                if actor_vram == 0:
                    continue
                actor_off = _vram_to_rom(actor_vram, dma_start, dma_end, dma_dest)
                if actor_off < 0 or actor_off + ACTOR_BP_SIZE > dma_end:
                    continue

                unpacked = struct.unpack_from(ACTOR_BP_FMT, rom, actor_off)
                actor_type = unpacked[2]
                level = unpacked[3]
                max_hp = unpacked[4]
                parts_ptr = unpacked[7]
                init_ptr = unpacked[8]
                escape = unpacked[10]
                air_lift = unpacked[11]
                hurricane = unpacked[12]
                spook = unpacked[13]
                up_away = unpacked[14]
                spin_req = unpacked[15]
                power_bounce = unpacked[16]
                coin_reward = unpacked[17]

                if (
                    max_hp <= 0
                    or level > 99
                    or coin_reward > 99
                    or not (0x80000000 <= parts_ptr < 0x80800000)
                    or not (0x80000000 <= init_ptr < 0x80800000)
                ):
                    continue

                spin_ui = SPIN_SMASH_IMMUNE_UI if spin_req == SPIN_SMASH_IMMUNE_ROM else min(spin_req, SPIN_SMASH_IMMUNE_UI)

                if actor_type not in by_type:
                    by_type[actor_type] = {
                        "maxHP": max_hp,
                        "level": level,
                        "coinReward": coin_reward,
                        "escapeChance": min(escape, 100),
                        "powerBounceChance": min(power_bounce, 100),
                        "airLiftChance": min(air_lift, 100),
                        "hurricaneChance": min(hurricane, 100),
                        "spookChance": min(spook, 100),
                        "upAndAwayChance": min(up_away, 100),
                        "spinSmashReq": spin_ui,
                    }

    return by_type


def diff_actor_blueprints(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    battle_areas_offset: int = US_BATTLE_AREAS_OFFSET,
) -> Tuple[Dict[str, Any], int]:
    """Diff enemy ActorBlueprint stats between vanilla and patched ROMs into paperboat-actor-blueprints JSON."""
    v_off = find_battle_areas_offset(vanilla_rom, battle_areas_offset)
    p_off = find_battle_areas_offset(patched_rom, battle_areas_offset)
    v_actors = parse_actor_blueprints_from_rom(vanilla_rom, v_off, area_count=BATTLE_AREA_COUNT)
    p_actors = parse_actor_blueprints_from_rom(patched_rom, p_off, area_count=64)

    actors_list: List[Dict[str, Any]] = []
    for actor_type in sorted(p_actors.keys()):
        p = p_actors[actor_type]
        v = v_actors.get(actor_type)
        entry: Dict[str, Any] = {"type": actor_type}
        if v is None:
            entry.update(p)
        else:
            for k, val in p.items():
                if val != v.get(k):
                    entry[k] = val
        if len(entry) > 1:
            actors_list.append(entry)

    payload = {
        "format": "paperboat-actor-blueprints",
        "version": 1,
        "actors": actors_list,
    }
    return payload, len(actors_list)
