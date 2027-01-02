#!/usr/bin/env python3
"""Compile canonical core UI GLSL shaders in shaders/core/ into Vulkan SPIR-V and Metal MSL.

  python3 tools/gen_core_shaders.py                        compile shaders/core/*.{vert,frag,comp} -> pkg/gpu_vulkan/c/shaders/*.spv,
                                                           pkg/gpu_metal/c/shaders/zrowui.metal, and shaders/core/manifest.json
  python3 tools/gen_core_shaders.py --update-render-plain  same, after recompiling render_plain.frag.spv with glslc -O + spirv-opt + spirv-val
  python3 tools/gen_core_shaders.py --check                verify manifest.json digests with zero external tools (CI mode)

render_plain.frag.spv is retained unmodified (built with glslc -O + spirv-opt --strip-debug; glslang emits a larger
module that would invalidate pkg/gpu_d3d12/c/d3d12_dxbc.c and tools/gen_hlsl_shaders_c.py --check).
"""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from gen_metal_shaders_c import MSL_FILES, combine_metal

SHADERS_DIR = REPO_ROOT / "shaders" / "core"
SPV_DIR = REPO_ROOT / "pkg" / "gpu_vulkan" / "c" / "shaders"
METAL_OUT = REPO_ROOT / "pkg" / "gpu_metal" / "c" / "shaders" / "zrowui.metal"
MANIFEST_PATH = SHADERS_DIR / "manifest.json"

TARGET_ENV = "vulkan1.1"
MSL_VERSION = "20300"
SPIRV_MAGIC = 0x07230203
KCLIP_GUARD = "if (kClip && (i.clip & 1073741824u) != 0u)"

# Order matches tools/gen_metal_shaders_c.py MSL_FILES (with effect_probe.frag excluded from MSL).
SOURCES: list[tuple[str, str]] = [
    ("render.vert", "vs"),
    ("render.frag", "ps"),
    ("render_core.frag", "ps_core"),
    ("render_replace.frag", "ps_replace"),
    ("halve.comp", "halve"),
    ("fx6a_down.comp", "fx6a_down"),
    ("fx6a_gaussian.comp", "fx6a_gaussian"),
    ("fx6a.vert", "fx6a_vs"),
    ("fx6a_copy.frag", "fx6a_copy"),
    ("effect.vert", "effect_vs"),
    ("effect_probe.frag", "effect_probe"),
]

METAL_SKIP = {"effect_probe.frag"}

INCLUDES: list[str] = [
    "effect_main.glsl",
    "effect_prelude.glsl",
    "inst.gen.glsl",
    "render_common.glsl",
    "render_frag.glsl",
]

# Pinned fallback matching pkg/gpu_vulkan/shader_size_tests.blood when manifest.json is absent.
PREBUILT_SPV: dict[str, dict[str, str]] = {
    "render_plain.frag.spv": {
        "source": "render_plain.frag",
        "source_sha256": "4acaba10985c68b83241ba2ee27f8990aa9db7c999b1a45641f5b2ba7584b844",
        "spv_sha256": "a287a67e472ce77eecce4fa180638a498af6a7a018a085f88afe615b1b56ccec",
        "tool": "glslc --target-env=vulkan1.1 -O -fshader-stage=frag && spirv-opt --strip-debug (retained unmodified for gen_hlsl_shaders_c.py --check)",
    }
}

EXPECTED_INPUTS: set[str] = {s for s, _ in SOURCES} | set(INCLUDES) | {v["source"] for v in PREBUILT_SPV.values()}
EXPECTED_SPV: set[str] = {f"{s}.spv" for s, _ in SOURCES}
EXPECTED_METAL_REL = METAL_OUT.relative_to(REPO_ROOT).as_posix()


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def stage_of(filename: str) -> str:
    ext = filename.rsplit(".", 1)[-1]
    if ext in ("vert", "frag", "comp"):
        return ext
    raise SystemExit(f"gen_core_shaders: unsupported shader extension: {filename}")


def verify_spv_bytes(data: bytes, label: str) -> None:
    if not data:
        raise SystemExit(f"gen_core_shaders: empty SPIR-V module: {label}")
    if len(data) % 4 != 0:
        raise SystemExit(f"gen_core_shaders: unaligned SPIR-V module ({len(data)} bytes): {label}")
    magic = struct.unpack_from("<I", data, 0)[0]
    if magic != SPIRV_MAGIC:
        raise SystemExit(f"gen_core_shaders: bad SPIR-V magic 0x{magic:08x}: {label}")


