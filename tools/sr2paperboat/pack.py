"""Package PaperBoat mod.json and converted Phase 1 data into an .o2r (ZIP) archive."""

from __future__ import annotations

import json
import re
import zipfile
from pathlib import Path
from typing import Any, Dict, List, Optional

from . import __version__


def sanitize_namespace(raw: str) -> str:
    cleaned = re.sub(r"[^a-z0-9_-]+", "_", raw.lower()).strip("_")
    return cleaned[:48] or "custom_mod"


def build_manifest(
    *,
    mod_id: str,
    name: str,
    version: str,
    author: str = "",
    mod_type: str = "campaign",
    save_namespace: Optional[str] = None,
    has_items: bool = False,
    has_moves: bool = False,
    has_actor_blueprints: bool = False,
    script_entry: Optional[str] = None,
    patch_sha256: str = "",
) -> Dict[str, Any]:
    features: List[str] = []
    tables: Dict[str, Optional[str]] = {
        "actorBlueprints": "tables/actor_blueprints.json" if has_actor_blueprints else None,
        "items": "tables/items.json" if has_items else None,
        "moves": "tables/moves.json" if has_moves else None,
    }
    if any(v is not None for v in tables.values()):
        features.append("tables")
    if script_entry:
        features.append("lua")

    return {
        "format": "paperboat-mod",
        "schemaVersion": 1,
        "id": mod_id,
        "name": name,
        "version": version,
        "author": author,
        "type": mod_type,
        "baseRom": "us",
        "saveNamespace": sanitize_namespace(save_namespace or mod_id),
        "requires": {
            "minPlatformApi": 1,
            "features": features,
        },
        "tables": tables,
        "scripts": {
            "entry": script_entry,
        },
        "source": {
            "converter": "sr2paperboat",
            "converterVersion": __version__,
            "patchFormat": "PMSR",
            "patchSha256": patch_sha256,
        },
    }


def write_mod_o2r(
    out_path: Path,
    manifest: Dict[str, Any],
    *,
    items_table: Optional[Dict[str, Any]] = None,
    moves_table: Optional[Dict[str, Any]] = None,
    actor_blueprints: Optional[Dict[str, Any]] = None,
    audit_report: Optional[Dict[str, Any]] = None,
    extra_files: Optional[Dict[str, bytes]] = None,
) -> None:
    """Write a PaperBoat-compatible .o2r (ZIP) archive."""
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("mod.json", json.dumps(manifest, indent=2) + "\n")
        if items_table is not None:
            zf.writestr("tables/items.json", json.dumps(items_table, indent=2) + "\n")
        if moves_table is not None:
            zf.writestr("tables/moves.json", json.dumps(moves_table, indent=2) + "\n")
        if actor_blueprints is not None:
            zf.writestr(
                "tables/actor_blueprints.json",
                json.dumps(actor_blueprints, indent=2) + "\n",
            )
        if audit_report is not None:
            zf.writestr("audit.json", json.dumps(audit_report, indent=2) + "\n")
        if extra_files:
            for inner_path, raw in extra_files.items():
                zf.writestr(inner_path, raw)
