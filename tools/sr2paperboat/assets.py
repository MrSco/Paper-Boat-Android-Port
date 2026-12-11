"""Extract modified and newly added MapFS entries from Star Rod patched US ROMs."""

from __future__ import annotations

import struct
from dataclasses import dataclass
from typing import Dict, List, Tuple

from .pmsr import decompress_yay0

# Canonical Paper Mario (USA 1.0) MapFS asset table ROM offset.
US_MAPFS_ROM_START = 0x01E40000
MAPFS_HEADER_SIZE = 0x20
MAPFS_ENTRY_FMT = ">16sIII"
MAPFS_ENTRY_SIZE = struct.calcsize(MAPFS_ENTRY_FMT)
assert MAPFS_ENTRY_SIZE == 0x1C


@dataclass(frozen=True)
class MapFsEntry:
    name: str
    rom_offset: int
    compressed_length: int
    decompressed_length: int

    @property
    def is_compressed(self) -> bool:
        return self.compressed_length != self.decompressed_length


def parse_mapfs_table(
    rom: bytes | bytearray,
    table_rom_start: int = US_MAPFS_ROM_START,
) -> Dict[str, MapFsEntry]:
    """Parse the Paper Mario MapFS asset header table into a dict keyed by asset name."""
    first_entry_off = table_rom_start + MAPFS_HEADER_SIZE
    if first_entry_off + MAPFS_ENTRY_SIZE > len(rom):
        raise ValueError("ROM is too small to contain MapFS header table.")

    entries: Dict[str, MapFsEntry] = {}
    pos = first_entry_off
    while pos + MAPFS_ENTRY_SIZE <= len(rom):
        raw_name, rel_off, comp_len, decomp_len = struct.unpack_from(MAPFS_ENTRY_FMT, rom, pos)
        name = raw_name.split(b"\x00", 1)[0].decode("ascii", errors="ignore")
        pos += MAPFS_ENTRY_SIZE
        if not name or name == "end_data":
            break
        entries[name] = MapFsEntry(
            name=name,
            rom_offset=first_entry_off + rel_off,
            compressed_length=comp_len,
            decompressed_length=decomp_len,
        )
    return entries


def read_mapfs_entry_bytes(rom: bytes | bytearray, entry: MapFsEntry, decompress: bool = True) -> bytes:
    """Read raw (or Yay0-decompressed) bytes for a single MapFS entry."""
    raw = bytes(rom[entry.rom_offset : entry.rom_offset + entry.compressed_length])
    if decompress and raw[:4] == b"Yay0":
        return decompress_yay0(raw)
    return raw


def diff_mapfs_entries(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    table_rom_start: int = US_MAPFS_ROM_START,
) -> Tuple[List[str], List[str]]:
    """Return (added_names, modified_names) comparing patched MapFS against vanilla."""
    v_table = parse_mapfs_table(vanilla_rom, table_rom_start)
    p_table = parse_mapfs_table(patched_rom, table_rom_start)

    added: List[str] = []
    modified: List[str] = []

    for name, p_entry in p_table.items():
        v_entry = v_table.get(name)
        if v_entry is None:
            added.append(name)
            continue
        v_raw = vanilla_rom[v_entry.rom_offset : v_entry.rom_offset + v_entry.compressed_length]
        p_raw = patched_rom[p_entry.rom_offset : p_entry.rom_offset + p_entry.compressed_length]
        if v_raw != p_raw:
            modified.append(name)

    return sorted(added), sorted(modified)


def extract_changed_mapfs_blobs(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    table_rom_start: int = US_MAPFS_ROM_START,
    decompress: bool = True,
) -> Dict[str, bytes]:
    """Return { 'mapfs/<name>.bin': bytes } for every added or modified MapFS asset."""
    p_table = parse_mapfs_table(patched_rom, table_rom_start)
    added, modified = diff_mapfs_entries(vanilla_rom, patched_rom, table_rom_start)
    blobs: Dict[str, bytes] = {}
    for name in added + modified:
        entry = p_table[name]
        blobs[f"mapfs/{name}.bin"] = read_mapfs_entry_bytes(
            patched_rom, entry, decompress=decompress
        )
    return blobs
