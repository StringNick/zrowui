#!/usr/bin/env python3
"""Cross-compile the 12 canonical Vulkan SPIR-V shaders into HLSL SM 5.1 via spirv-cross
and emit portable C11 byte arrays in pkg/gpu_d3d12/c/d3d12_shaders_embed.{h,c}.

The builtin effects come the same way from the modules of tools/gen_builtin_effects.py.
Zero .incbin / inline asm dependency — compiles identically with MSVC, Clang, and mingw-w64.

  gen_hlsl_shaders_c.py [SPIRV_CROSS]   from the SPIR-V
  gen_hlsl_shaders_c.py --keep          from the HLSL embedded now: only the steps after spirv-cross and the effects again
  gen_hlsl_shaders_c.py --check         d3d12_dxbc.c holds the bytecode of this very HLSL (tools/windows/dxbc.c makes it, on Windows)
"""

from __future__ import annotations

import hashlib
import os
import re
import subprocess
import sys
from pathlib import Path

from gen_builtin_effects import DRAWN, NAMES as BUILTIN_EFFECTS

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
DEFAULT_SPIRV_CROSS = Path.home() / ".cache/zrowui/shader-tools/bin/spirv-cross"
SPV_DIR = REPO_ROOT / "pkg" / "gpu_vulkan" / "c" / "shaders"
OUT_DIR = REPO_ROOT / "pkg" / "gpu_d3d12" / "c"

# (c_symbol_name, spv_filename, stage, entry_point, extra_flags)
SHADERS = [
    ("render_vert", "render.vert.spv", "vert", "vs", ["--flip-vert-y"]),
    ("render_frag", "render.frag.spv", "frag", "ps", []),
    ("render_core_frag", "render_core.frag.spv", "frag", "ps_core", []),
    ("render_replace_frag", "render_replace.frag.spv", "frag", "ps_replace", []),
    ("render_plain_frag", "render_plain.frag.spv", "frag", "ps_plain", []),
    ("halve_comp", "halve.comp.spv", "comp", "halve", []),
    ("fx6a_down_comp", "fx6a_down.comp.spv", "comp", "fx6a_down", []),
    ("fx6a_gaussian_comp", "fx6a_gaussian.comp.spv", "comp", "fx6a_gaussian", []),
    ("fx6a_vert", "fx6a.vert.spv", "vert", "fx6a_vs", ["--flip-vert-y"]),
    ("fx6a_copy_frag", "fx6a_copy.frag.spv", "frag", "fx6a_copy", []),
    ("effect_vert", "effect.vert.spv", "vert", "effect_vs", ["--flip-vert-y"]),
    ("effect_probe_frag", "effect_probe.frag.spv", "frag", "effect_probe", []),
]

EFFECT_ENTRY = "effect_main"


