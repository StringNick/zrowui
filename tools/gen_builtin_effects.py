#!/usr/bin/env python3
"""The builtin effects for Vulkan, from the Metal text of pkg/gpu_metal/c/shaders/builtin_effects (the only source of them).

Their Metal is a small part of the language, so it is GLSL after a change of names: types, texture reads, and the uniform blocks, textures and
samplers as globals instead of parameters. glslang then makes pkg/gpu_vulkan/c/shaders/builtin_effects/NAME.frag.spv, and
tools/gen_hlsl_shaders_c.py makes the HLSL of Direct3D 12 from that.

  gen_builtin_effects.py GLSLANG     after a change of a .metal file; then gen_spv_shaders_c.py --keep and gen_hlsl_shaders_c.py SPIRV_CROSS
  gen_builtin_effects.py --check     every .spv is of the Metal text there is now
  gen_builtin_effects.py --glsl NAME prints the GLSL of one
"""

from __future__ import annotations

import hashlib
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
METAL_DIR = ROOT / "pkg" / "gpu_metal" / "c" / "shaders" / "builtin_effects"
SPV_DIR = ROOT / "pkg" / "gpu_vulkan" / "c" / "shaders" / "builtin_effects"
MANIFEST = SPV_DIR / "manifest.json"
NAMES = sorted(p.stem for p in METAL_DIR.glob("*.metal"))
# No backend draws the effects that read the content of their node (`paint_owner.blood`), so they are left out until one does.
DRAWN = [n for n in NAMES if "zr_content" not in (METAL_DIR / f"{n}.metal").read_text(encoding="utf-8")]

# Words of the Metal text that have another name in GLSL.
WORDS = {
    **{f"float{n}": f"vec{n}" for n in (2, 3, 4)},
    **{f"int{n}": f"ivec{n}" for n in (2, 3, 4)},
    **{f"uint{n}": f"uvec{n}" for n in (2, 3, 4)},
    **{f"bool{n}": f"bvec{n}" for n in (2, 3, 4)},
    "fabs": "abs",
    "fmod": "mod",  # the same for the positive numbers it is used with
    "dfdx": "dFdx",
    "dfdy": "dFdy",
    "rsqrt": "inversesqrt",
    "constant": "const",
    "INL": "",
    # words that GLSL keeps for itself
    "sample": "sample_",
    "input": "input_",
    "output": "output_",
    "buffer": "buffer_",
}


def closing(text: str, at: int, pair: str = "()") -> int:
    """The index of the bracket that closes the one at `at`."""
    depth = 0
    for i in range(at, len(text)):
        if text[i] == pair[0]:
            depth += 1
        elif text[i] == pair[1]:
            depth -= 1
            if depth == 0:
                return i
    raise ValueError("a bracket is not closed")


def split_args(text: str) -> list[str]:
    out, depth, start = [], 0, 0
    for i, c in enumerate(text):
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif c == "," and depth == 0:
            out.append(text[start:i])
            start = i + 1
    out.append(text[start:])
    return [a.strip() for a in out if a.strip()]