def find_tool(env_var: str, name: str) -> str:
    explicit = os.environ.get(env_var, "").strip()
    if explicit:
        p = Path(explicit)
        if p.is_file() and os.access(p, os.X_OK):
            return str(p.resolve())
        raise SystemExit(f"gen_core_shaders: {env_var}={explicit} is not executable")
    prefix = os.environ.get("ZROWUI_SHADER_TOOLS", "").strip()
    candidates = []
    if prefix:
        candidates.append(Path(prefix) / "bin" / name)
    candidates.append(Path.home() / ".cache" / "zrowui" / "shader-tools" / "bin" / name)
    which = shutil.which(name)
    if which:
        candidates.append(Path(which))
    for c in candidates:
        if c.is_file() and os.access(c, os.X_OK):
            return str(c.resolve())
    raise SystemExit(f"gen_core_shaders: could not find {name} (set {env_var} or install under ~/.cache/zrowui/shader-tools/bin)")


def tool_banner(tool: str, flag: str) -> str:
    res = subprocess.run([tool, flag], capture_output=True, text=True, check=False)
    if res.returncode != 0:
        return "unknown"
    text = (res.stdout or res.stderr).strip()
    return text.splitlines()[0].strip() if text else "unknown"


def load_existing_manifest() -> dict[str, object] | None:
    if not MANIFEST_PATH.is_file():
        return None
    try:
        data = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        raise SystemExit(f"gen_core_shaders: invalid JSON in {MANIFEST_PATH}: {exc}") from exc
    if not isinstance(data, dict):
        raise SystemExit(f"gen_core_shaders: expected object at top level of {MANIFEST_PATH}")
    return data


def expected_prebuilt_pair(
    spv_name: str,
    meta: dict[str, str],
    existing_manifest: dict[str, object] | None,
) -> tuple[str, str, str]:
    if existing_manifest is None:
        return meta["source_sha256"], meta["spv_sha256"], "pinned defaults"
    prev_inputs = existing_manifest.get("inputs")
    prev_prebuilt = existing_manifest.get("prebuilt_spv")
    if not isinstance(prev_inputs, dict) or not isinstance(prev_prebuilt, dict):
        raise SystemExit(f"gen_core_shaders: {MANIFEST_PATH} is missing inputs/prebuilt_spv objects")
    entry = prev_prebuilt.get(spv_name)
    if not isinstance(entry, dict):
        raise SystemExit(f"gen_core_shaders: {MANIFEST_PATH} is missing prebuilt_spv.{spv_name}")
    recorded_source = entry.get("source")
    if recorded_source is not None and recorded_source != meta["source"]:
        raise SystemExit(
            f"gen_core_shaders: {MANIFEST_PATH} prebuilt_spv.{spv_name}.source "
            f"({recorded_source!r}) != {meta['source']!r}"
        )
    entry_src_sha = entry.get("source_sha256")
    input_src_sha = prev_inputs.get(meta["source"])
    if entry_src_sha is not None and input_src_sha is not None and entry_src_sha != input_src_sha:
        raise SystemExit(
            f"gen_core_shaders: {MANIFEST_PATH} disagrees on {meta['source']} digest "
            f"(prebuilt_spv={entry_src_sha}, inputs={input_src_sha})"
        )
    prev_src_sha = entry_src_sha if entry_src_sha is not None else input_src_sha
    prev_spv_sha = entry.get("sha256")
    if not isinstance(prev_src_sha, str) or not prev_src_sha or not isinstance(prev_spv_sha, str) or not prev_spv_sha:
        raise SystemExit(f"gen_core_shaders: {MANIFEST_PATH} is missing recorded digests for {spv_name}")
    return prev_src_sha, prev_spv_sha, "shaders/core/manifest.json"


