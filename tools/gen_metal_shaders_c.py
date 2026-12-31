#!/usr/bin/env python3
"""Generate pkg/gpu_metal/c/shaders/* and metal_shaders_embed.{h,c} from zrowui Metal shaders.

Ports packages/native/src/gpu/metal/metallib_pack_main.zig's combineMetal transform so the
combined zrowui.metal translation unit matches zrowui byte-for-byte semantically (shared structs,
deduplicated function_constants, ps/ps_replace reuse, pass-by-value register optimization), and
embeds zrowui.metal + all 23 builtin_effects/*.metal via #embed, or .incbin in older compilers (zero huge hex arrays in git).
"""

from __future__ import annotations

import hashlib
import os
import re
import shutil
import sys
from dataclasses import dataclass
from pathlib import Path

from embed_c import declare

DEFAULT_ZROWUI_ENV = "ZROWUI_ZIG_ROOT"
OUT_ROOT = Path(__file__).resolve().parent.parent / "pkg" / "gpu_metal" / "c"

MSL_FILES = [
    "shaders/out/render.vert.metal",
    "shaders/out/render.frag.metal",
    "shaders/out/render_core.frag.metal",
    "shaders/out/render_replace.frag.metal",
    "shaders/out/halve.comp.metal",
    "shaders/out/fx6a_down.comp.metal",
    "shaders/out/fx6a_gaussian.comp.metal",
    "shaders/out/fx6a.vert.metal",
    "shaders/out/fx6a_copy.frag.metal",
    "shaders/out/effect.vert.metal",
]

BUILTIN_EFFECTS = [
    "backdrop-color",
    "backdrop-frosted",
    "blend-color",
    "blend-color-burn",
    "blend-color-dodge",
    "blend-darken",
    "blend-difference",
    "blend-exclusion",
    "blend-hard-light",
    "blend-hue",
    "blend-lighten",
    "blend-luminosity",
    "blend-multiply",
    "blend-overlay",
    "blend-saturation",
    "blend-screen",
    "blend-soft-light",
    "color",
    "drop-shadow",
    "onboarding-scene",
    "shimmer",
    "waterline-strip",
    "waterline-tabs",
]

REPO_BUILTIN_EFFECTS = {
    "backdrop-frosted",
    "onboarding-scene",
    "shimmer",
    "waterline-strip",
    "waterline-tabs",
}

PS_HOT_INLINE_FUNCS = {"sat", "premul", "any4", "contDist"}

BY_VAL_TYPES = {
    "float",
    "float2",
    "float3",
    "float4",
    "bool",
    "bool4",
    "int",
    "int2",
    "int3",
    "int4",
    "uint",
    "uint2",
    "uint3",
    "uint4",
    "Inst",
    "ContCorner",
}

MAX_FC = 32


@dataclass
class PreEntryBlock:
    kind: str  # "struct_block" | "constant_line" | "func_block"
    name: str
    start: int
    end: int
    sig: str


@dataclass
class ConvertedArg:
    func_name: str
    param_idx: int
    read_only: bool


def is_ident_char(c: str) -> bool:
    return ("a" <= c <= "z") or ("A" <= c <= "Z") or ("0" <= c <= "9") or c == "_"


def entry_name_from_sig(sig: str) -> str | None:
    if not (sig.startswith("vertex ") or sig.startswith("fragment ") or sig.startswith("kernel ")):
        return None
    paren = sig.find("(")
    if paren < 0:
        return None
    end = paren
    while end > 0 and sig[end - 1] == " ":
        end -= 1
    start = end
    while start > 0 and is_ident_char(sig[start - 1]):
        start -= 1
    return sig[start:end] if start < end else None


def parse_fc_index(line: str) -> int | None:
    marker = "[[function_constant("
    pos = line.find(marker)
    if pos < 0:
        return None
    start = pos + len(marker)
    end = line.find(")]]", start)
    if end < 0:
        return None
    try:
        return int(line[start:end], 10)
    except ValueError:
        return None


def func_name_from_sig(sig: str) -> str | None:
    return entry_name_from_sig("vertex " + sig) if "(" in sig else None


def struct_name_from_line(line: str) -> str | None:
    if not line.startswith("struct "):
        return None
    rest = line[len("struct ") :].lstrip(" ")
    end = 0
    while end < len(rest) and is_ident_char(rest[end]):
        end += 1
    return rest[:end] if end > 0 else None


def normalize_ssa_ids(text: str) -> str:
    return re.sub(r"(?<![A-Za-z0-9_])_[0-9]+(?![A-Za-z0-9_])", "_", text)


def contains_ident_token(line: str, ident: str) -> bool:
    pos = 0
    while True:
        idx = line.find(ident, pos)
        if idx < 0:
            return False
        before_ok = idx == 0 or not is_ident_char(line[idx - 1])
        after_idx = idx + len(ident)
        after_ok = after_idx == len(line) or not is_ident_char(line[after_idx])
        if before_ok and after_ok:
            return True
        pos = idx + 1


