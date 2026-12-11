"""CLI entrypoint for sr2paperboat."""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from pathlib import Path
from typing import List, Optional

from .actors import diff_actor_blueprints
from .assets import extract_changed_mapfs_blobs
from .audit import audit_pmsr_records, format_audit_summary
from .battles import diff_added_battles
from .maps import diff_added_maps
from .mips_hooks import extract_mips_hooks, summarize_hooks_by_cluster
from .o2r_resources import (
    extract_changed_background_o2r,
    extract_changed_collision_o2r,
    extract_changed_message_blobs,
    extract_changed_npc_sprites_o2r,
    extract_title_screen_o2r,
)
from .pack import build_manifest, write_mod_o2r
from .pmsr import apply_pmsr_patches, load_vanilla_us_rom, parse_pmsr_mod
from .tables import diff_item_table, diff_move_table
from .torch_yaml import generate_shape_torch_workspace, run_torch_shape_extract


def cmd_audit(args: argparse.Namespace) -> int:
    mod_bytes = Path(args.mod).read_bytes()
    records = parse_pmsr_mod(mod_bytes)
    report = audit_pmsr_records(records)
    hooks = extract_mips_hooks(records)
    report["hookClusters"] = summarize_hooks_by_cluster(hooks)
    if args.hooks:
        report["hookSites"] = [h.to_dict() for h in hooks]
    print(format_audit_summary(report))
    if args.hooks:
        print("\nHook clusters:")
        for cluster, count in report["hookClusters"].items():
            print(f"  {count:3d} hooks | {cluster}")
    if args.json:
        Path(args.json).write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        print(f"\nWrote JSON audit to {args.json}")
    return 0