def postprocess_hlsl(src: str, filename: str) -> str:
    """Normalize spirv-cross SM 5.1 output so FXC (d3dcompiler_47.dll) accepts every shader cleanly."""
    # 1. Deduplicate duplicate ByteAddressBuffer aliases sharing register(tN, spaceM)
    #    (FXC rejects two declarations bound to the same SRV slot).
    bab_re = re.compile(r"^ByteAddressBuffer\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*register\((t\d+),\s*(space\d+)\)\s*;\s*$")
    seen_bab: dict[tuple[str, str], str] = {}
    rename_map: dict[str, str] = {}
    lines: list[str] = []
    for line in src.splitlines():
        m = bab_re.match(line)
        if m:
            sym, reg, space = m.group(1), m.group(2), m.group(3)
            key = (reg, space)
            if key in seen_bab:
                rename_map[sym] = seen_bab[key]
                continue
            seen_bab[key] = sym
        lines.append(line)

    out = "\n".join(lines) + "\n"
    for old_sym, new_sym in rename_map.items():
        out = re.sub(rf"\b{re.escape(old_sym)}\b", new_sym, out)

    # 2. Annotate unannotated `cbuffer Push` / `cbuffer EffectPush` with explicit `: register(b0, space0)`.
    out = re.sub(
        r"^cbuffer\s+(Push|EffectPush)\s*$",
        r"cbuffer \1 : register(b0, space0)",
        out,
        flags=re.MULTILINE,
    )

    # 3. FXC cannot write to a component of a vector by a computed index inside a loop ("forced to unroll loop, but unrolling failed").
    out = re.sub(
        r"^(\s+)(\w+)\[([A-Za-z_]\w*)\] ([-+])= (\w+);$",
        r"\1\2 \4= (int4(0, 1, 2, 3) == \3) ? \5.xxxx : 0.0f.xxxx;",
        out,
        flags=re.MULTILINE,
    )

    # 4. FXC gives registers in the order of the fields. A pixel shader that reads only a later output of the vertex shader has to name those before it.
    if filename == "render_core.frag.spv":
        only = "struct SPIRV_Cross_Input\n{\n    nointerpolation uint v_inst : TEXCOORD2;"
        if only not in out and "float2 v_tex : TEXCOORD1;" not in out:
            raise RuntimeError(f"{filename}: the inputs have changed")
        out = out.replace(only, only.replace("    noint", "    float2 v_p : TEXCOORD0;\n    float2 v_tex : TEXCOORD1;\n    noint"))

    if filename == "render_plain.frag.spv" and "float2 v_tex : TEXCOORD1;" not in out:
        out, places = re.subn(r"(struct SPIRV_Cross_Input\n\{\n    float2 \w+ : TEXCOORD0;\n)", r"\1    float2 v_tex : TEXCOORD1;\n", out)
        if places != 1:
            raise RuntimeError(f"{filename}: the inputs have changed")

    # 5. SV_InstanceID starts at 0 in every draw, gl_InstanceIndex at the first instance of the draw. That one comes as a fifth root constant.
    if filename == "render.vert.spv" and "first_instance" not in out:
        for old, new in (("    RenderPush _169_push : packoffset(c0);\n", "    RenderPush _169_push : packoffset(c0);\n    uint first_instance : packoffset(c1);\n"),
                         ("gl_InstanceIndex = int(stage_input.gl_InstanceIndex);", "gl_InstanceIndex = int(stage_input.gl_InstanceIndex + first_instance);")):
            if out.count(old) != 1:
                raise RuntimeError(f"{filename}: no place for the first instance")
            out = out.replace(old, new)

    # Sanity check: ensure no duplicate ByteAddressBuffer register(tN, spaceM) remains.
    found_keys: set[tuple[str, str]] = set()
    for line in out.splitlines():
        m = bab_re.match(line)
        if m:
            key = (m.group(2), m.group(3))
            if key in found_keys:
                raise RuntimeError(f"{filename}: duplicate ByteAddressBuffer register {key}")
            found_keys.add(key)

    return out


def format_c_byte_array(sym: str, data: bytes) -> str:
    # Always append trailing NUL byte so callers can pass as C string or explicit length.
    raw = data + b"\x00"
    lines = [f"static const unsigned char {sym}[{len(raw)}] = {{"]
    for i in range(0, len(raw), 16):
        chunk = raw[i : i + 16]
        hex_str = ", ".join(f"0x{b:02x}" for b in chunk)
        lines.append(f"    {hex_str},")
    lines.append("};")
    return "\n".join(lines)


def embedded_hlsl(sym: str) -> str:
    text = (OUT_DIR / "d3d12_shaders_embed.c").read_text(encoding="utf-8")
    body = re.search(rf"static const unsigned char {sym}\[\d+\] = \{{(.*?)\}};", text, re.DOTALL).group(1)
    return bytes(int(h, 16) for h in re.findall(r"0x([0-9a-f]{2})", body))[:-1].decode("utf-8")


def fnv1a64(data: bytes, h: int) -> int:
    for b in data:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def spv_digest(filename: str) -> str:
    return hashlib.sha256((SPV_DIR / filename).read_bytes()).hexdigest()[:16]


