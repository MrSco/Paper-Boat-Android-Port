# PaperBoat
*Harbour Masters port of Paper Mario 64*

Developers:
* Bass3l
* JeodC
* KiritoDv
* Caladius

## Website & Discord
Official Website: https://www.harbourmasters.org/

Official Discord: https://discord.gg/harbourmasters

*If you're having any trouble after reading through this `README`, feel free ask for help in the PaperBoat text channels. Please keep in mind that we do not condone piracy.*

# Quick Start

PaperBoat does not include any copyrighted assets.  You are required to provide a supported copy of the game.

### 1. Verify your ROM dump
US SHA1 Hash: `3837f44cda784b466c9a2d99df70d77c322b97a0`
You can verify you have dumped a supported copy of the game by using the compatibility checker at https://paperboat.equipment/.

### 2. Download PaperBoat from [Releases](https://github.com/HarbourMasters/PaperBoat/releases)

### 3. Launch the Game!
#### Windows
* Extract the zip
* Launch `paperboat.exe`

#### Linux
* Place your supported copy of the game in the same folder as the appimage.
* Execute `paperboat.appimage`. You may have to `chmod +x` the appimage via terminal.

#### macOS
* Run `paperboat.app`.
* When prompted, select your supported copy of the game.

### 4. Play!

Congratulations, you are now sailing with PaperBoat! Have fun!

# Configuration

### Default keyboard configuration
| N64 | A | B | Z | Start | Analog stick | C buttons | D-Pad |
| - | - | - | - | - | - | - | - |
| Keyboard | X | C | Z | Space | WASD | Arrow keys | TFGH |

### Other shortcuts
| Keys | Action |
| - | - |
| Esc | Toggle menubar |
| F11 | Fullscreen |
| Tab | Toggle Alternate assets |
| Ctrl+R | Reset |

### Graphics Backends
Currently, there are three rendering APIs supported: DirectX 11 (Windows), OpenGL (all platforms), and Metal (macOS). You can change which API to use in the `Settings` menu of the menubar, which requires a restart.

If you're having an issue with crashing, you can also change the API manually in the `paperboat.cfg.json` file by finding the `"Backend": {` section and updating the backend ID and name. Be sure to use one of the valid values:

- `0` = DirectX 11 (default on Windows)
- `1` = OpenGL
- `2` = Metal (default on macOS)

# Custom Assets

Custom assets are packed in `.o2r` or `.otr` files. To use custom assets, place them in the `mods` folder.