def validate_prebuilt(
    glslang: str,
    tmp_out_dir: Path,
    existing_manifest: dict[str, object] | None,
    update_render_plain: bool,
) -> dict[str, dict[str, str]]:
    prebuilt_manifest: dict[str, dict[str, str]] = {}
    for spv_name, meta in sorted(PREBUILT_SPV.items()):
        src = meta["source"]
        src_path = SHADERS_DIR / src
        spv_path = SPV_DIR / spv_name
        if not src_path.is_file() or src_path.is_symlink():
            raise SystemExit(f"gen_core_shaders: missing or symlinked source {src_path}")
        if not spv_path.is_file() or spv_path.is_symlink():
            raise SystemExit(f"gen_core_shaders: missing or symlinked prebuilt {spv_path}")

        spv_bytes = spv_path.read_bytes()
        verify_spv_bytes(spv_bytes, spv_name)
        cur_src_sha = sha256_file(src_path)
        cur_spv_sha = sha256_bytes(spv_bytes)
        prev_src_sha, prev_spv_sha, origin = expected_prebuilt_pair(spv_name, meta, existing_manifest)

        if not update_render_plain:
            if cur_src_sha != prev_src_sha:
                raise SystemExit(
                    f"gen_core_shaders: shaders/core/{src} changed ({cur_src_sha} != {prev_src_sha} in {origin}), "
                    f"refusing to certify stale prebuilt pkg/gpu_vulkan/c/shaders/{spv_name}.\n"
                    f"Recompile pkg/gpu_vulkan/c/shaders/{spv_name} using the commands in shaders/core/{src}, "
                    f"then rerun with --update-render-plain (and run gen_spv_shaders_c.py --keep, gen_hlsl_shaders_c.py, "
                    f"tools/windows/dxbc.c, and update pkg/gpu_vulkan/shader_size_tests.blood)."
                )
            if cur_spv_sha != prev_spv_sha:
                raise SystemExit(
                    f"gen_core_shaders: prebuilt pkg/gpu_vulkan/c/shaders/{spv_name} changed "
                    f"({cur_spv_sha} != {prev_spv_sha} in {origin}) without --update-render-plain."
                )
        elif cur_src_sha == prev_src_sha or cur_spv_sha == prev_spv_sha:
            raise SystemExit(
                f"gen_core_shaders: --update-render-plain requires both shaders/core/{src} and "
                f"pkg/gpu_vulkan/c/shaders/{spv_name} SHA-256 digests to change relative to {origin} "
                f"(source changed={cur_src_sha != prev_src_sha}, spv changed={cur_spv_sha != prev_spv_sha})."
            )

        tmp_spv = tmp_out_dir / f"{src}.syntax.spv"
        cmd = [glslang, "-V", "--target-env", TARGET_ENV, "-S", stage_of(src), "-o", str(tmp_spv), src]
        res = subprocess.run(cmd, cwd=SHADERS_DIR, capture_output=True, text=True, check=False)
        if res.returncode != 0:
            raise SystemExit(f"gen_core_shaders: glslang syntax check failed for {src}:\n{res.stdout}{res.stderr}")
        verify_spv_bytes(tmp_spv.read_bytes(), f"{src} (syntax check)")

        prebuilt_manifest[spv_name] = {
            "source": src,
            "source_sha256": cur_src_sha,
            "sha256": cur_spv_sha,
            "tool": meta["tool"],
        }
    return prebuilt_manifest


