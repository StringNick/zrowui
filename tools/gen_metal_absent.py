#!/usr/bin/env python3
"""Writes pkg/gpu_metal/c/metal_absent.c: the functions of the Metal bridge for systems without Metal. Run it when `metal_bridge.h` changes.

The renderer asks which backend there is before it calls one, but the program names all of them, so the linker of Linux and Android wants them.
"""
import pathlib
import re

HERE = pathlib.Path(__file__).resolve().parent.parent / "pkg/gpu_metal/c"
text = ""
for name in ("metal_bridge.h", "metal_shaders_embed.h"):
    text += re.sub(r"//[^\n]*|/\*.*?\*/", "", (HERE / name).read_text(), flags=re.S)
# Here 1 means yes and 0 no; everywhere else 0 means that it went well.
YES_NO = {f"zr_mtl_b_{n}" for n in ("device_lost", "image_update", "surface_fx6a_idle", "presented_entry", "gpu_entry", "surface_wide", "prep_wait")}
found = re.findall(r"^((?:const )?\w+(?: \*+| ))\s*(zr_mtl_\w+)\(([^;{]*)\);", text, flags=re.M | re.S)
out = [
    "// Made by tools/gen_metal_absent.py: the Metal bridge where there is no Metal. Everything fails and changes nothing.",
    "#if !defined(__APPLE__) && !defined(__wasm__)",
    '#include "metal_bridge.h"',
    '#include "metal_offscreen.h"',
    '#include "metal_shaders_embed.h"',
    "",
    '#pragma GCC diagnostic ignored "-Wunused-parameter"',
    "",
]
for kind, name, args in found:
    args = " ".join(args.split())
    kind = kind.strip()
    fails = kind == "int32_t" and name not in YES_NO
    body = "" if kind == "void" else f"return {'ZR_MTL_NO_DEVICE' if fails else 0}; "
    out.append(f"{kind} {name}({args}) {{ {body}}}")
out += ["#endif", ""]
(HERE / "metal_absent.c").write_text("\n".join(out))
print(f"{len(found)} functions")