def is_param_written_in_body(body_lines: list[str], name: str) -> bool:
    for line in body_lines:
        pos = 0
        while True:
            idx = line.find(name, pos)
            if idx < 0:
                break
            before_ok = idx == 0 or not is_ident_char(line[idx - 1])
            end_idx = idx + len(name)
            after_ok = end_idx == len(line) or not is_ident_char(line[end_idx])
            pos = idx + 1
            if not (before_ok and after_ok):
                continue

            p = idx
            while p > 0 and line[p - 1] == " ":
                p -= 1
            if p > 0 and line[p - 1] == "&":
                return True
            if p >= 2 and (line[p - 2 : p] in ("++", "--")):
                return True

            k = end_idx
            while k < len(line) and line[k] == ".":
                k += 1
                while k < len(line) and is_ident_char(line[k]):
                    k += 1
            while k < len(line) and line[k] == " ":
                k += 1
            if k < len(line):
                c = line[k]
                if c == "=" and (k + 1 >= len(line) or line[k + 1] != "="):
                    return True
                if c in "+-*/%&|^" and k + 1 < len(line) and line[k + 1] == "=":
                    return True
                if k + 1 < len(line) and line[k : k + 2] in ("++", "--"):
                    return True
                if k == end_idx and c in ",)" and p > 0 and line[p - 1] in ",(":
                    return True
    return False


def find_matching_paren(s: str, open_idx: int) -> int | None:
    paren = 0
    angle = 0
    for i in range(open_idx, len(s)):
        ch = s[i]
        if ch == "<":
            angle += 1
        elif ch == ">":
            if angle > 0:
                angle -= 1
        elif ch == "(":
            if angle == 0:
                paren += 1
        elif ch == ")":
            if angle == 0:
                paren -= 1
                if paren == 0:
                    return i
    return None


def nth_call_arg(args_slice: str, target_idx: int) -> str | None:
    paren = 0
    angle = 0
    cur_idx = 0
    start = 0
    for i, c in enumerate(args_slice):
        if c == "<":
            angle += 1
        elif c == ">":
            if angle > 0:
                angle -= 1
        elif c == "(":
            paren += 1
        elif c == ")":
            if paren > 0:
                paren -= 1
        elif c == "," and paren == 0 and angle == 0:
            if cur_idx == target_idx:
                return args_slice[start:i].strip(" ")
            cur_idx += 1
            start = i + 1
    if cur_idx == target_idx:
        return args_slice[start:].strip(" ")
    return None


def is_spv_param_temp(tok: str) -> bool:
    if tok == "param":
        return True
    return tok.startswith("param_") and len(tok) > 6 and tok[6:].isdigit()


def is_arg_dead_at_all_call_sites(lines: list[str], func_name: str, param_idx: int) -> bool:
    for li, line in enumerate(lines):
        if not line or line[0] != " ":
            continue
        pos = 0
        while True:
            idx = line.find(func_name, pos)
            if idx < 0:
                break
            pos = idx + 1
            before_ok = idx == 0 or not is_ident_char(line[idx - 1])
            after = idx + len(func_name)
            if not before_ok or after >= len(line) or line[after] != "(":
                continue
            close = find_matching_paren(line, after)
            if close is None:
                return False
            arg = nth_call_arg(line[after + 1 : close], param_idx)
            if arg is None or not is_spv_param_temp(arg):
                return False
            for scan in range(li + 1, len(lines)):
                if lines[scan] == "}":
                    break
                if contains_ident_token(lines[scan], arg):
                    return False
    return True


def make_by_value_sig(
    func_name: str,
    sig: str,
    body_lines: list[str],
    call_lines: list[str],
    converted_out: list[ConvertedArg],
) -> str:
    open_i = sig.find("(")
    if open_i < 0:
        return sig
    close_i = find_matching_paren(sig, open_i)
    if close_i is None:
        return sig
    params = sig[open_i + 1 : close_i]
    parts: list[str] = []
    paren = 0
    angle = 0
    p_start = 0
    param_idx = 0
    for i in range(len(params) + 1):
        at_end = i == len(params)
        is_sep = not at_end and params[i] == "," and paren == 0 and angle == 0
        if not at_end and not is_sep:
            c = params[i]
            if c == "<":
                angle += 1
            elif c == ">" and angle > 0:
                angle -= 1
            elif c == "(":
                paren += 1
            elif c == ")" and paren > 0:
                paren -= 1
            continue
        raw_param = params[p_start:i].strip(" ")
        wrote = False
        if raw_param.startswith("thread const "):
            after = raw_param[len("thread const ") :]
            amp = after.find("&")
            if amp >= 0:
                ty = after[:amp]
                if ty in BY_VAL_TYPES:
                    parts.append(ty + after[amp + 1 :])
                    wrote = True
        elif raw_param.startswith("thread "):
            after = raw_param[len("thread ") :]
            amp = after.find("&")
            if amp >= 0:
                ty = after[:amp]
                name = after[amp + 1 :].strip(" ")
                if ty in BY_VAL_TYPES and name:
                    read_only = not is_param_written_in_body(body_lines, name)
                    if read_only or is_arg_dead_at_all_call_sites(call_lines, func_name, param_idx):
                        parts.append(ty + after[amp + 1 :])
                        converted_out.append(ConvertedArg(func_name, param_idx, read_only))
                        wrote = True
        if not wrote:
            parts.append(raw_param)
        param_idx += 1
        p_start = i + 1
    return sig[: open_i + 1] + ", ".join(parts) + sig[close_i:]


