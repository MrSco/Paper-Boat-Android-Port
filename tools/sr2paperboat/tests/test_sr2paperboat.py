"""Clean-room unit tests for sr2paperboat (no copyrighted ROM or .mod files needed)."""

from __future__ import annotations

import json
import struct
import tempfile
import unittest
import zipfile
from pathlib import Path

from sr2paperboat.assets import (
    MAPFS_ENTRY_FMT,
    MAPFS_HEADER_SIZE,
    diff_mapfs_entries,
    extract_changed_mapfs_blobs,
)
from sr2paperboat.audit import audit_pmsr_records
from sr2paperboat.evt_lifter import (
    EVT_OP_CALL,
    EVT_OP_END,
    EVT_OP_EXEC,
    EVT_OP_USE_BUF,
    build_evt_bundle,
    lift_evt_script,
)
from sr2paperboat.mips_hooks import extract_mips_hooks, summarize_hooks_by_cluster
from sr2paperboat.o2r_resources import (
    OTR_HEADER_SIZE,
    OTR_RESOURCE_TYPE_BLOB,
    extract_changed_message_blobs,
    pack_o2r_blob,
)
from sr2paperboat.pack import build_manifest, sanitize_namespace, write_mod_o2r
from sr2paperboat.pmsr import (
    PatchRecord,
    apply_pmsr_patches,
    normalize_n64_rom,
    parse_pmsr_mod,
)
from sr2paperboat.tables import (
    ITEM_STRUCT_FMT,
    ITEM_STRUCT_SIZE,
    MOVE_STRUCT_FMT,
    MOVE_STRUCT_SIZE,
    diff_item_table,
    diff_move_table,
)


