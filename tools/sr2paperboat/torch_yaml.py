"""Generate dynamic Torch YAML configs for Star Rod patched ROM shapes and merge Torch .o2r output."""

from __future__ import annotations

import hashlib
import subprocess
import tempfile
import zipfile
from pathlib import Path
from typing import Dict, List, Optional, Tuple

from .assets import diff_mapfs_entries, parse_mapfs_table


def generate_shape_torch_workspace(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    workspace_dir: Path,
) -> Tuple[Path, List[str]]:
    """Write config.yml + yaml/shapes.yml for all added/modified *_shape MapFS entries."""
    p_tbl = parse_mapfs_table(patched_rom)
    added, modified = diff_mapfs_entries(vanilla_rom, patched_rom)
    changed_shapes = [name for name in added + modified if name.endswith("_shape")]

    yaml_dir = workspace_dir / "yaml"
    yaml_dir.mkdir(parents=True, exist_ok=True)

    sha1 = hashlib.sha1(patched_rom).hexdigest()
    config_yml = (
        f"{sha1}:\n"
        f"  name: mod_shapes\n"
        f"  path: ./yaml\n"
        f"  config:\n"
        f"    gbi: F3DEX2_PM64\n"
        f"    gbi_floats: false\n"
        f"    sort: OFFSET\n"
        f"    logging: WARN\n"
        f"    output:\n"
        f"      binary: mod_shapes.o2r\n"
        f"      headers: include\n"
        f"      code: code\n"
    )
    (workspace_dir / "config.yml").write_text(config_yml, encoding="utf-8")

    lines = [
        ":config:",
        "  segments:",
        "    - [0x01, 0x01000000]",
        "",
    ]
    for name in changed_shapes:
        entry = p_tbl[name]
        lines.append(f"{name}:")
        lines.append(f"  {{ type: PM64:SHAPE, offset: 0x{entry.rom_offset:X}, symbol: {name} }}")
        lines.append("")

    shapes_yml = yaml_dir / "shapes.yml"
    shapes_yml.write_text("\n".join(lines), encoding="utf-8")
    return shapes_yml, changed_shapes


def run_torch_shape_extract(
    vanilla_rom: bytes,
    patched_rom: bytes | bytearray,
    torch_exe: Path,
) -> Dict[str, bytes]:
    """Invoke standalone Torch CLI on the patched ROM to convert all changed shapes into .o2r entries."""
    with tempfile.TemporaryDirectory(prefix="sr2pb_torch_") as td:
        ws = Path(td)
        _, shapes = generate_shape_torch_workspace(vanilla_rom, patched_rom, ws)
        if not shapes:
            return {}

        rom_path = ws / "patched.z64"
        rom_path.write_bytes(patched_rom)

        cmd = [str(torch_exe), "o2r", str(rom_path)]
        proc = subprocess.run(cmd, cwd=ws, capture_output=True, text=True)
        if proc.returncode != 0:
            raise RuntimeError(
                f"Torch shape extraction failed (exit {proc.returncode}): {proc.stderr or proc.stdout}"
            )

        out_o2r = ws / "mod_shapes.o2r"
        if not out_o2r.is_file():
            raise RuntimeError("Torch succeeded but did not produce mod_shapes.o2r.")

        extracted: Dict[str, bytes] = {}
        with zipfile.ZipFile(out_o2r, "r") as zf:
            for member in zf.namelist():
                if member.startswith("shapes/"):
                    extracted[member] = zf.read(member)
        return extracted