def qualify_sig(sig: str, mappings: list[tuple[str, str]]) -> str:
    map_dict = dict(mappings)
    out: list[str] = []
    i = 0
    while i < len(sig):
        if not is_ident_char(sig[i]):
            out.append(sig[i])
            i += 1
            continue
        j = i + 1
        while j < len(sig) and is_ident_char(sig[j]):
            j += 1
        tok = sig[i:j]
        prev_scope = i >= 2 and sig[i - 1] == ":" and sig[i - 2] == ":"
        if not prev_scope and tok in map_dict:
            out.append(f"{map_dict[tok]}::{tok}")
        else:
            out.append(tok)
        i = j
    return "".join(out)


def parse_pre_entry_blocks(path: str, pre_lines: list[str]) -> list[PreEntryBlock]:
    blocks: list[PreEntryBlock] = []
    i = 0
    while i < len(pre_lines):
        line = pre_lines[i]
        if not line or line.startswith("//"):
            i += 1
            continue
        if line.startswith("template<") or struct_name_from_line(line) is not None:
            start = i
            if line.startswith("template<"):
                i += 1
                if i >= len(pre_lines):
                    raise SystemExit(f"gen_metal_shaders_c: dangling template in {path}")
            sname = struct_name_from_line(pre_lines[i])
            if sname is None:
                raise SystemExit(f"gen_metal_shaders_c: expected struct in {path}")
            end = i + 1
            while end < len(pre_lines) and pre_lines[end] != "};":
                end += 1
            if end >= len(pre_lines):
                raise SystemExit(f"gen_metal_shaders_c: unterminated struct {sname} in {path}")
            blocks.append(PreEntryBlock("struct_block", sname, start, end + 1, ""))
            i = end + 1
            continue
        if line.startswith("constant "):
            blocks.append(PreEntryBlock("constant_line", "", i, i + 1, line))
            i += 1
            continue
        if line.startswith("static inline"):
            if i + 2 >= len(pre_lines) or pre_lines[i + 2] != "{":
                raise SystemExit(f"gen_metal_shaders_c: unexpected static inline block in {path}")
            sig = pre_lines[i + 1]
            fname = func_name_from_sig(sig)
            if fname is None:
                raise SystemExit(f"gen_metal_shaders_c: unnamed helper in {path}")
            end = i + 3
            while end < len(pre_lines) and pre_lines[end] != "}":
                end += 1
            if end >= len(pre_lines):
                raise SystemExit(f"gen_metal_shaders_c: unterminated helper {fname} in {path}")
            blocks.append(PreEntryBlock("func_block", fname, i + 2, end + 1, sig))
            i = end + 1
            continue
        raise SystemExit(f"gen_metal_shaders_c: unexpected top-level line in {path}: {line}")
    return blocks


