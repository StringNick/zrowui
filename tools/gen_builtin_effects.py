#!/usr/bin/env python3
"""Generate Metal and Vulkan SPIR-V builtin effects from canonical GLSL sources.

Single source of truth: shaders/builtin_effects/*.glsl (plus effect_prelude.glsl and effect_main.glsl).
Forward pipeline:
  shaders/builtin_effects/<name>.glsl
    -> glslang -V --target-env vulkan1.1 -S frag (all 23 SPIR-V modules)
    -> spirv-cross --msl --msl-version 20300 --msl-decoration-binding
         -> pkg/gpu_metal/c/shaders/builtin_effects/<name>.metal (all 23)
    -> pkg/gpu_vulkan/c/shaders/builtin_effects/<name>.frag.spv (DRAWN only)
    -> pkg/gpu_vulkan/c/shaders/builtin_effects/manifest.json (SHA-256 digests)

Usage:
  gen_builtin_effects.py GLSLANG SPIRV_CROSS   regenerate Metal, DRAWN SPIR-V, and manifest.json
  gen_builtin_effects.py --check                verify all files match manifest.json (no external tools)
  gen_builtin_effects.py --glsl NAME            print assembled GLSL for one builtin effect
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
GLSL_DIR = ROOT / "shaders" / "builtin_effects"
METAL_DIR = ROOT / "pkg" / "gpu_metal" / "c" / "shaders" / "builtin_effects"
SPV_DIR = ROOT / "pkg" / "gpu_vulkan" / "c" / "shaders" / "builtin_effects"
MANIFEST = SPV_DIR / "manifest.json"
PRELUDE_PATH = GLSL_DIR / "effect_prelude.glsl"
MAIN_PATH = GLSL_DIR / "effect_main.glsl"
WRAPPER_STEMS = {"effect_prelude", "effect_main"}

# Fixed Vulkan descriptor set 1 bindings and coordinate helper functions.
INPUTS: dict[str, tuple[int, str, str]] = {
    "backdrop": (
        0,
        "zr_backdrop",
        "vec4 zr_backdrop_at(vec2 p) {\n    return texture(zr_backdrop, (zr_origin + (p - zr_layer.xy) * zr_scale) / zr_target);\n}",
    ),
    "content": (
        1,
        "zr_content",
        "vec4 zr_content_at(vec2 p) {\n    return texture(zr_content, (p - zr_layer.xy) / zr_layer.zw);\n}",
    ),
    "backdropBlur": (
        2,
        "zr_backdropBlur",
        "vec4 zr_backdrop_blur_at(vec2 p) {\n    return texture(zr_backdropBlur, (p - zr_layer.xy) / max(zr_layer.zw, vec2(1.0)));\n}",
    ),
    "contentBlur": (
        3,
        "zr_contentBlur",
        "vec4 zr_content_blur_at(vec2 p) {\n    return texture(zr_contentBlur, (p - zr_layer.xy) / zr_layer.zw);\n}",
    ),
    "image0": (
        4,
        "zr_image0",
        "vec4 zr_image0_at(vec2 uv) {\n    return texture(zr_image0, clamp(uv, vec2(0.0), vec2(1.0)));\n}",
    ),
    "image1": (
        5,
        "zr_image1",
        "vec4 zr_image1_at(vec2 uv) {\n    return texture(zr_image1, clamp(uv, vec2(0.0), vec2(1.0)));\n}",
    ),
}
HELPER_ORDER = ("backdrop", "content", "backdropBlur", "contentBlur", "image0", "image1")

PRAGMA_RE = re.compile(r"^\s*#\s*pragma\s+zrowui\s+(\S+)(?:\s+(\S+))?\s*$")
FORBIDDEN_RE = re.compile(r"^\s*#\s*(version|extension|include)\b")


def parse_source(name: str, text: str) -> tuple[list[str], str]:
    """Extract `#pragma zrowui input <kind>` directives and blank their lines to preserve line numbers."""
    inputs: list[str] = []
    out_lines: list[str] = []
    for lineno, line in enumerate(text.splitlines(), 1):
        if re.match(r"^\s*#\s*pragma\b", line):
            m = PRAGMA_RE.match(line)
            if m is None or m[1] != "input" or m[2] is None:
                raise ValueError(f"{name}:{lineno}: only `#pragma zrowui input <kind>` is allowed")
            kind = m[2]
            if kind not in INPUTS:
                raise ValueError(f"{name}:{lineno}: unknown input `{kind}` ({', '.join(HELPER_ORDER)})")
            if kind in inputs:
                raise ValueError(f"{name}:{lineno}: duplicate input `{kind}`")
            inputs.append(kind)
            out_lines.append("")
            continue
        if FORBIDDEN_RE.match(line):
            raise ValueError(f"{name}:{lineno}: `{line.strip()}` is supplied by the wrapper, not the effect source")
        out_lines.append(line)
    if "contentBlur" in inputs and "content" not in inputs:
        raise ValueError(f"{name}: input `contentBlur` requires `#pragma zrowui input content`")
    return inputs, "\n".join(out_lines)


def _ancestor_symlink_error(directory: Path, label: str) -> str | None:
    """Reject any symlink component on the path between `ROOT` and `directory`."""
    try:
        rel = directory.relative_to(ROOT)
    except ValueError:
        return None
    cur = ROOT
    for part in rel.parts:
        cur = cur / part
        if cur.is_symlink():
            return f"symlink directory rejected: {cur.relative_to(ROOT)} (for {label})"
    return None


def _validate_dir(
    directory: Path,
    label: str,
    *,
    allow_missing: bool = False,
    ignore: frozenset[str] = frozenset(),
) -> tuple[set[str], list[str]]:
    """Return regular non-ignored filenames and any symlink, directory, or non-regular entry errors."""
    anc_err = _ancestor_symlink_error(directory, label)
    if anc_err is not None:
        return set(), [anc_err]
    if directory.is_symlink():
        return set(), [f"symlink directory rejected: {label}"]
    if not directory.exists():
        return (set(), []) if allow_missing else (set(), [f"missing directory: {label}"])
    if not directory.is_dir():
        return set(), [f"not a directory: {label}"]
    files: set[str] = set()
    errors: list[str] = []
    for entry in sorted(directory.iterdir()):
        if entry.is_symlink():
            errors.append(f"symlink rejected in {label}: {entry.name}")
        elif entry.is_dir():
            errors.append(f"unexpected directory in {label}: {entry.name}")
        elif not entry.is_file():
            errors.append(f"non-regular entry in {label}: {entry.name}")
        elif entry.name not in ignore:
            files.add(entry.name)
    return files, errors


def _list_names() -> list[str]:
    if _ancestor_symlink_error(GLSL_DIR, "shaders/builtin_effects") is not None:
        return []
    if GLSL_DIR.is_symlink() or not GLSL_DIR.is_dir():
        return []
    return sorted(
        p.stem
        for p in GLSL_DIR.iterdir()
        if not p.is_symlink() and p.is_file() and p.suffix == ".glsl" and p.stem not in WRAPPER_STEMS
    )


def _is_drawn(name: str) -> bool:
    inputs, _ = parse_source(name, (GLSL_DIR / f"{name}.glsl").read_text(encoding="utf-8"))
    return "content" not in inputs and "contentBlur" not in inputs


NAMES = _list_names()
# No backend draws the effects that read the content of their node (`paint_owner.blood`), so they are left out until one does.
DRAWN = [n for n in NAMES if _is_drawn(n)]


def assemble_glsl(name: str) -> str:
    """Assemble the complete Vulkan-dialect GLSL 4.50 fragment shader for `name`."""
    _, dir_errors = _validate_dir(GLSL_DIR, "shaders/builtin_effects")
    if dir_errors:
        raise ValueError("; ".join(dir_errors))
    names = _list_names()
    if name not in names:
        raise ValueError(f"unknown builtin effect: {name}")
    prelude = PRELUDE_PATH.read_text(encoding="utf-8").rstrip()
    tail = MAIN_PATH.read_text(encoding="utf-8").rstrip()
    inputs, body = parse_source(name, (GLSL_DIR / f"{name}.glsl").read_text(encoding="utf-8"))
    samplers = "\n".join(
        f"layout(set = 1, binding = {INPUTS[k][0]}) uniform sampler2D {INPUTS[k][1]};"
        for k in inputs
    )
    helpers = "\n".join(INPUTS[k][2] for k in HELPER_ORDER if k in inputs)
    return "\n".join(["#version 450", prelude, samplers, helpers, body.rstrip(), tail, ""])


def digest(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def check_manifest() -> int:
    glsl_files, glsl_errors = _validate_dir(GLSL_DIR, "shaders/builtin_effects")
    metal_files, metal_errors = _validate_dir(METAL_DIR, "pkg/gpu_metal/c/shaders/builtin_effects")
    spv_files, spv_errors = _validate_dir(
        SPV_DIR,
        "pkg/gpu_vulkan/c/shaders/builtin_effects",
        ignore=frozenset({"manifest.json"}),
    )
    dir_errors = glsl_errors + metal_errors + spv_errors
    if dir_errors:
        print(
            "builtin effects out of date:\n  - "
            + "\n  - ".join(dir_errors)
            + "\nRun: python3 tools/gen_builtin_effects.py GLSLANG SPIRV_CROSS"
        )
        return 1

    if not MANIFEST.is_file():
        print(f"missing manifest: {MANIFEST}")
        return 1
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    errors: list[str] = []
    names = _list_names()
    drawn = [n for n in names if _is_drawn(n)]

    want_glsl_files = {f"{n}.glsl" for n in names} | {"effect_prelude.glsl", "effect_main.glsl"}
    if glsl_files != want_glsl_files:
        extra = sorted(glsl_files - want_glsl_files)
        missing = sorted(want_glsl_files - glsl_files)
        if extra:
            errors.append("stray files in shaders/builtin_effects: " + ", ".join(extra))
        if missing:
            errors.append("missing files in shaders/builtin_effects: " + ", ".join(missing))

    want_metal_files = {f"{n}.metal" for n in names}
    if metal_files != want_metal_files:
        extra = sorted(metal_files - want_metal_files)
        missing = sorted(want_metal_files - metal_files)
        if extra:
            errors.append("stray files in pkg/gpu_metal/c/shaders/builtin_effects: " + ", ".join(extra))
        if missing:
            errors.append("missing files in pkg/gpu_metal/c/shaders/builtin_effects: " + ", ".join(missing))

    want_spv_files = {f"{n}.frag.spv" for n in drawn}
    if spv_files != want_spv_files:
        extra = sorted(spv_files - want_spv_files)
        missing = sorted(want_spv_files - spv_files)
        if extra:
            errors.append("stray files in pkg/gpu_vulkan/c/shaders/builtin_effects: " + ", ".join(extra))
        if missing:
            errors.append("missing files in pkg/gpu_vulkan/c/shaders/builtin_effects: " + ", ".join(missing))

    if PRELUDE_PATH.name in glsl_files and manifest.get("prelude") != digest(PRELUDE_PATH.read_bytes()):
        errors.append("effect_prelude.glsl digest mismatch")
    if MAIN_PATH.name in glsl_files and manifest.get("main") != digest(MAIN_PATH.read_bytes()):
        errors.append("effect_main.glsl digest mismatch")

    entries = manifest.get("effects")
    if not isinstance(entries, dict):
        errors.append("manifest.json missing `effects` object")
        entries = {}
    if set(entries) != set(names):
        extra = sorted(set(entries) - set(names))
        missing = sorted(set(names) - set(entries))
        if extra:
            errors.append("extra manifest entries: " + ", ".join(extra))
        if missing:
            errors.append("missing manifest entries: " + ", ".join(missing))

    for name in names:
        if name not in entries:
            continue
        entry = entries[name]
        if not isinstance(entry, dict):
            errors.append(f"invalid manifest entry: {name} (expected object)")
            continue
        if f"{name}.glsl" not in glsl_files or f"{name}.metal" not in metal_files:
            continue
        if name in drawn and f"{name}.frag.spv" not in spv_files:
            continue
        want: dict[str, str] = {
            "glsl": digest((GLSL_DIR / f"{name}.glsl").read_bytes()),
            "metal": digest((METAL_DIR / f"{name}.metal").read_bytes()),
        }
        if name in drawn:
            want["spv"] = digest((SPV_DIR / f"{name}.frag.spv").read_bytes())
        if entry != want:
            errors.append(f"stale effect: {name}")

    if errors:
        print(
            "builtin effects out of date:\n  - "
            + "\n  - ".join(errors)
            + "\nRun: python3 tools/gen_builtin_effects.py GLSLANG SPIRV_CROSS"
        )
        return 1
    print(f"ok: {len(names)} builtin effects ({len(drawn)} drawn) match {MANIFEST.relative_to(ROOT)}")
    return 0


def generate(glslang: str, spirv_cross: str) -> int:
    _, glsl_errors = _validate_dir(GLSL_DIR, "shaders/builtin_effects")
    _, metal_errors = _validate_dir(METAL_DIR, "pkg/gpu_metal/c/shaders/builtin_effects", allow_missing=True)
    _, spv_errors = _validate_dir(
        SPV_DIR,
        "pkg/gpu_vulkan/c/shaders/builtin_effects",
        allow_missing=True,
        ignore=frozenset({"manifest.json"}),
    )
    dir_errors = glsl_errors + metal_errors + spv_errors
    if dir_errors:
        print("refusing to generate:\n  - " + "\n  - ".join(dir_errors))
        return 1
    names = _list_names()
    drawn = [n for n in names if _is_drawn(n)]
    if not names:
        print(f"no builtin effect GLSL sources found in {GLSL_DIR}")
        return 1
    if not PRELUDE_PATH.is_file() or not MAIN_PATH.is_file():
        print(f"missing wrapper files in {GLSL_DIR}")
        return 1
    glslang_path = Path(glslang).resolve()
    spirv_cross_path = Path(spirv_cross).resolve()
    if not glslang_path.is_file():
        print(f"glslang not found: {glslang_path}")
        return 1
    if not spirv_cross_path.is_file():
        print(f"spirv-cross not found: {spirv_cross_path}")
        return 1
    glslang_bin = str(glslang_path)
    spirv_cross_bin = str(spirv_cross_path)
    METAL_DIR.mkdir(parents=True, exist_ok=True)
    SPV_DIR.mkdir(parents=True, exist_ok=True)

    effects_manifest: dict[str, dict[str, str]] = {}
    total_spv = 0
    with tempfile.TemporaryDirectory(prefix="zr-builtin-fx-") as tmp:
        tmp_dir = Path(tmp)
        for name in names:
            ident = name.replace("-", "_")
            glsl_src = assemble_glsl(name)
            frag_path = tmp_dir / f"{name}.frag"
            spv_path = tmp_dir / f"{name}.frag.spv"
            metal_path = METAL_DIR / f"{name}.metal"
            frag_path.write_text(glsl_src, encoding="utf-8")

            r = subprocess.run(
                [glslang_bin, "-V", "--target-env", "vulkan1.1", "-S", "frag", "-o", str(spv_path), str(frag_path)],
                capture_output=True,
                text=True,
            )
            if r.returncode != 0:
                print(f"glslang failed for {name}:\n{r.stdout}{r.stderr}\n{glsl_src}")
                return 1

            r = subprocess.run(
                [
                    spirv_cross_bin,
                    "--msl",
                    "--msl-version",
                    "20300",
                    "--msl-decoration-binding",
                    "--rename-entry-point",
                    "main",
                    f"effect_{ident}",
                    "frag",
                    "--output",
                    str(metal_path),
                    str(spv_path),
                ],
                capture_output=True,
                text=True,
            )
            if r.returncode != 0:
                print(f"spirv-cross failed for {name}:\n{r.stdout}{r.stderr}")
                return 1

            # Normalize spirv-cross trailing whitespace and EOF blank lines so `git diff --check` stays clean.
            metal_text = "\n".join(line.rstrip() for line in metal_path.read_text(encoding="utf-8").splitlines()).rstrip() + "\n"
            metal_path.write_text(metal_text, encoding="utf-8")

            spv_bytes = spv_path.read_bytes()
            entry: dict[str, str] = {
                "glsl": digest((GLSL_DIR / f"{name}.glsl").read_bytes()),
                "metal": digest(metal_path.read_bytes()),
            }
            if name in drawn:
                (SPV_DIR / f"{name}.frag.spv").write_bytes(spv_bytes)
                entry["spv"] = digest(spv_bytes)
                total_spv += len(spv_bytes)
            effects_manifest[name] = entry

    manifest = {
        "prelude": digest(PRELUDE_PATH.read_bytes()),
        "main": digest(MAIN_PATH.read_bytes()),
        "effects": effects_manifest,
    }
    MANIFEST.write_text(json.dumps(manifest, indent=1) + "\n", encoding="utf-8")
    print(f"generated {len(names)} Metal effects and {len(drawn)} Vulkan SPIR-V effects ({total_spv} bytes)")
    return 0


def main() -> int:
    if len(sys.argv) == 3 and sys.argv[1] == "--glsl":
        print(assemble_glsl(sys.argv[2]), end="")
        return 0
    if len(sys.argv) == 2 and sys.argv[1] == "--check":
        return check_manifest()
    if len(sys.argv) == 3 and not sys.argv[1].startswith("--"):
        return generate(sys.argv[1], sys.argv[2])
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
