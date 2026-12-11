"""Pack native libultraship O2R binary Blob resources and extract PM64 messages."""

from __future__ import annotations

import struct
from typing import Dict, Tuple

# libultraship Ship::ResourceType::Blob ("OBLB") & Fast::ResourceType::Texture ("OTEX")
OTR_HEADER_SIZE = 64
OTR_ENDIAN_LITTLE = 0
OTR_RESOURCE_TYPE_BLOB = 0x4F424C42
OTR_RESOURCE_TYPE_TEXTURE = 0x4F544558

# Fast::TextureType enum values (from external/libultraship/include/fast/resource/type/Texture.h)
TEX_TYPE_RGBA32 = 1
TEX_TYPE_RGBA16 = 2
TEX_TYPE_CI8 = 4
TEX_TYPE_IA8 = 8
BG_VRAM_BASE = 0x80200000

# Canonical Paper Mario (USA 1.0) message block & sprite header ROM offsets.
US_MSG_ROM_START = 0x01B83000
US_SPRITE_HEADER_ROM_START = 0x01943010

# Sub-images inside MapFS "title_data" (matches assets/yaml/us/title_screen.yml)
TITLE_DATA_IMAGES = [
    ("title_logo", 0x2210, 89600, TEX_TYPE_RGBA32, 200, 112),
    ("title_copyright", 0x0010, 4608, TEX_TYPE_IA8, 144, 32),
    ("title_press_start", 0x1210, 4096, TEX_TYPE_IA8, 128, 32),
]


def _make_otr_header(resource_type: int, version: int = 0) -> bytes:
    header = bytearray(OTR_HEADER_SIZE)
    struct.pack_into(
        "<BBHIIQ",
        header,
        0,
        OTR_ENDIAN_LITTLE,
        1,  # isCustom
        0,  # reserved
        resource_type,
        version,
        0xDEADBEEFDEADBEEF,
    )
    return bytes(header)


def pack_o2r_blob(payload: bytes) -> bytes:
    """Wrap raw bytes in a libultraship ResourceFactoryBinaryBlobV0 (.o2r) binary container."""
    return _make_otr_header(OTR_RESOURCE_TYPE_BLOB, 0) + struct.pack("<I", len(payload)) + payload


def pack_o2r_texture(tex_type: int, width: int, height: int, pixels: bytes) -> bytes:
    """Wrap raw pixels in a libultraship Fast::ResourceType::Texture V0 (.o2r) binary container."""
    return (
        _make_otr_header(OTR_RESOURCE_TYPE_TEXTURE, 0)
        + struct.pack("<IIII", tex_type, width, height, len(pixels))
        + pixels
    )


def _bswap16_in_place(buf: bytearray, offset: int, count: int) -> None:
    end = offset + count * 2
    if offset < 0 or end > len(buf):
        return
    for pos in range(offset, end, 2):
        buf[pos], buf[pos + 1] = buf[pos + 1], buf[pos]


def _bswap32_in_place(buf: bytearray, offset: int, count: int) -> None:
    end = offset + count * 4
    if offset < 0 or end > len(buf):
        return
    for pos in range(offset, end, 4):
        buf[pos], buf[pos + 1], buf[pos + 2], buf[pos + 3] = (
            buf[pos + 3],
            buf[pos + 2],
            buf[pos + 1],
            buf[pos],
        )


def _byteswap_hit_header(buf: bytearray, header_off: int) -> None:
    total = len(buf)
    if header_off == 0 or header_off + 0x18 > total:
        return

    # Read big-endian fields before swapping in place (exact port of Torch CollisionFactory.cpp).
    num_coll, _p0, coll_off, num_verts, _p1, vert_off, bb_size, _p2, bb_off = struct.unpack_from(
        ">HHIHHIHHI", buf, header_off
    )
    _bswap16_in_place(buf, header_off + 0x00, 1)
    _bswap32_in_place(buf, header_off + 0x04, 1)
    _bswap16_in_place(buf, header_off + 0x08, 1)
    _bswap32_in_place(buf, header_off + 0x0C, 1)
    _bswap16_in_place(buf, header_off + 0x10, 1)
    _bswap32_in_place(buf, header_off + 0x14, 1)

    if coll_off > 0 and coll_off + num_coll * 0x0C <= total:
        for i in range(num_coll):
            c_off = coll_off + i * 0x0C
            num_tris, tris_off = struct.unpack_from(">HI", buf, c_off + 6)
            _bswap16_in_place(buf, c_off, 4)
            _bswap32_in_place(buf, c_off + 8, 1)
            if num_tris > 0 and tris_off > 0 and tris_off + num_tris * 4 <= total:
                _bswap32_in_place(buf, tris_off, num_tris)

    if vert_off > 0 and vert_off + num_verts * 6 <= total:
        _bswap16_in_place(buf, vert_off, num_verts * 3)

    if bb_off > 0 and bb_size > 0 and bb_off + bb_size * 4 <= total:
        _bswap32_in_place(buf, bb_off, bb_size)