def combine_metal(native_root: Path, rel_paths: list[str]) -> str:
    pragmas: list[str] = []
    fc_pairs: list[tuple[str, str] | None] = [None] * MAX_FC
    ps_structs: dict[str, str] = {}
    ps_struct_order: list[str] = []
    ps_norm_sigs: set[str] = set()
    ps_converted_args: list[ConvertedArg] = []
    ps_seen = False
    units: list[str] = []

    for rel in rel_paths:
        raw_bytes = (native_root / rel).read_text(encoding="utf-8")
        lines = [ln.rstrip("\r") for ln in raw_bytes.split("\n")]
        filtered: list[str] = []
        sig_idx: int | None = None
        entry_name = ""

        li = 0
        while li < len(lines):
            line = lines[li]
            if line.startswith("#pragma "):
                if line not in pragmas:
                    pragmas.append(line)
                li += 1
                continue
            if line in ("#include <metal_stdlib>", "#include <simd/simd.h>", "using namespace metal;"):
                li += 1
                continue
            fc_id = parse_fc_index(line)
            if fc_id is not None:
                if fc_id >= MAX_FC or li + 1 >= len(lines) or "is_function_constant_defined(" not in lines[li + 1]:
                    raise SystemExit(f"gen_metal_shaders_c: unexpected function_constant in {rel}")
                derived = lines[li + 1]
                prev = fc_pairs[fc_id]
                if prev is not None:
                    if prev != (line, derived):
                        raise SystemExit(f"gen_metal_shaders_c: conflicting function_constant({fc_id}) in {rel}")
                else:
                    fc_pairs[fc_id] = (line, derived)
                li += 2
                continue
            name = entry_name_from_sig(line)
            if name is not None:
                if sig_idx is not None:
                    raise SystemExit(f"gen_metal_shaders_c: multiple entry points in {rel}")
                sig_idx = len(filtered)
                entry_name = name
            filtered.append(line)
            li += 1

        if sig_idx is None:
            raise SystemExit(f"gen_metal_shaders_c: no entry point found in {rel}")
        if sig_idx + 1 >= len(filtered) or filtered[sig_idx + 1] != "{":
            raise SystemExit(f"gen_metal_shaders_c: expected '{{' after entry signature in {rel}")

        ns = f"zr_{entry_name}"
        if entry_name == "ps_replace":
            if not ps_seen:
                raise SystemExit(f"gen_metal_shaders_c: ps must precede ps_replace ({rel})")
            sig = filtered[sig_idx]
            for req in (
                "ps_replace_out",
                "ps_replace_in",
                "[[stage_in]]",
                "[[buffer(0)]]",
                "[[buffer(1)]]",
                "[[texture(0)]]",
                "[[sampler(0)]]",
                "[[position]]",
            ):
                if req not in sig:
                    raise SystemExit(f"gen_metal_shaders_c: ps_replace missing {req} in {rel}")
            sig_mappings: list[tuple[str, str]] = []
            units.append(f"// {rel}\nnamespace zr_ps_replace {{\n")
            blocks = parse_pre_entry_blocks(rel, filtered[:sig_idx])
            for b in blocks:
                if b.kind == "struct_block":
                    text = "".join(ln + "\n" for ln in filtered[b.start : b.end])
                    if b.name in ("ps_replace_out", "ps_replace_in"):
                        units.append(text)
                        sig_mappings.append((b.name, "zr_ps_replace"))
                    else:
                        if b.name not in ps_structs:
                            raise SystemExit(f"gen_metal_shaders_c: ps_replace unknown struct {b.name} in {rel}")
                        if ps_structs[b.name] != text:
                            raise SystemExit(f"gen_metal_shaders_c: ps_replace struct {b.name} diverges from ps in {rel}")
                elif b.kind == "constant_line":
                    raise SystemExit(f"gen_metal_shaders_c: unexpected global constant in {rel}: {b.sig}")
                else:
                    norm = normalize_ssa_ids(b.sig)
                    if norm not in ps_norm_sigs:
                        raise SystemExit(f"gen_metal_shaders_c: ps_replace helper diverges from ps in {rel}: {b.sig}")
            for conv in ps_converted_args:
                if not conv.read_only and not is_arg_dead_at_all_call_sites(filtered[sig_idx + 2 :], conv.func_name, conv.param_idx):
                    raise SystemExit(
                        f"gen_metal_shaders_c: ps_replace reads back converted arg {conv.param_idx} of {conv.func_name}"
                    )
            units.append("}\n")
            for sname in ps_struct_order:
                sig_mappings.append((sname, "zr_ps"))
            units.append(qualify_sig(sig, sig_mappings))
            units.append("\n{\n    using namespace zr_ps_replace;\n    using namespace zr_ps;\n")
            units.extend(ln + "\n" for ln in filtered[sig_idx + 2 :])
            continue

        units.append(f"// {rel}\nnamespace {ns} {{\n")
        mappings: list[tuple[str, str]] = []
        if entry_name == "ps":
            ps_seen = True
            blocks = parse_pre_entry_blocks(rel, filtered[:sig_idx])
            for b in blocks:
                if b.kind == "struct_block":
                    text = "".join(ln + "\n" for ln in filtered[b.start : b.end])
                    ps_structs[b.name] = text
                    ps_struct_order.append(b.name)
                    units.append(text)
                elif b.kind == "constant_line":
                    units.append(b.sig + "\n")
                else:
                    ps_norm_sigs.add(normalize_ssa_ids(b.sig))
                    if b.name in PS_HOT_INLINE_FUNCS:
                        units.append("static inline __attribute__((always_inline))\n")
                    else:
                        units.append("static\n")
                    body = filtered[b.start : b.end]
                    units.append(make_by_value_sig(b.name, b.sig, body, filtered, ps_converted_args))
                    units.append("\n")
                    body_text = "".join(ln + "\n" for ln in body).replace("fast::", "")
                    if b.name == "shapeFactors":
                        body_text = body_text.replace(
                            "if ((i.clip & 1073741824u) != 0u)",
                            "if (kClip && (i.clip & 1073741824u) != 0u)",
                            1,
                        )
                    units.append(body_text)
            for sname in ps_struct_order:
                mappings.append((sname, ns))
        else:
            for line in filtered[:sig_idx]:
                units.append(line + "\n")
                sname = struct_name_from_line(line)
                if sname is not None:
                    mappings.append((sname, ns))
        units.append("}\n")
        units.append(qualify_sig(filtered[sig_idx], mappings))
        units.append(f"\n{{\n    using namespace {ns};\n")
        units.extend(ln + "\n" for ln in filtered[sig_idx + 2 :])

    out: list[str] = []
    if pragmas:
        out.extend(p + "\n" for p in pragmas)
        out.append("\n")
    out.append("#include <metal_stdlib>\n#include <simd/simd.h>\n\nusing namespace metal;\n\n")
    any_fc = False
    for pair in fc_pairs:
        if pair is not None:
            any_fc = True
            out.append(pair[0] + "\n")
            out.append(pair[1] + "\n")
    if any_fc:
        out.append("\n")
    out.extend(units)
    return "".join(out)


