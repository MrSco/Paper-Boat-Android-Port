"""Yay0 decompression, N64 ROM normalization, and Star Rod PMSR patch application."""

from __future__ import annotations

import hashlib
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import List

US_ROM_SHA1 = "3837f44cda784b466c9a2d99df70d77c322b97a0"
VANILLA_ROM_SIZE = 0x02800000  # 40 MiB


@dataclass(frozen=True)
class PatchRecord:
    offset: int
    data: bytes

    @property
    def length(self) -> int:
        return len(self.data)

    @property
    def end(self) -> int:
        return self.offset + len(self.data)


def normalize_n64_rom(raw: bytes) -> bytes:
    """Normalize .z64 (big-endian), .v64 (byte-swapped), or .n64 (little-endian) to .z64."""
    if len(raw) < 64:
        raise ValueError("Input ROM is too small to be a valid N64 ROM.")
    magic = raw[:4]
    if magic == b"\x80\x37\x12\x40":
        return raw
    if magic == b"\x37\x80\x40\x12":
        if len(raw) % 2 != 0:
            raise ValueError("Byte-swapped (.v64) ROM length must be even.")
        buf = bytearray(raw)
        buf[0::2], buf[1::2] = raw[1::2], raw[0::2]
        return bytes(buf)
    if magic == b"\x40\x12\x37\x80":
        if len(raw) % 4 != 0:
            raise ValueError("Little-endian (.n64) ROM length must be a multiple of 4.")
        buf = bytearray(raw)
        buf[0::4], buf[1::4], buf[2::4], buf[3::4] = (
            raw[3::4],
            raw[2::4],
            raw[1::4],
            raw[0::4],
        )
        return bytes(buf)
    raise ValueError(f"Unsupported N64 ROM header magic: {magic.hex()}")


def load_vanilla_us_rom(rom_path: Path, verify_sha1: bool = True) -> bytes:
    """Load and normalize a Paper Mario (USA) ROM, optionally verifying SHA-1."""
    rom = normalize_n64_rom(rom_path.read_bytes())
    if verify_sha1:
        sha1 = hashlib.sha1(rom).hexdigest()
        if sha1 != US_ROM_SHA1:
            raise ValueError(
                f"Unsupported ROM SHA-1 {sha1} (expected US 1.0 {US_ROM_SHA1})."
            )
    return rom


def decompress_yay0(src: bytes) -> bytes:
    """Decompress a Nintendo Yay0 stream."""
    if len(src) < 16 or src[:4] != b"Yay0":
        raise ValueError("Input is not a valid Yay0 stream (missing 'Yay0' magic).")

    uncomp_len, link_off, chunk_off = struct.unpack(">III", src[4:16])
    out = bytearray(uncomp_len)

    out_pos = 0
    mask_pos = 16
    link_pos = link_off
    chunk_pos = chunk_off
    mask = 0
    bits = 0

    while out_pos < uncomp_len:
        if bits == 0:
            mask = struct.unpack(">I", src[mask_pos : mask_pos + 4])[0]
            mask_pos += 4
            bits = 32
        if mask & 0x80000000:
            out[out_pos] = src[chunk_pos]
            out_pos += 1
            chunk_pos += 1
        else:
            val = struct.unpack(">H", src[link_pos : link_pos + 2])[0]
            link_pos += 2
            dist = (val & 0x0FFF) + 1
            length = val >> 12
            if length == 0:
                length = src[chunk_pos] + 0x12
                chunk_pos += 1
            else:
                length += 2
            for _ in range(length):
                out[out_pos] = out[out_pos - dist]
                out_pos += 1
        mask = (mask << 1) & 0xFFFFFFFF
        bits -= 1

    return bytes(out)


def parse_pmsr_mod(mod_bytes: bytes) -> List[PatchRecord]:
    """Parse a Star Rod .mod file (Yay0-compressed or raw PMSR) into PatchRecords."""
    payload = decompress_yay0(mod_bytes) if mod_bytes[:4] == b"Yay0" else mod_bytes
    if len(payload) < 8 or payload[:4] != b"PMSR":
        raise ValueError("Invalid Star Rod mod: missing 'PMSR' magic.")

    num_records = struct.unpack(">I", payload[4:8])[0]
    pos = 8
    records: List[PatchRecord] = []
    for i in range(num_records):
        if pos + 8 > len(payload):
            raise ValueError(f"Truncated PMSR header at record {i}/{num_records}.")
        offset, length = struct.unpack(">II", payload[pos : pos + 8])
        pos += 8
        if pos + length > len(payload):
            raise ValueError(f"Truncated PMSR payload at record {i}/{num_records}.")
        records.append(PatchRecord(offset=offset, data=payload[pos : pos + length]))
        pos += length

    return records


def apply_pmsr_patches(vanilla_rom: bytes, records: List[PatchRecord]) -> bytearray:
    """Apply Star Rod PMSR records to a copy of the vanilla ROM, expanding as needed."""
    max_end = len(vanilla_rom)
    for rec in records:
        if rec.end > max_end:
            max_end = rec.end

    # Align expanded ROM size up to 16-byte boundary.
    aligned_end = (max_end + 15) & ~15
    patched = bytearray(aligned_end)
    patched[: len(vanilla_rom)] = vanilla_rom

    for rec in records:
        patched[rec.offset : rec.end] = rec.data

    return patched
