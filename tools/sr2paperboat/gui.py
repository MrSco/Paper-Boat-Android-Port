"""Simple 1-click Tkinter GUI for sr2paperboat (no external dependencies)."""

from __future__ import annotations

import threading
import tkinter as tk
from pathlib import Path
from tkinter import filedialog, messagebox, ttk

from .__main__ import main as cli_main


def launch_gui() -> int:
    root = tk.Tk()
    root.title("sr2paperboat — Paper Mario Star Rod to PaperBoat Converter")
    root.geometry("620x360")
    root.resizable(False, False)

    rom_var = tk.StringVar()
    mod_var = tk.StringVar()
    out_var = tk.StringVar()
    name_var = tk.StringVar(value="Paper Mario: Master Quest")
    status_var = tk.StringVar(value="Pick your vanilla US .z64 ROM and Star Rod .mod file, then click Convert.")

    frm = ttk.Frame(root, padding=16)
    frm.pack(fill="both", expand=True)

    def browse_rom() -> None:
        p = filedialog.askopenfilename(title="Select Paper Mario (USA) ROM", filetypes=[("N64 ROM", "*.z64 *.v64 *.n64"), ("All files", "*.*")])
        if p:
            rom_var.set(p)

    def browse_mod() -> None:
        p = filedialog.askopenfilename(title="Select Star Rod .mod patch", filetypes=[("Star Rod Mod", "*.mod"), ("All files", "*.*")])
        if p:
            mod_var.set(p)
            stem = Path(p).stem
            name_var.set(stem.replace("_", " "))
            if not out_var.get():
                out_var.set(str(Path(p).with_suffix(".o2r")))

    def browse_out() -> None:
        p = filedialog.asksaveasfilename(title="Save PaperBoat .o2r", defaultextension=".o2r", filetypes=[("PaperBoat Mod", "*.o2r")])
        if p:
            out_var.set(p)

    rows = [
        ("Vanilla US ROM (.z64):", rom_var, browse_rom),
        ("Star Rod Mod (.mod):", mod_var, browse_mod),
        ("Output Archive (.o2r):", out_var, browse_out),
    ]
    for r, (label, var, cmd) in enumerate(rows):
        ttk.Label(frm, text=label).grid(row=r, column=0, sticky="w", pady=6)
        ttk.Entry(frm, textvariable=var, width=48).grid(row=r, column=1, padx=8, pady=6)
        ttk.Button(frm, text="Browse…", command=cmd).grid(row=r, column=2, pady=6)

    ttk.Label(frm, text="Campaign Name:").grid(row=3, column=0, sticky="w", pady=6)
    ttk.Entry(frm, textvariable=name_var, width=48).grid(row=3, column=1, padx=8, pady=6)

    progress = ttk.Progressbar(frm, mode="indeterminate", length=560)
    progress.grid(row=4, column=0, columnspan=3, pady=(14, 6))

    status_lbl = ttk.Label(frm, textvariable=status_var, wraplength=560)
    status_lbl.grid(row=5, column=0, columnspan=3, sticky="w", pady=6)

    def run_convert() -> None:
        rom, mod, out = rom_var.get().strip(), mod_var.get().strip(), out_var.get().strip()
        if not rom or not mod or not out:
            messagebox.showwarning("Missing files", "Please choose your vanilla ROM, .mod file, and output .o2r path.")
            return
        convert_btn.config(state="disabled")
        progress.start(10)
        status_var.set("Converting Star Rod mod into PaperBoat .o2r…")

        def worker() -> None:
            mod_id = Path(mod).stem.lower().replace(" ", "_").replace(".", "_")
            argv = [
                "convert",
                "--rom", rom,
                "--mod", mod,
                "--out", out,
                "--id", mod_id,
                "--name", name_var.get().strip() or mod_id,
            ]
            # Auto-attach bundled PMMQ Lua logic pack if filename looks like PMMQ
            lua_pack = Path(__file__).resolve().parent / "logic_packs" / "pmmq_1_5_1_1" / "main.lua"
            if "pmmq" in mod_id and lua_pack.is_file():
                argv.extend(["--lua-script", str(lua_pack)])
            try:
                rc = cli_main(argv)
                if rc == 0:
                    root.after(0, lambda: on_done(True, f"Done! Drop '{Path(out).name}' into PaperBoat's mods/ folder."))
                else:
                    root.after(0, lambda: on_done(False, f"Converter exited with code {rc}."))
            except Exception as ex:
                root.after(0, lambda err=str(ex): on_done(False, err))

        threading.Thread(target=worker, daemon=True).start()

    def on_done(ok: bool, msg: str) -> None:
        progress.stop()
        convert_btn.config(state="normal")
        status_var.set(msg)
        if ok:
            messagebox.showinfo("Conversion Complete", msg)
        else:
            messagebox.showerror("Conversion Failed", msg)

    convert_btn = ttk.Button(frm, text="Convert to PaperBoat .o2r", command=run_convert)
    convert_btn.grid(row=6, column=0, columnspan=3, pady=14)

    root.mainloop()
    return 0


if __name__ == "__main__":
    raise SystemExit(launch_gui())