def c_sym(name: str) -> str:
    return name.replace("-", "_")


def emit_embed_h() -> str:
    return """// GENERATED by tools/gen_metal_shaders_c.py. Do not edit.
#pragma once
#include <stddef.h>
#include <stdint.h>

uint64_t zr_mtl_shader_msl_ptr(void);
uint64_t zr_mtl_shader_msl_len(void);
uint64_t zr_mtl_shader_msl_copy(uint8_t *out, uint64_t out_cap);

uint64_t zr_mtl_shader_metallib_ptr(void);
uint64_t zr_mtl_shader_metallib_len(void);
uint64_t zr_mtl_shader_metallib_copy(uint8_t *out, uint64_t out_cap);

uint32_t zr_mtl_shader_builtin_count(void);
uint64_t zr_mtl_shader_builtin_name_len(uint32_t index);
uint64_t zr_mtl_shader_builtin_name_copy(uint32_t index, uint8_t *out, uint64_t out_cap);
uint64_t zr_mtl_shader_builtin_ptr(uint32_t index);
uint64_t zr_mtl_shader_builtin_len(uint32_t index);
uint64_t zr_mtl_shader_builtin_copy(uint32_t index, uint8_t *out, uint64_t out_cap);

uint64_t zr_mtl_shader_builtin_metallib_ptr(uint32_t index);
uint64_t zr_mtl_shader_builtin_metallib_len(uint32_t index);
uint64_t zr_mtl_shader_builtin_metallib_copy(uint32_t index, uint8_t *out, uint64_t out_cap);
"""


METALLIB_SDKS = (
    ("macosx", "metallib", b"apple-macosx"),
    ("iphoneos", "metallib/iphoneos", b"apple-ios"),
    ("iphonesimulator", "metallib/iphonesimulator", b"apple-ios"),
)


def emit_embed_metallib_decl(sym: str, filename: str) -> list[str]:
    return [
        "#if defined(__APPLE__)",
        f"static const uint8_t {sym}_start[] __attribute__((aligned(16))) = {{",
        "#if TARGET_OS_SIMULATOR",
        f'#embed "metallib/iphonesimulator/{filename}"',
        "#elif TARGET_OS_IOS",
        f'#embed "metallib/iphoneos/{filename}"',
        "#else",
        f'#embed "metallib/{filename}"',
        "#endif",
        "};",
        f"#define {sym}_end ({sym}_start + sizeof({sym}_start))",
        "#endif",
    ]


def emit_asm_metallib_incbin(filename: str) -> list[str]:
    return [
        "#if TARGET_OS_SIMULATOR",
        f'    ".incbin \\"metallib/iphonesimulator/{filename}\\"\\n"',
        "#elif TARGET_OS_IOS",
        f'    ".incbin \\"metallib/iphoneos/{filename}\\"\\n"',
        "#else",
        f'    ".incbin \\"metallib/{filename}\\"\\n"',
        "#endif",
    ]