def check_manifest() -> int:
    if not MANIFEST_PATH.is_file():
        raise SystemExit(f"gen_core_shaders: missing {MANIFEST_PATH}")
    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))

    inputs: dict[str, str] = manifest.get("inputs", {})
    spv: dict[str, str] = manifest.get("spv", {})
    prebuilt: dict[str, dict[str, str]] = manifest.get("prebuilt_spv", {})
    metal: dict[str, str] = manifest.get("metal", {})

    if set(inputs.keys()) != EXPECTED_INPUTS:
        raise SystemExit(f"gen_core_shaders: manifest inputs mismatch: {sorted(set(inputs.keys()) ^ EXPECTED_INPUTS)}")
    if set(spv.keys()) != EXPECTED_SPV:
        raise SystemExit(f"gen_core_shaders: manifest spv mismatch: {sorted(set(spv.keys()) ^ EXPECTED_SPV)}")
    if set(prebuilt.keys()) != set(PREBUILT_SPV.keys()):
        raise SystemExit(f"gen_core_shaders: manifest prebuilt_spv mismatch: {sorted(set(prebuilt.keys()) ^ set(PREBUILT_SPV.keys()))}")
    if set(metal.keys()) != {EXPECTED_METAL_REL}:
        raise SystemExit(f"gen_core_shaders: manifest metal keys mismatch: {sorted(metal.keys())}")

    actual_inputs = set()
    for entry in SHADERS_DIR.iterdir():
        if entry.is_symlink():
            raise SystemExit(f"gen_core_shaders: unexpected symlink in shaders/core/: {entry.name}")
        if entry.name == "manifest.json":
            continue
        if not entry.is_file():
            raise SystemExit(f"gen_core_shaders: unexpected non-file in shaders/core/: {entry.name}")
        actual_inputs.add(entry.name)
    if actual_inputs != EXPECTED_INPUTS:
        extra = sorted(actual_inputs - EXPECTED_INPUTS)
        missing = sorted(EXPECTED_INPUTS - actual_inputs)
        raise SystemExit(f"gen_core_shaders: shaders/core/ file set mismatch (missing={missing}, extra={extra})")

    for name in sorted(EXPECTED_INPUTS):
        got = sha256_file(SHADERS_DIR / name)
        if got != inputs[name]:
            raise SystemExit(f"gen_core_shaders: SHA-256 mismatch for shaders/core/{name} ({got} != {inputs[name]})")

    actual_spv_files = set()
    for entry in SPV_DIR.iterdir():
        if entry.is_symlink():
            raise SystemExit(f"gen_core_shaders: unexpected symlink in pkg/gpu_vulkan/c/shaders/: {entry.name}")
        if entry.is_dir():
            continue
        actual_spv_files.add(entry.name)
    expected_top_spv = EXPECTED_SPV | set(PREBUILT_SPV.keys())
    if actual_spv_files != expected_top_spv:
        extra = sorted(actual_spv_files - expected_top_spv)
        missing = sorted(expected_top_spv - actual_spv_files)
        raise SystemExit(f"gen_core_shaders: pkg/gpu_vulkan/c/shaders/ file set mismatch (missing={missing}, extra={extra})")

    for name in sorted(EXPECTED_SPV):
        data = (SPV_DIR / name).read_bytes()
        verify_spv_bytes(data, name)
        got = sha256_bytes(data)
        if got != spv[name]:
            raise SystemExit(f"gen_core_shaders: SHA-256 mismatch for pkg/gpu_vulkan/c/shaders/{name} ({got} != {spv[name]})")

    for name, meta in sorted(PREBUILT_SPV.items()):
        entry = prebuilt[name]
        if not isinstance(entry, dict):
            raise SystemExit(f"gen_core_shaders: manifest prebuilt_spv.{name} must be an object")
        if entry.get("source") != meta["source"]:
            raise SystemExit(f"gen_core_shaders: manifest prebuilt_spv.{name}.source mismatch ({entry.get('source')!r} != {meta['source']!r})")
        if entry.get("source_sha256") != inputs[meta["source"]]:
            raise SystemExit(
                f"gen_core_shaders: manifest prebuilt_spv.{name}.source_sha256 "
                f"({entry.get('source_sha256')!r}) != inputs[{meta['source']!r}] ({inputs[meta['source']]!r})"
            )
        data = (SPV_DIR / name).read_bytes()
        verify_spv_bytes(data, name)
        got = sha256_bytes(data)
        want = entry.get("sha256")
        if got != want:
            raise SystemExit(f"gen_core_shaders: SHA-256 mismatch for prebuilt pkg/gpu_vulkan/c/shaders/{name} ({got} != {want})")

    if not METAL_OUT.is_file() or METAL_OUT.is_symlink():
        raise SystemExit(f"gen_core_shaders: missing or symlinked {EXPECTED_METAL_REL}")
    metal_bytes = METAL_OUT.read_bytes()
    got_metal = sha256_bytes(metal_bytes)
    if got_metal != metal[EXPECTED_METAL_REL]:
        raise SystemExit(f"gen_core_shaders: SHA-256 mismatch for {EXPECTED_METAL_REL} ({got_metal} != {metal[EXPECTED_METAL_REL]})")
    if KCLIP_GUARD.encode("utf-8") not in metal_bytes:
        raise SystemExit(f"gen_core_shaders: missing kClip guard in {EXPECTED_METAL_REL}")

    print(
        f"ok: {len(EXPECTED_INPUTS)} GLSL inputs, {len(EXPECTED_SPV)} core .spv + "
        f"{len(PREBUILT_SPV)} prebuilt .spv, and {EXPECTED_METAL_REL} match shaders/core/manifest.json"
    )
    return 0