def byteswap_pm64_collision(raw_be: bytes) -> bytes:
    """Convert decompressed big-endian N64 *_hit collision bytes to PaperBoat native little-endian."""
    if len(raw_be) < 8:
        return raw_be
    buf = bytearray(raw_be)
    coll_off, zone_off = struct.unpack_from(">II", buf, 0)
    _bswap32_in_place(buf, 0, 2)
    _byteswap_hit_header(buf, coll_off)
    _byteswap_hit_header(buf, zone_off)
    return bytes(buf)


def extract_title_screen_o2r(vanilla_rom: bytes, patched_rom: bytes | bytearray) -> Dict[str, bytes]:
    """Extract modified title_data sub-images into native PaperBoat title_screen/* .o2r resources."""
    from .assets import parse_mapfs_table, read_mapfs_entry_bytes

    v_tbl = parse_mapfs_table(vanilla_rom)
    p_tbl = parse_mapfs_table(patched_rom)
    if "title_data" not in p_tbl:
        return {}
    p_raw = read_mapfs_entry_bytes(patched_rom, p_tbl["title_data"], decompress=True)
    v_raw = read_mapfs_entry_bytes(vanilla_rom, v_tbl["title_data"], decompress=True) if "title_data" in v_tbl else b""
    if p_raw == v_raw:
        return {}

    out: Dict[str, bytes] = {}
    for name, sub_off, size, tex_type, w, h in TITLE_DATA_IMAGES:
        if sub_off + size > len(p_raw):
            continue
        pixels = p_raw[sub_off : sub_off + size]
        out[f"title_screen/{name}"] = pack_o2r_blob(pixels)
        out[f"title_screen/{name}_img"] = pack_o2r_texture(tex_type, w, h, pixels)
    return out


def extract_changed_collision_o2r(vanilla_rom: bytes, patched_rom: bytes | bytearray) -> Dict[str, bytes]:
    """Convert every added/modified MapFS *_hit entry into native PaperBoat collisions/<name> .o2r blobs."""
    from .assets import diff_mapfs_entries, parse_mapfs_table, read_mapfs_entry_bytes

    p_tbl = parse_mapfs_table(patched_rom)
    added, modified = diff_mapfs_entries(vanilla_rom, patched_rom)
    out: Dict[str, bytes] = {}
    for name in added + modified:
        if not name.endswith("_hit"):
            continue
        raw_be = read_mapfs_entry_bytes(patched_rom, p_tbl[name], decompress=True)
        out[f"collisions/{name}"] = pack_o2r_blob(byteswap_pm64_collision(raw_be))
    return out


def convert_pm64_background_o2r(name: str, bg_data: bytes) -> Dict[str, bytes]:
    """Convert decompressed N64 *_bg bytes into PaperBoat backgrounds/<name> + _palN OTEX resources."""
    if len(bg_data) < 0x10:
        return {}
    raster_addr, pal0_addr, _sx, _sy, width, height = struct.unpack_from(">IIHHHH", bg_data, 0)
    raster_off = raster_addr - BG_VRAM_BASE
    pal0_off = pal0_addr - BG_VRAM_BASE
    raster_size = width * height
    if raster_off < 0 or raster_off + raster_size > len(bg_data):
        return {}
    if pal0_off < 0 or pal0_off + 512 > len(bg_data):
        return {}

    out: Dict[str, bytes] = {
        f"backgrounds/{name}": pack_o2r_texture(
            TEX_TYPE_CI8, width, height, bg_data[raster_off : raster_off + raster_size]
        )
    }

    palettes = [bg_data[pal0_off : pal0_off + 512]]
    hdr_off = 0x10
    while hdr_off + 0x10 <= raster_off:
        next_raster, next_pal = struct.unpack_from(">II", bg_data, hdr_off)
        if (next_raster & 0xFFF00000) != BG_VRAM_BASE or (next_pal & 0xFFF00000) != BG_VRAM_BASE:
            break
        next_pal_off = next_pal - BG_VRAM_BASE
        if next_raster - BG_VRAM_BASE != raster_off or next_pal_off == pal0_off:
            break
        if next_pal_off + 512 > len(bg_data):
            break
        palettes.append(bg_data[next_pal_off : next_pal_off + 512])
        hdr_off += 0x10

    for i, pal in enumerate(palettes):
        out[f"backgrounds/{name}_pal{i}"] = pack_o2r_texture(TEX_TYPE_RGBA16, 256, 1, pal)

    return out


def extract_changed_background_o2r(vanilla_rom: bytes, patched_rom: bytes | bytearray) -> Dict[str, bytes]:
    """Convert every added/modified MapFS *_bg entry into native PaperBoat backgrounds/* OTEX assets."""
    from .assets import diff_mapfs_entries, parse_mapfs_table, read_mapfs_entry_bytes

    p_tbl = parse_mapfs_table(patched_rom)
    added, modified = diff_mapfs_entries(vanilla_rom, patched_rom)
    out: Dict[str, bytes] = {}
    for name in added + modified:
        if not name.endswith("_bg"):
            continue
        raw = read_mapfs_entry_bytes(patched_rom, p_tbl[name], decompress=True)
        out.update(convert_pm64_background_o2r(name, raw))
    return out