If you're interested in creating and/or packing your own custom asset `.o2r`/`.otr` files, check out the following tools:
* [**retro - OTR and O2R generator**](https://github.com/HarbourMasters64/retro)
* [**fast64 - Blender plugin (Note that PM64 is not fully supported at this time)**](https://github.com/HarbourMasters/fast64)

---

# ROM Hacks & Campaign Mods (Star Rod → PaperBoat)

PaperBoat now includes a **Native Mod Platform** (`mod.json` v1, dynamic map/battle/table registries, 64-bit Runtime EVT VM with 695 native `API_CALLABLE` symbols, sandboxed **Lua 5.4** scripting, and isolated per-campaign saves) paired with **`sr2paperboat`** — a clean-room PC converter for legacy N64 Star Rod `.mod` patches such as **Paper Mario: Master Quest** (`PMMQ 1.5.1.1`) and **Master Quest Jr.**

> **Runs natively with OpenXR VR (Quest 3), 60fps+, widescreen, and HD texture packs!**  
> *No copyrighted ROMs or mod files are distributed with PaperBoat — you supply your own Paper Mario (USA) ROM and `.mod` patch.*

<table>
  <tr>
    <td align="center" width="50%">
      <img src="./docs/images/mq-title-android.png" alt="Paper Mario: Master Quest title screen running natively in PaperBoat on Android" />
      <br />
      <sub><b>Master Quest 1.5.1.1</b> — Custom title screen rendered natively in Fast3D on Android</sub>
    </td>
    <td align="center" width="50%">
      <img src="./docs/images/mq-intro-android.png" alt="PaperBoat running Master Quest campaign on Android" />
      <br />
      <sub><b>Native Campaign Mode</b> — Isolated <code>saves/pmmq_1_5_1_1/</code> + OpenXR VR ready</sub>
    </td>
  </tr>
</table>

### 3-Step Quick Start (PC → Android / Quest 3 / Desktop)

#### 1. Convert your Star Rod `.mod` into a PaperBoat `.o2r`
Requires **Python 3.10+**, your own vanilla **Paper Mario (USA)** `.z64`/`.v64`/`.n64` ROM, and a Star Rod `.mod` file (e.g. `PMMQ_1.5.1.1.mod`):

```powershell
$env:PYTHONPATH = "tools"
python -m sr2paperboat convert `
  --rom "path\to\Paper Mario (USA).z64" `
  --mod "path\to\PMMQ_1.5.1.1.mod" `
  --out "pmmq_1.5.1.1.o2r" `
  --id "pmmq_1_5_1_1" `
  --name "Paper Mario: Master Quest" `
  --version "1.5.1.1" `
  --lua-script "tools\sr2paperboat\logic_packs\pmmq_1_5_1_1\main.lua"
```

*(Optional: pass `--torch-exe path\to\torch.exe` to also convert all modified/added 3D `PM64:SHAPE` maps via Torch, or `--emit-torch-yaml out_dir` to generate a Torch YAML workspace.)*

#### 2. Drop the `.o2r` into `mods/`
- **Desktop:** Copy `pmmq_1.5.1.1.o2r` into PaperBoat's `mods/` folder.
- **Android / Quest 3:** Open PaperBoat → **Options → System → Mods → Import mod** (or copy directly to `Android/data/dev.net64.paperboat.debug/files/mods/`).

#### 3. Select Your Campaign & Play
- **Desktop:** Open the Mod Menu → pick **Paper Mario: Master Quest** under **Campaign** → **Apply & Restart**.
- **Android / Quest 3:** Open **Mods → Active Campaign → Choose** → select **Paper Mario: Master Quest** → **Restart game**.
- Your vanilla saves stay untouched in `saves/` while each campaign gets its own isolated slot directory (`saves/<saveNamespace>/`) plus persistent `modVars`.

### What `sr2paperboat` Converts Automatically
| Layer | Format Inside `.o2r` | Example (`PMMQ 1.5.1.1`) |
| :--- | :--- | :--- |
| **Title Screen & Logo** | `title_screen/*` (`OBLB` + `OTEX`) | 6 native assets |
| **3D Map Shapes** *(with `--torch-exe`)* | `shapes/*` (`PM64:SHAPE`, DLists, Vtx) | 11,314 Fast3D resources |
| **Map Collisions** | `collisions/<map>_hit` (`OBLB`) | 168 little-endian collision files |
| **Backgrounds** | `backgrounds/*` (`CI8` + `RGBA16` `OTEX`) | 37 assets |
| **NPC & Enemy Sprites** | `sprites/npc_sprite_XXX` (`OBLB`) | 242 sprites (126 new, 116 modified) |
| **Dialogue & Custom Text** | `messages/mod_<SS>_<IIII>` (`OBLB`) | 1,205 messages (incl. Section `0x2F`) |
| **Enemy, Item & Move Tables** | `tables/*.json` | 146 enemies, 60 items, 78 moves |
| **Added Maps, Battles & EVT** | `maps/registry.json`, `battles/registry.json`, `evt/bundle.pbevt.json` | 24 maps, 86 EVT scripts, 129 battles |
| **Custom Mod Mechanics** | `scripts/main.lua` (Sandboxed Lua 5.4) | Clean-room logic pack + persistent `modVars` |

> **Inspect any Star Rod `.mod` without a ROM:**
> ```powershell
> $env:PYTHONPATH = "tools"
> python -m sr2paperboat audit --mod "path\to\PMMQ_1.5.1.1.mod" --hooks
> ```

# Development

### Building
If you want to manually compile PaperBoat, please consult the [building instructions](docs/BUILDING.md).

### Playtesting
If you want to playtest a continuous integration build, you can find them at the links below. Keep in mind that these are for playtesting only, and you will likely encounter bugs and possibly crashes.

* [Windows](https://nightly.link/HarbourMasters/PaperBoat/workflows/build/develop/Paperboat-windows.zip)
* [macOS](https://nightly.link/HarbourMasters/PaperBoat/workflows/build/develop/Paperboat-mac.zip)
* [Linux](https://nightly.link/HarbourMasters/PaperBoat/workflows/build/develop/Paperboat-linux.zip)

<a href="https://github.com/Kenix3/libultraship/">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="./docs/poweredbylus.darkmode.png">
    <img alt="Powered by libultraship" src="./docs/poweredbylus.lightmode.png">
  </picture>
</a>

# Special Thanks:

This wouldn't have been possible without your amazing work:

* [The Paper Mario decomp team](https://github.com/pmret/papermario)
* [The Paper Mario DX team](https://github.com/bates64/papermario-dx)

# AI Disclosure

PaperBoat accepts pull requests that use AI, within policy guidelines. For more information please see the HarbourMasters [AI Policy](https://github.com/HarbourMasters/code-of-conduct/blob/main/AI_POLICY.md).