def generate(update_render_plain: bool = False) -> int:
    glslang = find_tool("GLSLANG", "glslang")
    spirv_cross = find_tool("SPIRV_CROSS", "spirv-cross")
    existing_manifest = load_existing_manifest()

    # Sanity-check SOURCES matches gen_metal_shaders_c.MSL_FILES order.
    expected_msl_rels = [f"shaders/out/{src}.metal" for src, _ in SOURCES if src not in METAL_SKIP]
    if expected_msl_rels != MSL_FILES:
        raise SystemExit(f"gen_core_shaders: METAL stage list diverges from gen_metal_shaders_c.MSL_FILES: {expected_msl_rels} != {MSL_FILES}")

    spv_digests: dict[str, str] = {}
    pending_spv: list[tuple[str, bytes]] = []
    unchanged_spv = 0
    updated_spv = 0

    with tempfile.TemporaryDirectory(prefix="zrowui-core-shaders-") as tmp:
        tmp_root = Path(tmp)
        msl_out_dir = tmp_root / "shaders" / "out"
        msl_out_dir.mkdir(parents=True, exist_ok=True)

        # Validate prebuilt .spv digest pairs and syntax-check their GLSL sources before any writes.
        prebuilt_manifest = validate_prebuilt(glslang, msl_out_dir, existing_manifest, update_render_plain)

        for src, entry in SOURCES:
            stage = stage_of(src)
            src_path = SHADERS_DIR / src
            if not src_path.is_file():
                raise SystemExit(f"gen_core_shaders: missing source {src_path}")

            tmp_spv = msl_out_dir / f"{src}.spv"
            cmd_spv = [glslang, "-V", "--target-env", TARGET_ENV, "-S", stage, "-o", str(tmp_spv), src]
            res = subprocess.run(cmd_spv, cwd=SHADERS_DIR, capture_output=True, text=True, check=False)
            if res.returncode != 0:
                raise SystemExit(f"gen_core_shaders: glslang failed for {src}:\n{res.stdout}{res.stderr}")

            spv_bytes = tmp_spv.read_bytes()
            verify_spv_bytes(spv_bytes, src)
            pending_spv.append((src, spv_bytes))
            spv_digests[f"{src}.spv"] = sha256_bytes(spv_bytes)

            if src in METAL_SKIP:
                continue
            tmp_msl = msl_out_dir / f"{src}.metal"
            cmd_msl = [spirv_cross, str(tmp_spv), "--msl", "--msl-version", MSL_VERSION]
            if stage == "vert":
                cmd_msl.append("--flip-vert-y")
            cmd_msl.extend(["--rename-entry-point", "main", entry, stage, "--output", str(tmp_msl)])
            res_msl = subprocess.run(cmd_msl, capture_output=True, text=True, check=False)
            if res_msl.returncode != 0:
                raise SystemExit(f"gen_core_shaders: spirv-cross failed for {src}:\n{res_msl.stdout}{res_msl.stderr}")

        combined = combine_metal(tmp_root, MSL_FILES)
        if KCLIP_GUARD not in combined:
            raise SystemExit("gen_core_shaders: combine_metal output is missing the kClip guard in shapeFactors")

    SPV_DIR.mkdir(parents=True, exist_ok=True)
    for src, spv_bytes in pending_spv:
        dst_spv = SPV_DIR / f"{src}.spv"
        if dst_spv.is_file() and dst_spv.read_bytes() == spv_bytes:
            unchanged_spv += 1
            status = "match"
        else:
            dst_spv.write_bytes(spv_bytes)
            updated_spv += 1
            status = "updated"
        print(f"  spv  {src}.spv: {len(spv_bytes)} bytes ({status})")

    METAL_OUT.parent.mkdir(parents=True, exist_ok=True)
    METAL_OUT.write_text(combined, encoding="utf-8")
    metal_bytes = METAL_OUT.read_bytes()
    print(f"  msl  {EXPECTED_METAL_REL}: {len(metal_bytes)} bytes")

    inputs = {name: sha256_file(SHADERS_DIR / name) for name in sorted(EXPECTED_INPUTS)}
    manifest = {
        "generator": "tools/gen_core_shaders.py",
        "source_ref": "zrowui@c23a68ef4 (packages/native/shaders) + shaders/core/render_plain.frag",
        "tools": {
            "glslang": tool_banner(glslang, "--version"),
            "spirv_cross": tool_banner(spirv_cross, "--revision"),
        },
        "targets": {
            "spirv": TARGET_ENV,
            "msl": MSL_VERSION,
        },
        "inputs": inputs,
        "spv": dict(sorted(spv_digests.items())),
        "prebuilt_spv": prebuilt_manifest,
        "metal": {
            EXPECTED_METAL_REL: sha256_bytes(metal_bytes),
        },
    }
    MANIFEST_PATH.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"wrote {MANIFEST_PATH.relative_to(REPO_ROOT).as_posix()} (spv match={unchanged_spv}, updated={updated_spv})")
    if update_render_plain:
        print("note: also run gen_spv_shaders_c.py --keep, gen_hlsl_shaders_c.py, tools/windows/dxbc.c, and update pkg/gpu_vulkan/shader_size_tests.blood")
    return 0


def main() -> int:
    args = sys.argv[1:]
    if not args:
        return generate()
    if args == ["--update-render-plain"]:
        return generate(update_render_plain=True)
    if args == ["--check"]:
        return check_manifest()
    raise SystemExit("usage: python3 tools/gen_core_shaders.py [--check | --update-render-plain]")


if __name__ == "__main__":
    raise SystemExit(main())