def byteswap_pm64_sprite(raw_be: bytes) -> bytes:
    """Convert decompressed big-endian N64 sprite bytes to PaperBoat native little-endian (SpriteFactory.cpp)."""
    size = len(raw_be)
    if size < 16:
        return raw_be
    buf = bytearray(raw_be)

    rasters_off, palettes_off = struct.unpack_from(">II", buf, 0)
    _bswap32_in_place(buf, 0, 4)

    # Walk & swap animListStart[] (-1 terminated) starting at 0x10
    anim_offsets = []
    pos = 0x10
    while pos + 4 <= size:
        val = struct.unpack_from(">I", buf, pos)[0]
        _bswap32_in_place(buf, pos, 1)
        pos += 4
        if val == 0xFFFFFFFF:
            break
        anim_offsets.append(val)

    # Swap raster pointer list + each SpriteRasterCacheEntry image offset
    if 0 < rasters_off < size:
        pos = rasters_off
        while pos + 4 <= size:
            val = struct.unpack_from(">I", buf, pos)[0]
            _bswap32_in_place(buf, pos, 1)
            pos += 4
            if val == 0xFFFFFFFF:
                break
            if 0 < val < size - 4:
                _bswap32_in_place(buf, val, 1)

    # Swap palette pointer list (palette RGBA5551 bytes themselves stay big-endian for Fast3D)
    if 0 < palettes_off < size:
        pos = palettes_off
        while pos + 4 <= size:
            val = struct.unpack_from(">I", buf, pos)[0]
            _bswap32_in_place(buf, pos, 1)
            pos += 4
            if val == 0xFFFFFFFF:
                break

    # Swap animation component lists, component headers, and command lists (deduplicated)
    seen_anims = set()
    seen_comps = set()
    seen_cmds = set()
    for anim_off in anim_offsets:
        if not (0 < anim_off < size) or anim_off in seen_anims:
            continue
        seen_anims.add(anim_off)
        cpos = anim_off
        while cpos + 4 <= size:
            comp_off = struct.unpack_from(">I", buf, cpos)[0]
            _bswap32_in_place(buf, cpos, 1)
            cpos += 4
            if comp_off == 0xFFFFFFFF:
                break
            if not (0 < comp_off < size - 12) or comp_off in seen_comps:
                continue
            seen_comps.add(comp_off)
            cmd_off, cmd_size = struct.unpack_from(">Ih", buf, comp_off)
            _bswap32_in_place(buf, comp_off, 1)
            _bswap16_in_place(buf, comp_off + 4, 4)
            if 0 < cmd_off < size and cmd_size > 0 and cmd_off not in seen_cmds:
                seen_cmds.add(cmd_off)
                num_cmds = min(cmd_size // 2, (size - cmd_off) // 2)
                _bswap16_in_place(buf, cmd_off, num_cmds)

    return bytes(buf)


def _parse_npc_sprite_raw(rom: bytes | bytearray, base: int = US_SPRITE_HEADER_ROM_START) -> Dict[int, bytes]:
    if base + 16 > len(rom):
        return {}
    _h0, _h1, npc_idx_rel, _h3 = struct.unpack_from(">4I", rom, base)
    idx_base = base + npc_idx_rel
    if idx_base + 8 > len(rom):
        return {}
    first_off = struct.unpack_from(">I", rom, idx_base)[0]
    count = first_off // 4
    if count <= 1 or idx_base + count * 4 > len(rom):
        return {}
    offs = list(struct.unpack_from(f">{count}I", rom, idx_base))

    sprites: Dict[int, bytes] = {}
    for i in range(count - 1):
        start = idx_base + offs[i]
        end = idx_base + offs[i + 1]
        if start >= end or end > len(rom):
            continue
        sprites[i] = bytes(rom[start:end])
    return sprites


def extract_changed_npc_sprites_o2r(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    base: int = US_SPRITE_HEADER_ROM_START,
) -> Tuple[Dict[str, bytes], int, int]:
    """Return ({'sprites/npc_sprite_XXX': o2r_blob}, added_count, modified_count)."""
    from .pmsr import decompress_yay0

    v_spr = _parse_npc_sprite_raw(vanilla_rom, base)
    p_spr = _parse_npc_sprite_raw(patched_rom, base)

    out: Dict[str, bytes] = {}
    added = 0
    modified = 0
    for idx, p_raw in p_spr.items():
        v_raw = v_spr.get(idx)
        if v_raw == p_raw:
            continue
        p_dec = decompress_yay0(p_raw) if p_raw[:4] == b"Yay0" else p_raw
        if v_raw is None:
            added += 1
        else:
            v_dec = decompress_yay0(v_raw) if v_raw[:4] == b"Yay0" else v_raw
            if v_dec == p_dec:
                continue
            modified += 1
        out[f"sprites/npc_sprite_{idx:03d}"] = pack_o2r_blob(byteswap_pm64_sprite(p_dec))
    return out, added, modified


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