def emit_embed_c() -> str:
    externs = [
        "extern const uint8_t zr_mtl_asset_zrowui_metal_start[];",
        "extern const uint8_t zr_mtl_asset_zrowui_metal_end[];",
        "#if defined(__APPLE__)",
        "extern const uint8_t zr_mtl_asset_zrowui_metallib_start[];",
        "extern const uint8_t zr_mtl_asset_zrowui_metallib_end[];",
        "#endif",
    ]
    msl_files = [
        ("zr_mtl_asset_zrowui_metal", "shaders/zrowui.metal", 16, False),
    ]
    ml_decls = emit_embed_metallib_decl("zr_mtl_asset_zrowui_metallib", "zrowui.metallib.bin")
    entries = []
    asm_lines = [
        "#if defined(__APPLE__)",
        '    ".section __TEXT,__const\\n"',
        '    ".p2align 4\\n"',
        '    ".globl _zr_mtl_asset_zrowui_metal_start\\n"',
        '    ".globl _zr_mtl_asset_zrowui_metal_end\\n"',
        '    "_zr_mtl_asset_zrowui_metal_start:\\n"',
        '    ".incbin \\"shaders/zrowui.metal\\"\\n"',
        '    "_zr_mtl_asset_zrowui_metal_end:\\n"',
        '    ".p2align 4\\n"',
        '    ".globl _zr_mtl_asset_zrowui_metallib_start\\n"',
        '    ".globl _zr_mtl_asset_zrowui_metallib_end\\n"',
        '    "_zr_mtl_asset_zrowui_metallib_start:\\n"',
        *emit_asm_metallib_incbin("zrowui.metallib.bin"),
        '    "_zr_mtl_asset_zrowui_metallib_end:\\n"',
    ]
    linux_asm = [
        "#else",
        '    ".pushsection .rodata,\\"a\\"\\n"',
        '    ".p2align 4\\n"',
        '    ".globl zr_mtl_asset_zrowui_metal_start\\n"',
        '    ".globl zr_mtl_asset_zrowui_metal_end\\n"',
        '    "zr_mtl_asset_zrowui_metal_start:\\n"',
        '    ".incbin \\"shaders/zrowui.metal\\"\\n"',
        '    "zr_mtl_asset_zrowui_metal_end:\\n"',
    ]

    for name in BUILTIN_EFFECTS:
        sym = f"zr_mtl_asset_fx_{c_sym(name)}"
        ml_sym = f"zr_mtl_asset_fx_{c_sym(name)}_metallib"
        msl_files.append((sym, f"shaders/builtin_effects/{name}.metal", 1, False))
        ml_decls.extend(emit_embed_metallib_decl(ml_sym, f"effect-{name}.metallib.bin"))
        externs.append(f"extern const uint8_t {sym}_start[];")
        externs.append(f"extern const uint8_t {sym}_end[];")
        externs.append("#if defined(__APPLE__)")
        externs.append(f"extern const uint8_t {ml_sym}_start[];")
        externs.append(f"extern const uint8_t {ml_sym}_end[];")
        externs.append("#endif")
        entries.append(
            f'    {{ "{name}", {len(name)}u, {sym}_start, {sym}_end,\n'
            f"#if defined(__APPLE__)\n"
            f"      {ml_sym}_start, {ml_sym}_end\n"
            f"#else\n"
            f"      NULL, NULL\n"
            f"#endif\n"
            f"    }},"
        )
        asm_lines.extend([
            f'    ".globl _{sym}_start\\n"',
            f'    ".globl _{sym}_end\\n"',
            f'    "_{sym}_start:\\n"',
            f'    ".incbin \\"shaders/builtin_effects/{name}.metal\\"\\n"',
            f'    "_{sym}_end:\\n"',
            f'    ".p2align 4\\n"',
            f'    ".globl _{ml_sym}_start\\n"',
            f'    ".globl _{ml_sym}_end\\n"',
            f'    "_{ml_sym}_start:\\n"',
            *emit_asm_metallib_incbin(f"effect-{name}.metallib.bin"),
            f'    "_{ml_sym}_end:\\n"',
        ])
        linux_asm.extend([
            f'    ".globl {sym}_start\\n"',
            f'    ".globl {sym}_end\\n"',
            f'    "{sym}_start:\\n"',
            f'    ".incbin \\"shaders/builtin_effects/{name}.metal\\"\\n"',
            f'    "{sym}_end:\\n"',
        ])
    linux_asm.append('    ".popsection\\n"')
    linux_asm.append("#endif")

    return (
        "// GENERATED by tools/gen_metal_shaders_c.py. Do not edit.\n"
        '#include "metal_shaders_embed.h"\n'
        "#include <string.h>\n"
        "#if defined(__APPLE__)\n"
        "#include <TargetConditionals.h>\n"
        "#endif\n\n"
        + declare(msl_files, "\n".join(externs))
        + "#ifdef __has_embed\n"
        + "\n".join(ml_decls)
        + "\n#endif\n"
        + "\n"
        "typedef struct {\n"
        "    const char *name;\n"
        "    uint32_t name_len;\n"
        "    const uint8_t *start;\n"
        "    const uint8_t *end;\n"
        "    const uint8_t *metallib_start;\n"
        "    const uint8_t *metallib_end;\n"
        "} zr_mtl_builtin_entry;\n\n"
        "static const zr_mtl_builtin_entry k_builtins[] = {\n"
        + "\n".join(entries)
        + "\n};\n\n"
        "static uint64_t copy_range(const uint8_t *start, const uint8_t *end, uint8_t *out, uint64_t cap) {\n"
        "    if (!start || !end || end <= start || !out || cap == 0) return 0;\n"
        "    uint64_t n = (uint64_t)(end - start);\n"
        "    if (cap < n) n = cap;\n"
        "    memcpy(out, start, (size_t)n);\n"
        "    return n;\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_msl_ptr(void) {\n"
        "    return (uint64_t)(uintptr_t)zr_mtl_asset_zrowui_metal_start;\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_msl_len(void) {\n"
        "    return (uint64_t)(zr_mtl_asset_zrowui_metal_end - zr_mtl_asset_zrowui_metal_start);\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_msl_copy(uint8_t *out, uint64_t out_cap) {\n"
        "    return copy_range(zr_mtl_asset_zrowui_metal_start, zr_mtl_asset_zrowui_metal_end, out, out_cap);\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_metallib_ptr(void) {\n"
        "#if defined(__APPLE__)\n"
        "    return (uint64_t)(uintptr_t)zr_mtl_asset_zrowui_metallib_start;\n"
        "#else\n"
        "    return 0;\n"
        "#endif\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_metallib_len(void) {\n"
        "#if defined(__APPLE__)\n"
        "    return (uint64_t)(zr_mtl_asset_zrowui_metallib_end - zr_mtl_asset_zrowui_metallib_start);\n"
        "#else\n"
        "    return 0;\n"
        "#endif\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_metallib_copy(uint8_t *out, uint64_t out_cap) {\n"
        "#if defined(__APPLE__)\n"
        "    return copy_range(zr_mtl_asset_zrowui_metallib_start, zr_mtl_asset_zrowui_metallib_end, out, out_cap);\n"
        "#else\n"
        "    (void)out; (void)out_cap;\n"
        "    return 0;\n"
        "#endif\n"
        "}\n\n"
        "uint32_t zr_mtl_shader_builtin_count(void) {\n"
        "    return (uint32_t)(sizeof(k_builtins) / sizeof(k_builtins[0]));\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_builtin_name_len(uint32_t index) {\n"
        "    if (index >= zr_mtl_shader_builtin_count()) return 0;\n"
        "    return (uint64_t)k_builtins[index].name_len;\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_builtin_name_copy(uint32_t index, uint8_t *out, uint64_t out_cap) {\n"
        "    if (index >= zr_mtl_shader_builtin_count() || !out || out_cap == 0) return 0;\n"
        "    uint64_t n = (uint64_t)k_builtins[index].name_len;\n"
        "    if (out_cap < n) n = out_cap;\n"
        "    memcpy(out, k_builtins[index].name, (size_t)n);\n"
        "    return n;\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_builtin_ptr(uint32_t index) {\n"
        "    if (index >= zr_mtl_shader_builtin_count()) return 0;\n"
        "    return (uint64_t)(uintptr_t)k_builtins[index].start;\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_builtin_len(uint32_t index) {\n"
        "    if (index >= zr_mtl_shader_builtin_count()) return 0;\n"
        "    return (uint64_t)(k_builtins[index].end - k_builtins[index].start);\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_builtin_copy(uint32_t index, uint8_t *out, uint64_t out_cap) {\n"
        "    if (index >= zr_mtl_shader_builtin_count()) return 0;\n"
        "    return copy_range(k_builtins[index].start, k_builtins[index].end, out, out_cap);\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_builtin_metallib_ptr(uint32_t index) {\n"
        "#if defined(__APPLE__)\n"
        "    if (index >= zr_mtl_shader_builtin_count()) return 0;\n"
        "    return (uint64_t)(uintptr_t)k_builtins[index].metallib_start;\n"
        "#else\n"
        "    (void)index;\n"
        "    return 0;\n"
        "#endif\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_builtin_metallib_len(uint32_t index) {\n"
        "#if defined(__APPLE__)\n"
        "    if (index >= zr_mtl_shader_builtin_count()) return 0;\n"
        "    return (uint64_t)(k_builtins[index].metallib_end - k_builtins[index].metallib_start);\n"
        "#else\n"
        "    (void)index;\n"
        "    return 0;\n"
        "#endif\n"
        "}\n\n"
        "uint64_t zr_mtl_shader_builtin_metallib_copy(uint32_t index, uint8_t *out, uint64_t out_cap) {\n"
        "#if defined(__APPLE__)\n"
        "    if (index >= zr_mtl_shader_builtin_count()) return 0;\n"
        "    return copy_range(k_builtins[index].metallib_start, k_builtins[index].metallib_end, out, out_cap);\n"
        "#else\n"
        "    (void)index; (void)out; (void)out_cap;\n"
        "    return 0;\n"
        "#endif\n"
        "}\n\n"
        "// The same bytes for a compiler without #embed (resolved via package.blood include_dirs: [\"c\"]).\n"
        "#ifndef __has_embed\n"
        "__asm__(\n"
        + "\n".join(asm_lines)
        + "\n"
        + "\n".join(linux_asm)
        + "\n);\n#endif\n"
    )