class TestSr2Paperboat(unittest.TestCase):
    def test_normalize_n64_rom_variants(self) -> None:
        z64 = b"\x80\x37\x12\x40" + b"\x01\x02\x03\x04" * 16
        v64 = b"\x37\x80\x40\x12" + b"\x02\x01\x04\x03" * 16
        n64 = b"\x40\x12\x37\x80" + b"\x04\x03\x02\x01" * 16
        self.assertEqual(normalize_n64_rom(z64), z64)
        self.assertEqual(normalize_n64_rom(v64), z64)
        self.assertEqual(normalize_n64_rom(n64), z64)

    def test_parse_and_apply_raw_pmsr(self) -> None:
        # Build a synthetic PMSR payload with 2 records, including a J hook into 0x80408000
        j_instr = struct.pack(">I", (2 << 26) | ((0x80408000 & 0x0FFFFFFF) >> 2))
        payload = (
            b"PMSR"
            + struct.pack(">I", 2)
            + struct.pack(">II", 0x00001040, 4)
            + j_instr
            + struct.pack(">II", 0x02800000, 8)
            + b"Yay0TEST"
        )
        records = parse_pmsr_mod(payload)
        self.assertEqual(len(records), 2)
        self.assertEqual(records[0], PatchRecord(0x00001040, j_instr))

        vanilla = bytes(0x00010000)
        patched = apply_pmsr_patches(vanilla, records)
        self.assertGreaterEqual(len(patched), 0x02800008)
        self.assertEqual(patched[0x1040:0x1044], j_instr)

        report = audit_pmsr_records(records)
        self.assertEqual(report["mipsHooks"]["coreEngineUniqueTargets"], 1)
        self.assertEqual(report["mipsHooks"]["targets"], ["0x80408000"])
        self.assertEqual(report["expandedRom"]["embeddedYay0Blobs"], 1)

    def test_table_diffs_and_o2r_packing(self) -> None:
        vanilla = bytearray(0x070000)
        # Seed canonical US 1.0 signature bytes for item[0..2] and move[0]
        struct.pack_into(ITEM_STRUCT_FMT, vanilla, 0x062CE0 + 0 * ITEM_STRUCT_SIZE, 0, 320, 0, 0, 0, b"\x00\x00", 0, 0, 0, 0, 0, 0, b"\x00\x00\x00")
        struct.pack_into(ITEM_STRUCT_FMT, vanilla, 0x062CE0 + 1 * ITEM_STRUCT_SIZE, 0, 56, 0, 0, 0, b"\x00\x00", 0, 0, 0, 0, 0, 0, b"\x00\x00\x00")
        struct.pack_into(ITEM_STRUCT_FMT, vanilla, 0x062CE0 + 2 * ITEM_STRUCT_SIZE, 0, 57, 0, 0, 0, b"\x00\x00", 0, 0, 0, 0, 0, 0, b"\x00\x00\x00")
        struct.pack_into(MOVE_STRUCT_FMT, vanilla, 0x06A460 + 0 * MOVE_STRUCT_SIZE, 0, 0, 0, 0, 0, 0, 0, 0xFF)
        patched = bytearray(vanilla)

        # Modify item 5 (sellValue = 25, potencyA = 10, hudElemID = 5 (must be ignored!), nameMsg = 0x002F0001 (must be skipped!))
        item_off = 0x062CE0 + 5 * ITEM_STRUCT_SIZE
        struct.pack_into(
            ITEM_STRUCT_FMT,
            patched,
            item_off,
            0x002F0001,
            5,
            10,
            0,
            25,
            b"\x00\x00",
            0,
            0,
            1,
            0,
            10,
            0,
            b"\x00\x00\x00",
        )

        # Modify move 12 (costFP = 4, costBP = 3)
        move_off = 0x06A460 + 12 * MOVE_STRUCT_SIZE
        struct.pack_into(MOVE_STRUCT_FMT, patched, move_off, 0, 0, 0, 0, 1, 4, 3, 0)

        items_json, item_cnt = diff_item_table(bytes(vanilla), patched)
        moves_json, move_cnt = diff_move_table(bytes(vanilla), patched)
        self.assertEqual(item_cnt, 1)
        self.assertEqual(items_json["items"]["5"]["sellValue"], 25)
        self.assertEqual(items_json["items"]["5"]["potencyA"], 10)
        self.assertNotIn("hudElemID", items_json["items"]["5"])
        self.assertNotIn("nameMsg", items_json["items"]["5"])
        self.assertEqual(move_cnt, 1)
        self.assertEqual(moves_json["moves"]["12"]["costFP"], 4)
        self.assertEqual(moves_json["moves"]["12"]["costBP"], 3)

        self.assertEqual(sanitize_namespace("PMMQ 1.5.1.1!"), "pmmq_1_5_1_1")
        manifest = build_manifest(
            mod_id="pmmq_test",
            name="Test Campaign",
            version="1.0",
            has_items=True,
            has_moves=True,
        )

        with tempfile.TemporaryDirectory() as td:
            out_o2r = Path(td) / "test.o2r"
            write_mod_o2r(out_o2r, manifest, items_table=items_json, moves_table=moves_json)
            with zipfile.ZipFile(out_o2r, "r") as zf:
                names = set(zf.namelist())
                self.assertIn("mod.json", names)
                self.assertIn("tables/items.json", names)
                self.assertIn("tables/moves.json", names)
                parsed = json.loads(zf.read("mod.json"))
                self.assertEqual(parsed["format"], "paperboat-mod")
                self.assertEqual(parsed["requires"]["features"], ["tables"])

    def test_evt_lifter_relocations(self) -> None:
        # Synthetic 32-bit big-endian EVT script:
        #   Call(0x802C0000, 10)  -> resolved to "SetNpcPos"
        #   Call(0x804081A0)      -> unresolved Star Rod custom ASM -> "sub_804081a0"
        #   Exec(0x80241000)      -> script reloc "child_script"
        #   UseBuf(0x80242000)    -> data reloc "buf_80242000"
        #   End
        raw = struct.pack(
            ">IIIIIIIIIIIIII",
            EVT_OP_CALL, 2, 0x802C0000, 10,
            EVT_OP_CALL, 1, 0x804081A0,
            EVT_OP_EXEC, 1, 0x80241000,
            EVT_OP_USE_BUF, 1, 0x80242000,
            EVT_OP_END,
        ) + struct.pack(">I", 0)

        lifted = lift_evt_script(
            raw,
            0,
            name="main_script",
            api_symbols={0x802C0000: "SetNpcPos"},
            script_names={0x80241000: "child_script"},
        )
        self.assertEqual(lifted.unresolved_calls, ["0x804081a0"])
        self.assertEqual(len(lifted.relocs), 4)
        self.assertEqual(lifted.relocs[0], {"wordIndex": 2, "kind": "api", "target": "SetNpcPos"})
        self.assertEqual(lifted.relocs[1], {"wordIndex": 6, "kind": "api", "target": "sub_804081a0"})
        self.assertEqual(lifted.relocs[2], {"wordIndex": 9, "kind": "script", "target": "child_script"})
        self.assertEqual(lifted.relocs[3], {"wordIndex": 12, "kind": "data", "target": "buf_80242000"})

        bundle = build_evt_bundle([lifted], buffers={"buf_80242000": [1, 2, 3]})
        self.assertEqual(bundle["format"], "paperboat-evt-bundle")
        self.assertIn("main_script", bundle["scripts"])

    def test_mapfs_diff_added_and_modified(self) -> None:
        table_start = 0x100
        first_entry = table_start + MAPFS_HEADER_SIZE
        vanilla = bytearray(0x400)
        patched = bytearray(0x400)

        # Vanilla: 1 entry ("kmr_00_shape") + end_data
        struct.pack_into(MAPFS_ENTRY_FMT, vanilla, first_entry, b"kmr_00_shape".ljust(16, b"\x00"), 0x100, 4, 4)
        struct.pack_into(MAPFS_ENTRY_FMT, vanilla, first_entry + 0x1C, b"end_data".ljust(16, b"\x00"), 0, 0, 0)
        vanilla[first_entry + 0x100 : first_entry + 0x104] = b"AAAA"

        # Patched: "kmr_00_shape" modified + "pit_01_shape" added + end_data
        struct.pack_into(MAPFS_ENTRY_FMT, patched, first_entry, b"kmr_00_shape".ljust(16, b"\x00"), 0x100, 4, 4)
        struct.pack_into(MAPFS_ENTRY_FMT, patched, first_entry + 0x1C, b"pit_01_shape".ljust(16, b"\x00"), 0x104, 4, 4)
        struct.pack_into(MAPFS_ENTRY_FMT, patched, first_entry + 0x38, b"end_data".ljust(16, b"\x00"), 0, 0, 0)
        patched[first_entry + 0x100 : first_entry + 0x104] = b"BBBB"
        patched[first_entry + 0x104 : first_entry + 0x108] = b"CCCC"

        added, modified = diff_mapfs_entries(bytes(vanilla), patched, table_rom_start=table_start)
        self.assertEqual(added, ["pit_01_shape"])
        self.assertEqual(modified, ["kmr_00_shape"])

        blobs = extract_changed_mapfs_blobs(bytes(vanilla), patched, table_rom_start=table_start)
        self.assertEqual(blobs, {"mapfs/pit_01_shape.bin": b"CCCC", "mapfs/kmr_00_shape.bin": b"BBBB"})

    def test_mips_hooks_cluster_and_lua_manifest(self) -> None:
        j_boot = struct.pack(">I", (2 << 26) | ((0x80408000 & 0x0FFFFFFF) >> 2))
        jal_world = struct.pack(">I", (3 << 26) | ((0x8040BEF0 & 0x0FFFFFFF) >> 2))
        records = [
            PatchRecord(0x006554, j_boot),
            PatchRecord(0x716D50, jal_world),
        ]
        hooks = extract_mips_hooks(records)
        self.assertEqual(len(hooks), 2)
        self.assertEqual(hooks[0].cluster, "boot_dma_boilerplate")
        self.assertEqual(hooks[0].vram_hint, 0x8002B154)
        self.assertEqual(hooks[1].cluster, "world_areas")
        self.assertEqual(hooks[1].mnemonic, "JAL")
        self.assertEqual(
            summarize_hooks_by_cluster(hooks),
            {"boot_dma_boilerplate": 1, "world_areas": 1},
        )

        manifest = build_manifest(
            mod_id="pmmq_1_5_1_1",
            name="Paper Mario: Master Quest",
            version="1.5.1.1",
            has_items=True,
            script_entry="scripts/main.lua",
        )
        self.assertEqual(manifest["requires"]["features"], ["tables", "lua"])
        self.assertEqual(manifest["scripts"]["entry"], "scripts/main.lua")

    def test_evt_opcodes_match_c_header(self) -> None:
        import re
        from sr2paperboat import evt_lifter

        evt_h = Path(__file__).resolve().parents[3] / "include" / "evt.h"
        text = evt_h.read_text(encoding="utf-8")
        enum_body = text.split("enum {", 1)[1].split("};", 1)[0]
        enum_body = re.sub(r"//.*", "", enum_body)
        names = re.findall(r"\b(EVT_OP_[A-Z0-9_]+)\b", enum_body)
        by_name = {name: idx for idx, name in enumerate(names)}
        for attr in dir(evt_lifter):
            if attr.startswith("EVT_OP_"):
                self.assertEqual(getattr(evt_lifter, attr), by_name[attr], f"Mismatch for {attr}")

    def test_o2r_blob_and_message_extraction(self) -> None:
        blob = pack_o2r_blob(b"HELLO\xfd")
        self.assertEqual(len(blob), OTR_HEADER_SIZE + 4 + 6)
        endian, is_custom, _res, res_type, ver = struct.unpack_from("<BBHII", blob, 0)
        self.assertEqual(endian, 0)
        self.assertEqual(is_custom, 1)
        self.assertEqual(res_type, OTR_RESOURCE_TYPE_BLOB)
        self.assertEqual(ver, 0)
        size = struct.unpack_from("<I", blob, OTR_HEADER_SIZE)[0]
        self.assertEqual(size, 6)
        self.assertEqual(blob[OTR_HEADER_SIZE + 4 :], b"HELLO\xfd")

        # Synthetic message block with 1 section in vanilla, 2 sections (0x00 modified + 0x01 added) in patched
        base = 0x100
        v = bytearray(0x300)
        struct.pack_into(">II", v, base, 0x10, 0)  # section 0 at +0x10
        struct.pack_into(">II", v, base + 0x10, 0x40, 0)  # msg (0,0) at +0x40
        v[base + 0x40 : base + 0x44] = b"OLD\xfd"

        p = bytearray(0x300)
        struct.pack_into(">III", p, base, 0x10, 0x18, 0)  # section 0 at +0x10, section 1 at +0x18
        struct.pack_into(">II", p, base + 0x10, 0x40, 0)  # msg (0,0) at +0x40
        struct.pack_into(">II", p, base + 0x18, 0x50, 0)  # msg (1,0) at +0x50
        p[base + 0x40 : base + 0x44] = b"NEW\xfd"
        p[base + 0x50 : base + 0x54] = b"ADD\xfd"

        blobs, added, modified = extract_changed_message_blobs(bytes(v), p, base=base)
        self.assertEqual(added, 1)
        self.assertEqual(modified, 1)
        self.assertIn("messages/mod_00_0000", blobs)
        self.assertIn("messages/mod_01_0000", blobs)
        self.assertTrue(blobs["messages/mod_00_0000"].endswith(b"NEW\xfd"))
        self.assertTrue(blobs["messages/mod_01_0000"].endswith(b"ADD\xfd"))


if __name__ == "__main__":
    unittest.main()