def check_dxbc() -> int:
    """Whether the HLSL is made from the SPIR-V that is there, and the bytecode from that HLSL. The keys are those of zr_d3d12_shader_key: source, entry point and profile."""
    want = {}
    for sym, _filename, stage, entry, _extra in SHADERS:
        if sym != "effect_probe_frag":
            want[sym] = (embedded_hlsl(f"k_hlsl_{sym}"), entry, {"vert": "vs_5_1", "frag": "ps_5_1", "comp": "cs_5_1"}[stage])
    for idx, name in enumerate(BUILTIN_EFFECTS):
        if name not in DRAWN:
            continue
        want[name] = (embedded_hlsl(f"k_builtin_hlsl_{idx}"), EFFECT_ENTRY, "ps_5_1")
    have = set(re.findall(r"^// key ([0-9a-f]{16}) ", (OUT_DIR / "d3d12_dxbc.c").read_text(encoding="utf-8"), re.MULTILINE))
    keys = {}
    for name, parts in want.items():
        h = 0xCBF29CE484222325
        for part in parts:
            h = fnv1a64(part.encode("utf-8"), h)
        keys[name] = f"{h:016x}"
    stale = [name for name, key in keys.items() if key not in have]
    if stale:
        print("no bytecode for " + ", ".join(stale) + ": run tools/windows/dxbc.c on Windows")
    text = (OUT_DIR / "d3d12_shaders_embed.c").read_text(encoding="utf-8")
    old = [filename for _sym, filename, *_ in SHADERS if f"// {filename} (spv={spv_digest(filename)}, " not in text]
    if old:
        print("HLSL of another SPIR-V for " + ", ".join(old) + ": run tools/gen_hlsl_shaders_c.py, then tools/windows/dxbc.c on Windows")
    return 1 if stale or old else 0