def cmd_convert(args: argparse.Namespace) -> int:
    vanilla_rom = load_vanilla_us_rom(Path(args.rom), verify_sha1=not args.skip_sha1)
    mod_bytes = Path(args.mod).read_bytes()
    patch_sha256 = hashlib.sha256(mod_bytes).hexdigest()

    records = parse_pmsr_mod(mod_bytes)
    report = audit_pmsr_records(records)
    patched_rom = apply_pmsr_patches(vanilla_rom, records)

    extract_msgs = not args.no_messages
    items_payload, item_count = diff_item_table(
        vanilla_rom, patched_rom, skip_custom_msg_section=not extract_msgs
    )
    moves_payload, move_count = diff_move_table(
        vanilla_rom, patched_rom, skip_custom_msg_section=not extract_msgs
    )

    actor_blueprints = None
    actor_count = 0
    if args.actor_blueprints:
        actor_blueprints = json.loads(Path(args.actor_blueprints).read_text(encoding="utf-8"))
        actor_count = len(actor_blueprints.get("actors", []))
    else:
        bp_payload, actor_count = diff_actor_blueprints(vanilla_rom, patched_rom)
        if actor_count > 0:
            actor_blueprints = bp_payload

    extra_files = {}
    script_entry = None
    if args.lua_script:
        lua_path = Path(args.lua_script)
        script_entry = "scripts/main.lua"
        extra_files[script_entry] = lua_path.read_bytes()

    msg_added = 0
    msg_modified = 0
    if extract_msgs:
        msg_blobs, msg_added, msg_modified = extract_changed_message_blobs(vanilla_rom, patched_rom)
        extra_files.update(msg_blobs)

    title_blobs = extract_title_screen_o2r(vanilla_rom, patched_rom)
    extra_files.update(title_blobs)

    coll_blobs = extract_changed_collision_o2r(vanilla_rom, patched_rom)
    extra_files.update(coll_blobs)

    bg_blobs = extract_changed_background_o2r(vanilla_rom, patched_rom)
    extra_files.update(bg_blobs)

    spr_blobs, spr_added, spr_modified = extract_changed_npc_sprites_o2r(vanilla_rom, patched_rom)
    extra_files.update(spr_blobs)

    maps_payload, evt_bundle, added_map_count, lifted_evt_count = diff_added_maps(vanilla_rom, patched_rom)
    if added_map_count > 0:
        extra_files["maps/registry.json"] = (json.dumps(maps_payload, indent=2) + "\n").encode("utf-8")
    if lifted_evt_count > 0:
        extra_files["evt/bundle.pbevt.json"] = (json.dumps(evt_bundle, indent=2) + "\n").encode("utf-8")

    battles_payload, added_battle_count = diff_added_battles(vanilla_rom, patched_rom)
    if added_battle_count > 0:
        extra_files["battles/registry.json"] = (json.dumps(battles_payload, indent=2) + "\n").encode("utf-8")

    torch_shape_files = 0
    if args.torch_exe:
        shape_blobs = run_torch_shape_extract(vanilla_rom, patched_rom, Path(args.torch_exe))
        torch_shape_files = len(shape_blobs)
        extra_files.update(shape_blobs)
    elif args.emit_torch_yaml:
        _, shape_names = generate_shape_torch_workspace(vanilla_rom, patched_rom, Path(args.emit_torch_yaml))
        print(f"  Emitted Torch YAML workspace ({len(shape_names)} shapes) -> {args.emit_torch_yaml}")

    mapfs_count = 0
    if args.extract_mapfs:
        mapfs_blobs = extract_changed_mapfs_blobs(vanilla_rom, patched_rom)
        mapfs_count = len(mapfs_blobs)
        extra_files.update(mapfs_blobs)

    manifest = build_manifest(
        mod_id=args.id,
        name=args.name,
        version=args.version,
        author=args.author,
        mod_type=args.type,
        save_namespace=args.save_namespace,
        has_items=item_count > 0,
        has_moves=move_count > 0,
        has_actor_blueprints=actor_blueprints is not None,
        script_entry=script_entry,
        patch_sha256=patch_sha256,
    )

    out_path = Path(args.out)
    write_mod_o2r(
        out_path,
        manifest,
        items_table=items_payload if item_count > 0 else None,
        moves_table=moves_payload if move_count > 0 else None,
        actor_blueprints=actor_blueprints,
        audit_report=report,
        extra_files=extra_files or None,
    )

    print(f"Wrote PaperBoat mod archive: {out_path}")
    print(f"  Campaign ID:      {manifest['id']} (saves/{manifest['saveNamespace']}/)")
    print(f"  Item overrides:   {item_count}")
    print(f"  Move overrides:   {move_count}")
    print(f"  Messages (.o2r):  {msg_added} added, {msg_modified} modified")
    print(f"  Title assets:     {len(title_blobs)}")
    print(f"  Backgrounds (.o2r):{len(bg_blobs)}")
    print(f"  Collisions (.o2r):{len(coll_blobs)}")
    print(f"  NPC Sprites(.o2r):{spr_added} added, {spr_modified} modified")
    print(f"  Added Maps:       {added_map_count} ({lifted_evt_count} lifted EVT scripts)")
    print(f"  Added Battles:    {added_battle_count}")
    if torch_shape_files:
        print(f"  Shapes (Torch):   {torch_shape_files} files")
    if mapfs_count:
        print(f"  Raw MapFS blobs:  {mapfs_count}")
    print(f"  Actor blueprints: {actor_count} enemies")
    print(
        f"  MIPS hooks:       {report['mipsHooks']['allCodeUniqueTargets']} unique targets (Phase 3 Lua)"
    )
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        prog="sr2paperboat",
        description="Convert Star Rod (.mod) patches to PaperBoat native mod (.o2r) packages.",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_audit = sub.add_parser("audit", help="Inspect a Star Rod .mod file without a ROM.")
    p_audit.add_argument("--mod", required=True, help="Path to Star Rod .mod file.")
    p_audit.add_argument("--hooks", action="store_true", help="Include per-site MIPS hook breakdown.")
    p_audit.add_argument("--json", help="Optional path to write structured JSON report.")
    p_audit.set_defaults(func=cmd_audit)

    p_gui = sub.add_parser("gui", help="Launch the 1-click graphical desktop converter.")
    p_gui.set_defaults(func=lambda _args: __import__("sr2paperboat.gui", fromlist=["launch_gui"]).launch_gui())

    p_conv = sub.add_parser("convert", help="Convert a Star Rod .mod + vanilla US ROM into an .o2r.")
    p_conv.add_argument("--rom", required=True, help="Path to vanilla Paper Mario (USA) .z64/.v64/.n64 ROM.")
    p_conv.add_argument("--mod", required=True, help="Path to Star Rod .mod file.")
    p_conv.add_argument("--out", required=True, help="Output .o2r path.")
    p_conv.add_argument("--id", required=True, help="Unique mod id (e.g. pmmq_1_5_1_1).")
    p_conv.add_argument("--name", required=True, help="Display name (e.g. 'Paper Mario: Master Quest').")
    p_conv.add_argument("--version", default="1.0.0", help="Mod version string.")
    p_conv.add_argument("--author", default="", help="Mod author(s).")
    p_conv.add_argument("--type", choices=["campaign", "addon"], default="campaign")
    p_conv.add_argument("--save-namespace", default=None, help="Override save folder name under saves/.")
    p_conv.add_argument(
        "--actor-blueprints",
        default=None,
        help="Optional path to a paperboat-actor-blueprints JSON preset to bundle.",
    )
    p_conv.add_argument(
        "--lua-script",
        default=None,
        help="Optional path to a clean-room Lua 5.4 logic script to bundle as scripts/main.lua.",
    )
    p_conv.add_argument(
        "--no-messages",
        action="store_true",
        help="Skip extracting modified and custom (0x2F) message blobs into the .o2r.",
    )
    p_conv.add_argument(
        "--extract-mapfs",
        action="store_true",
        help="Extract added and modified raw MapFS asset blobs into mapfs/*.bin.",
    )
    p_conv.add_argument(
        "--torch-exe",
        default=None,
        help="Optional path to standalone Torch executable to convert all changed PM64:SHAPE maps natively.",
    )
    p_conv.add_argument(
        "--emit-torch-yaml",
        default=None,
        help="Optional directory to emit config.yml + yaml/shapes.yml for running Torch manually.",
    )
    p_conv.add_argument(
        "--skip-sha1",
        action="store_true",
        help="Skip vanilla US 1.0 SHA-1 verification (for testing).",
    )
    p_conv.set_defaults(func=cmd_convert)

    return parser


def main(argv: Optional[List[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