def to_glsl(name: str, metal: str) -> str:
    s = re.sub(r"//[^\n]*", "", metal)
    s = re.sub(r"^\s*(#pragma|#include|using namespace|#define INL)[^\n]*\n", "", s, flags=re.MULTILINE)
    s = re.sub(r"static inline\s*(__attribute__\(\(always_inline\)\))?", "", s)

    # A block gets one name in the whole text, where a function takes it: another function may have a parameter of that name.
    at = 0
    while m := re.compile(r"\b\w+\(").search(s, at):
        at, end = m.end(), closing(s, m.end() - 1)
        blocks_here = re.findall(r"constant (\w+)\s*& (\w+)", s[at:end])
        if not blocks_here:
            continue
        body_end = closing(s, s.index("{", end), "{}")
        part = s[at:body_end]
        for kind, instance in blocks_here:
            part = re.sub(rf"(?<!\.)\b{instance}\b", "fx0" if kind == "EffectBuiltins" else "fx1", part)
        s = s[:at] + part + s[body_end:]

    # The entry point says what is bound where.
    entry = re.search(r"\bfragment\s+(\w+)\s+(effect_\w+)\s*\(", s)
    if entry is None:
        raise ValueError(f"{name}: no fragment function")
    end = closing(s, entry.end() - 1)
    params = split_args(s[entry.end() : end])
    blocks: list[tuple[str, str, int]] = []
    textures: dict[str, int] = {}
    sampler_of: dict[int, str] = {}
    for p in params:
        if m := re.fullmatch(r"constant (\w+)\s*& (\w+) \[\[buffer\((\d+)\)\]\]", p):
            blocks.append((m[1], m[2], int(m[3])))
        elif m := re.fullmatch(r"texture2d<float> (\w+) \[\[texture\((\d+)\)\]\]", p):
            textures[m[1]] = int(m[2])
        elif m := re.fullmatch(r"sampler (\w+) \[\[sampler\((\d+)\)\]\]", p):
            sampler_of[int(m[2])] = m[1]
        elif not re.fullmatch(r"\w+ in \[\[stage_in\]\]", p):
            raise ValueError(f"{name}: a parameter that is not known: {p}")
    if set(textures.values()) != set(sampler_of):
        raise ValueError(f"{name}: a texture and its sampler have one number")
    bound = {b[1] for b in blocks} | set(textures) | set(sampler_of.values())
    s = s[: entry.start()] + "void main()" + s[end + 1 :]
    s = s.replace(f"{entry[1]} out = {{}};", "").replace("out.zr_color", "zr_color").replace("in.zr_local", "zr_local").replace("return out;", "")
    s = re.sub(r"struct effect_\w+_(out|in)\s*\{[^}]*\};", "", s)

    # A uniform block instead of a struct that a pointer names.
    for kind, instance, number in blocks:
        s, n = re.subn(rf"\bstruct {kind}\s*\{{", f"layout(set = 0, binding = {number}, std140) uniform {kind} {{", s)
        at = s.index(f"uniform {kind} {{")
        end = closing(s, s.index("{", at), "{}")
        s = s[: end + 1] + f" {instance}" + s[end + 1 :]
        if n != 1:
            raise ValueError(f"{name}: {kind} is not one struct")

    # Functions no longer take what is bound, and calls no longer give it.
    s = re.sub(r"\bthread const (\w+)& ", r"\1 ", s)
    s = re.sub(r"\bthread (\w+)& ", r"inout \1 ", s)
    changed = True
    while changed:
        changed = False
        for m in re.finditer(r"\b\w+\(", s):
            end = closing(s, m.end() - 1)
            args = split_args(s[m.end() : end])
            keep = [a for a in args if a not in bound and not re.fullmatch(r"(constant \w+& |texture2d<float> |sampler )\w+", a)]
            if len(keep) != len(args) and not s[: m.start()].endswith(".") and m[0] != "sample(":
                s = s[: m.end()] + ", ".join(keep) + s[end:]
                changed = True
                break
    for texture, number in textures.items():
        s = s.replace(f"{texture}.sample({sampler_of[number]}, ", f"texture({texture}, ")
    if ".sample(" in s:
        raise ValueError(f"{name}: a texture is read with a sampler that is not its own")

    s = s.replace("fast::", "").replace("precise::", "")
    s = re.sub(r"\bsaturate\(", "zr_saturate(", s)
    s = re.sub(r"\bif \((.*) & 1u\)", r"if ((\1 & 1u) != 0u)", s)  # a number is no condition
    s = re.sub(r"\b[A-Za-z]\w*\b", lambda m: WORDS.get(m[0], m[0]), s)
    samplers = "".join(f"layout(set = 1, binding = {n}) uniform sampler2D {t};\n" for t, n in sorted(textures.items(), key=lambda x: x[1]))
    saturate = "".join(f"{t} zr_saturate({t} v) {{ return clamp(v, {t}(0.0), {t}(1.0)); }}\n" for t in ("float", "vec2", "vec3", "vec4"))
    head = f"#version 450\nlayout(location = 0) in vec2 zr_local;\nlayout(location = 0) out vec4 zr_color;\n{samplers}{saturate}"
    return head + re.sub(r"\n\s*\n+", "\n", s)


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def main() -> int:
    if len(sys.argv) == 3 and sys.argv[1] == "--glsl":
        print(to_glsl(sys.argv[2], (METAL_DIR / f"{sys.argv[2]}.metal").read_text(encoding="utf-8")))
        return 0
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    if sys.argv[1] == "--check":
        have = json.loads(MANIFEST.read_text(encoding="utf-8"))
        stale = [n for n in DRAWN if have.get(n) != {
            "metal": digest((METAL_DIR / f"{n}.metal").read_bytes()), "spv": digest((SPV_DIR / f"{n}.frag.spv").read_bytes())}]
        if stale or set(have) != set(DRAWN):
            print("builtin effects of Vulkan and Direct3D 12 are older than their Metal text: " + ", ".join(stale) + ". Run tools/gen_builtin_effects.py")
            return 1
        return 0
    SPV_DIR.mkdir(parents=True, exist_ok=True)
    manifest = {}
    with tempfile.TemporaryDirectory() as tmp:
        for name in DRAWN:
            metal = (METAL_DIR / f"{name}.metal").read_bytes()
            text, spv = Path(tmp) / f"{name}.frag", SPV_DIR / f"{name}.frag.spv"
            text.write_text(to_glsl(name, metal.decode("utf-8")), encoding="utf-8")
            r = subprocess.run([sys.argv[1], "-V", "--target-env", "vulkan1.1", "-g0", "-o", str(spv), str(text)], capture_output=True, text=True)
            if r.returncode != 0:
                print(f"{name}:\n{r.stdout}{r.stderr}\n{text.read_text(encoding='utf-8')}")
                return 1
            manifest[name] = {"metal": digest(metal), "spv": digest(spv.read_bytes())}
    MANIFEST.write_text(json.dumps(manifest, indent=1) + "\n", encoding="utf-8")
    print(f"{len(manifest)} effects, {sum((SPV_DIR / f'{n}.frag.spv').stat().st_size for n in manifest)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