def main() -> int:
    if "--check" in sys.argv:
        return check_dxbc()
    # It writes the digest of the SPIR-V too, so it is for a change of the steps after spirv-cross and for nothing else.
    keep = "--keep" in sys.argv
    spirv_cross = Path(os.environ.get("SPIRV_CROSS", str(DEFAULT_SPIRV_CROSS)))
    if len(sys.argv) > 1 and not keep:
        spirv_cross = Path(sys.argv[1])
    if not keep and not spirv_cross.is_file():
        raise FileNotFoundError(f"spirv-cross not found at {spirv_cross}")

    OUT_DIR.mkdir(parents=True, exist_ok=True)
    generated: list[tuple[str, str, str, bytes, str]] = []

    def cross(spv_path: Path, stage: str, entry: str, extra: list[str]) -> str:
        if not spv_path.is_file():
            raise FileNotFoundError(f"missing SPIR-V input: {spv_path}")
        cmd = [str(spirv_cross), "--hlsl", "--shader-model", "51", "--rename-entry-point", "main", entry, stage, *extra, str(spv_path)]
        return subprocess.run(cmd, check=True, capture_output=True, text=True).stdout

    for sym, filename, stage, entry, extra in SHADERS:
        raw = embedded_hlsl(f"k_hlsl_{sym}") if keep else cross(SPV_DIR / filename, stage, entry, extra)
        hlsl = postprocess_hlsl(raw, filename)
        hlsl_bytes = hlsl.encode("utf-8")
        digest = hashlib.sha256(hlsl_bytes).hexdigest()[:16]
        generated.append((sym, filename, entry, hlsl_bytes, digest))
    effects = [b"" if name not in DRAWN else (embedded_hlsl(f"k_builtin_hlsl_{i}") if keep else cross(SPV_DIR / "builtin_effects" / f"{name}.frag.spv", "frag", EFFECT_ENTRY, [])).encode("utf-8")
               for i, name in enumerate(BUILTIN_EFFECTS)]

    h_path = OUT_DIR / "d3d12_shaders_embed.h"
    c_path = OUT_DIR / "d3d12_shaders_embed.c"

    h_lines = [
        "// GENERATED by tools/gen_hlsl_shaders_c.py. Do not edit.",
        "// Cross-compiled from pkg/gpu_vulkan/c/shaders/*.spv with spirv-cross --hlsl --shader-model 51.",
        "//",
        "// Root signature register contract (SM 5.1):",
        "//   Main render (render_vert + render_frag / render_core_frag / render_replace_frag / render_plain_frag):",
        "//     b0, space0 : cbuffer Push (RenderPush, 16 B, 4 dwords)",
        "//     t0, space0 : ByteAddressBuffer instances (64 B/row)",
        "//     t1, space0 : Texture2D<float4> maskAtlas (R8_UNORM)",
        "//     t2, space0 : Texture2D<float4> colorAtlas (R8G8B8A8_UNORM)",
        "//     t0..t13, space1 : Texture2D<float4> imageLevels[14]",
        "//     s1, space1 : SamplerState imageSampler (linear clamp-to-edge)",
        "//   Compute (halve_comp, fx6a_down_comp, fx6a_gaussian_comp):",
        "//     b0, space0 : cbuffer Push (Fx6aArgs, 40 B, 10 dwords; unused by halve)",
        "//     t0, space0 : Texture2D<float4> source/src",
        "//     u1, space0 : RWTexture2D<float4> target/dst",
        "//   FX6a copy (fx6a_vert + fx6a_copy_frag):",
        "//     t0, space0 : Texture2D<float4> source",
        "//     s0, space0 : SamplerState _source_sampler (linear clamp-to-transparent-black)",
        "//   Effects (effect_vert + effect_probe_frag / custom effect HLSL):",
        "//     b0, space0 (VS) : cbuffer EffectPush (32 B, 8 dwords)",
        "//     b0, space0 (PS) : cbuffer EffectBuiltins (48 B, 12 dwords)",
        "//     b1, space0 (PS) : optional author uniform cbuffer",
        "//     t0..t5, space1 (PS) : zr_backdrop, zr_content, zr_backdropBlur, zr_contentBlur, zr_image0, zr_image1",
        "//     s0..s5, space1 (PS) : linear clamp-to-edge samplers",
        "//",
        "// Specialization macros on render_frag / render_replace_frag:",
        "//   SPIRV_CROSS_CONSTANT_ID_0 = kCont    (CLASS_CONT = 1)",
        "//   SPIRV_CROSS_CONSTANT_ID_1 = kFillExt (CLASS_FILL_EXT = 2)",
        "//   SPIRV_CROSS_CONSTANT_ID_2 = kBorder  (CLASS_BORDER = 4)",
        "//   SPIRV_CROSS_CONSTANT_ID_3 = kShadow  (CLASS_SHADOW = 8)",
        "//   SPIRV_CROSS_CONSTANT_ID_4 = kGlyph   (CLASS_GLYPH = 16)",
        "//   SPIRV_CROSS_CONSTANT_ID_5 = kClip    (CLASS_CLIP = 32)",
        "//   SPIRV_CROSS_CONSTANT_ID_6 = kImage   (CLASS_IMAGE = 128)",
        "#pragma once",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        f"#define ZR_D3D12_HLSL_COUNT {len(generated)}u",
        f"#define ZR_D3D12_BUILTIN_EFFECT_COUNT {len(BUILTIN_EFFECTS)}u",
        "",
    ]
    for sym, _filename, _entry, _data, _digest in generated:
        h_lines.append(f"const char *zr_d3d12_hlsl_{sym}(size_t *out_len);")
    h_lines.extend([
        "",
        "uint32_t zr_d3d12_hlsl_count(void);",
        "uint64_t zr_d3d12_hlsl_name_len(uint32_t index);",
        "uint64_t zr_d3d12_hlsl_name_copy(uint32_t index, uint8_t *out, uint64_t out_cap);",
        "uint64_t zr_d3d12_hlsl_len(uint32_t index);",
        "uint64_t zr_d3d12_hlsl_copy(uint32_t index, uint8_t *out, uint64_t out_cap);",
        "",
        "uint32_t zr_d3d12_builtin_count(void);",
        "uint64_t zr_d3d12_builtin_name_len(uint32_t index);",
        "uint64_t zr_d3d12_builtin_name_copy(uint32_t index, uint8_t *out, uint64_t out_cap);",
        "uint64_t zr_d3d12_builtin_entry_len(uint32_t index);",
        "uint64_t zr_d3d12_builtin_entry_copy(uint32_t index, uint8_t *out, uint64_t out_cap);",
        "uint64_t zr_d3d12_builtin_hlsl_len(uint32_t index);",
        "uint64_t zr_d3d12_builtin_hlsl_copy(uint32_t index, uint8_t *out, uint64_t out_cap);",
        "const char *zr_d3d12_builtin_hlsl_ptr(uint32_t index, size_t *out_len);",
        "const char *zr_d3d12_builtin_entry_ptr(uint32_t index);",
        "",
    ])
    h_path.write_text("\n".join(h_lines), encoding="utf-8")

    c_lines = [
        "// GENERATED by tools/gen_hlsl_shaders_c.py. Do not edit.",
        '#include "d3d12_shaders_embed.h"',
        "#include <string.h>",
        "",
    ]

    for sym, filename, entry, data, digest in generated:
        c_lines.append(f"// {filename} (spv={spv_digest(filename)}, entry={entry}, {len(data)} bytes, sha256={digest}...)")
        c_lines.append(format_c_byte_array(f"k_hlsl_{sym}", data))
        c_lines.append("")

    for idx, (name, data) in enumerate(zip(BUILTIN_EFFECTS, effects)):
        if not data:
            continue
        entry = EFFECT_ENTRY
        digest = hashlib.sha256(data).hexdigest()[:16]
        c_lines.append(f"// builtin effect {name} (entry={entry}, {len(data)} bytes, sha256={digest}...)")
        c_lines.append(format_c_byte_array(f"k_builtin_hlsl_{idx}", data))
        c_lines.append("")

    for sym, _filename, _entry, data, _digest in generated:
        c_lines.extend([
            f"const char *zr_d3d12_hlsl_{sym}(size_t *out_len) {{",
            f"    if (out_len) *out_len = {len(data)}u;",
            f"    return (const char *)k_hlsl_{sym};",
            "}",
            "",
        ])

    c_lines.extend([
        "typedef struct {",
        "    const char *name;",
        "    uint32_t name_len;",
        "    const unsigned char *data;",
        "    uint64_t len;",
        "} zr_d3d12_hlsl_entry;",
        "",
        "static const zr_d3d12_hlsl_entry k_hlsl_entries[] = {",
    ])
    for sym, filename, _entry, data, _digest in generated:
        c_lines.append(f'    {{ "{filename}", {len(filename)}u, k_hlsl_{sym}, {len(data)}ull }},')
    c_lines.extend([
        "};",
        "",
        "typedef struct {",
        "    const char *name;",
        "    uint32_t name_len;",
        "    const char *entry;",
        "    uint32_t entry_len;",
        "    const unsigned char *data;",
        "    uint64_t len;",
        "} zr_d3d12_builtin_entry;",
        "",
        "static const zr_d3d12_builtin_entry k_builtin_entries[] = {",
    ])
    for idx, name in enumerate(BUILTIN_EFFECTS):
        c_lines.append(
            f'    {{ "{name}", {len(name)}u, "{EFFECT_ENTRY}", {len(EFFECT_ENTRY)}u, {f"k_builtin_hlsl_{idx}" if effects[idx] else "NULL"}, {len(effects[idx])}ull }},'
        )
    c_lines.extend([
        "};",
        "",
        "uint32_t zr_d3d12_hlsl_count(void) {",
        "    return (uint32_t)(sizeof(k_hlsl_entries) / sizeof(k_hlsl_entries[0]));",
        "}",
        "",
        "uint64_t zr_d3d12_hlsl_name_len(uint32_t index) {",
        "    if (index >= zr_d3d12_hlsl_count()) return 0;",
        "    return (uint64_t)k_hlsl_entries[index].name_len;",
        "}",
        "",
        "uint64_t zr_d3d12_hlsl_name_copy(uint32_t index, uint8_t *out, uint64_t out_cap) {",
        "    if (index >= zr_d3d12_hlsl_count() || !out || out_cap == 0) return 0;",
        "    uint64_t n = (uint64_t)k_hlsl_entries[index].name_len;",
        "    if (out_cap < n) n = out_cap;",
        "    memcpy(out, k_hlsl_entries[index].name, (size_t)n);",
        "    return n;",
        "}",
        "",
        "uint64_t zr_d3d12_hlsl_len(uint32_t index) {",
        "    if (index >= zr_d3d12_hlsl_count()) return 0;",
        "    return k_hlsl_entries[index].len;",
        "}",
        "",
        "uint64_t zr_d3d12_hlsl_copy(uint32_t index, uint8_t *out, uint64_t out_cap) {",
        "    if (index >= zr_d3d12_hlsl_count() || !out || out_cap == 0) return 0;",
        "    uint64_t n = k_hlsl_entries[index].len;",
        "    if (out_cap < n) n = out_cap;",
        "    memcpy(out, k_hlsl_entries[index].data, (size_t)n);",
        "    return n;",
        "}",
        "",
        "uint32_t zr_d3d12_builtin_count(void) {",
        "    return (uint32_t)(sizeof(k_builtin_entries) / sizeof(k_builtin_entries[0]));",
        "}",
        "",
        "uint64_t zr_d3d12_builtin_name_len(uint32_t index) {",
        "    if (index >= zr_d3d12_builtin_count()) return 0;",
        "    return (uint64_t)k_builtin_entries[index].name_len;",
        "}",
        "",
        "uint64_t zr_d3d12_builtin_name_copy(uint32_t index, uint8_t *out, uint64_t out_cap) {",
        "    if (index >= zr_d3d12_builtin_count() || !out || out_cap == 0) return 0;",
        "    uint64_t n = (uint64_t)k_builtin_entries[index].name_len;",
        "    if (out_cap < n) n = out_cap;",
        "    memcpy(out, k_builtin_entries[index].name, (size_t)n);",
        "    return n;",
        "}",
        "",
        "uint64_t zr_d3d12_builtin_entry_len(uint32_t index) {",
        "    if (index >= zr_d3d12_builtin_count()) return 0;",
        "    return (uint64_t)k_builtin_entries[index].entry_len;",
        "}",
        "",
        "uint64_t zr_d3d12_builtin_entry_copy(uint32_t index, uint8_t *out, uint64_t out_cap) {",
        "    if (index >= zr_d3d12_builtin_count() || !out || out_cap == 0) return 0;",
        "    uint64_t n = (uint64_t)k_builtin_entries[index].entry_len;",
        "    if (out_cap < n) n = out_cap;",
        "    memcpy(out, k_builtin_entries[index].entry, (size_t)n);",
        "    return n;",
        "}",
        "",
        "uint64_t zr_d3d12_builtin_hlsl_len(uint32_t index) {",
        "    if (index >= zr_d3d12_builtin_count()) return 0;",
        "    return k_builtin_entries[index].len;",
        "}",
        "",
        "uint64_t zr_d3d12_builtin_hlsl_copy(uint32_t index, uint8_t *out, uint64_t out_cap) {",
        "    if (index >= zr_d3d12_builtin_count() || !out || out_cap == 0) return 0;",
        "    uint64_t n = k_builtin_entries[index].len;",
        "    if (out_cap < n) n = out_cap;",
        "    memcpy(out, k_builtin_entries[index].data, (size_t)n);",
        "    return n;",
        "}",
        "",
        "const char *zr_d3d12_builtin_hlsl_ptr(uint32_t index, size_t *out_len) {",
        "    if (index >= zr_d3d12_builtin_count()) {",
        "        if (out_len) *out_len = 0;",
        "        return NULL;",
        "    }",
        "    if (out_len) *out_len = (size_t)k_builtin_entries[index].len;",
        "    return (const char *)k_builtin_entries[index].data;",
        "}",
        "",
        "const char *zr_d3d12_builtin_entry_ptr(uint32_t index) {",
        "    if (index >= zr_d3d12_builtin_count()) return NULL;",
        "    return k_builtin_entries[index].entry;",
        "}",
        "",
    ])
    c_path.write_text("\n".join(c_lines), encoding="utf-8")

    total = sum(len(d) for _, _, _, d, _ in generated)
    print(f"Generated {len(generated)} HLSL SM 5.1 shaders ({total} bytes) + {len(BUILTIN_EFFECTS)} builtin effect(s) -> {c_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