def check_metallib_container(lib_path: Path, msl_path: Path, sdk: str, target_prefix: bytes) -> None:
    import struct
    blob = lib_path.read_bytes()
    if len(blob) < 56 or blob[:8] != b"ZRMTLLB\x00":
        raise SystemExit(f"bad ZRMTLLB header: {lib_path}")
    ver, flags = struct.unpack_from("<II", blob, 8)
    lib_len = struct.unpack_from("<Q", blob, 48)[0]
    if ver != 1 or flags != 0 or lib_len != len(blob) - 56 or blob[56:60] != b"MTLB":
        raise SystemExit(f"corrupt ZRMTLLB container: {lib_path}")
    expected_sha = hashlib.sha256(msl_path.read_bytes()).digest()
    if blob[16:48] != expected_sha:
        raise SystemExit(f"stale metallib SHA-256 (does not match {msl_path.name}): {lib_path}")
    air = blob[56:]
    if sdk == "iphonesimulator":
        if b"-simulator" not in air or b"apple-ios" not in air:
            raise SystemExit(f"expected iphonesimulator AIR target in {lib_path}")
    elif sdk == "iphoneos":
        if b"apple-ios" not in air or b"-simulator" in air:
            raise SystemExit(f"expected iphoneos AIR target in {lib_path}")
    elif target_prefix not in air or b"apple-ios" in air:
        raise SystemExit(f"expected {sdk} AIR target in {lib_path}")


def embedded_digest(require_metallib: bool = True) -> str:
    """The build cache reads the .c file and not what it embeds, so the .c carries a digest of it."""
    h = hashlib.sha256()
    files: list[Path] = [OUT_ROOT / "shaders" / "zrowui.metal"]
    if require_metallib:
        for _sdk, rel_dir, _pref in METALLIB_SDKS:
            files.append(OUT_ROOT / rel_dir / "zrowui.metallib.bin")
    for name in BUILTIN_EFFECTS:
        files.append(OUT_ROOT / "shaders" / "builtin_effects" / f"{name}.metal")
        if require_metallib:
            for _sdk, rel_dir, _pref in METALLIB_SDKS:
                files.append(OUT_ROOT / rel_dir / f"effect-{name}.metallib.bin")
    for f in files:
        if not f.is_file():
            raise SystemExit(f"missing embedded shader file: {f}")
        rel = f.relative_to(OUT_ROOT).as_posix()
        h.update(rel.encode() + b"\0" + hashlib.sha256(f.read_bytes()).digest())
    return h.hexdigest()


def main() -> None:
    check_mode = "--check" in sys.argv[1:]
    embed_only = "--embed-only" in sys.argv[1:] or check_mode
    no_metallib = "--no-metallib" in sys.argv[1:]
    args = [a for a in sys.argv[1:] if a not in ("--embed-only", "--no-metallib", "--check")]
    shaders_dir = OUT_ROOT / "shaders"
    fx_dir = shaders_dir / "builtin_effects"
    if not check_mode:
        fx_dir.mkdir(parents=True, exist_ok=True)
    require_metallib = not no_metallib

    if embed_only:
        msl_path = shaders_dir / "zrowui.metal"
        if not msl_path.is_file():
            raise SystemExit(f"missing combined shader: {msl_path}")
        combined_len = len(msl_path.read_text(encoding="utf-8"))
        for name in BUILTIN_EFFECTS:
            if not (fx_dir / f"{name}.metal").is_file():
                raise SystemExit(f"missing builtin effect shader: {fx_dir / f'{name}.metal'}")
        if require_metallib:
            for sdk, rel_dir, pref in METALLIB_SDKS:
                base_lib = OUT_ROOT / rel_dir / "zrowui.metallib.bin"
                if not base_lib.is_file():
                    raise SystemExit(f"missing metallib binary: {base_lib} (pass --no-metallib to skip)")
                check_metallib_container(base_lib, msl_path, sdk, pref)
                for name in BUILTIN_EFFECTS:
                    fx_lib = OUT_ROOT / rel_dir / f"effect-{name}.metallib.bin"
                    if not fx_lib.is_file():
                        raise SystemExit(f"missing effect metallib binary: {fx_lib} (pass --no-metallib to skip)")
                    check_metallib_container(fx_lib, fx_dir / f"{name}.metal", sdk, pref)
    else:
        env_root = os.environ.get(DEFAULT_ZROWUI_ENV, "").strip()
        if args:
            native_root = Path(args[0])
        elif env_root:
            native_root = Path(env_root)
        else:
            raise SystemExit(
                f"missing zrowui native path: pass path argument or set {DEFAULT_ZROWUI_ENV}"
            )
        if not native_root.is_dir():
            raise SystemExit(f"zrowui native directory not found: {native_root}")
        combined = combine_metal(native_root, MSL_FILES)
        (shaders_dir / "zrowui.metal").write_text(combined, encoding="utf-8")
        combined_len = len(combined)

        for name in BUILTIN_EFFECTS:
            if name in REPO_BUILTIN_EFFECTS:
                continue
            src = native_root / "src" / "gpu" / "metal" / "builtin_effects" / f"{name}.metal"
            shutil.copyfile(src, fx_dir / f"{name}.metal")

    want_h = emit_embed_h()
    want_c = f"{emit_embed_c()}// Embedded files: {embedded_digest(require_metallib=require_metallib)}\n"
    if check_mode:
        if (OUT_ROOT / "metal_shaders_embed.h").read_text(encoding="utf-8") != want_h:
            raise SystemExit("stale metal_shaders_embed.h: run python3 tools/gen_metal_shaders_c.py --embed-only")
        if (OUT_ROOT / "metal_shaders_embed.c").read_text(encoding="utf-8") != want_c:
            raise SystemExit("stale metal_shaders_embed.c: run python3 tools/gen_metal_shaders_c.py --embed-only")
        print(f"ok: metal_shaders_embed.{{h,c}} and {len(METALLIB_SDKS)} SDK metallib sets verified")
        return
    (OUT_ROOT / "metal_shaders_embed.h").write_text(want_h, encoding="utf-8")
    (OUT_ROOT / "metal_shaders_embed.c").write_text(want_c, encoding="utf-8")

    print(
        f"generated zrowui.metal ({combined_len} bytes) + {len(BUILTIN_EFFECTS)} builtin effects "
        f"+ metal_shaders_embed.{{h,c}} in {OUT_ROOT}"
    )


if __name__ == "__main__":
    main()
