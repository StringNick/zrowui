#!/usr/bin/env python3
"""Deterministic Blood-to-web docs manifest generator for zrowui.

Extracts packages, types (struct/linear struct/enum/trait), receiver methods,
free public functions, key constants, CLI subcommands, skills guides, feel cues,
film stock shaders, audit checks, and platform matrix directly from Blood source
files and repository documentation into a deterministic JSON manifest.

Pure Python 3 stdlib only (no third-party packages).

Usage:
  python3 tools/gen_web_docs.py --root . --out /path/to/docs.json [--sync-public /path/to/public]
  python3 tools/gen_web_docs.py --root . --out /path/to/docs.json [--sync-public /path/to/public] --check
"""

from __future__ import annotations

import argparse
import difflib
import json
import pathlib
import re
import subprocess
import sys
from typing import Any

SCHEMA_VERSION = 1
DEFAULT_REPO_URL = "https://github.com/StringNick/zrowui"
PUBLIC_SYNC_FILES = ("llms.txt", "llms-full.txt", "UPGRADE.txt")
BLOOD_COMMIT_PATHS = (
    "workspace.blood",
    "pkg",
    "app",
    "skills",
    "docs",
    "UPGRADE.txt",
    "upgrades",
)
MAX_CONSTANTS_PER_PKG = 80
ABI_CONST_PRIORITY_PREFIXES = (
    "ABI_HASH",
    "ABI_DOMAIN_COUNT",
    "DOMAIN_",
    "EXT_ABI_",
    "KEY_CODE_COUNT",
    "STATUS_",
)

PACKAGE_CATEGORIES: dict[str, str] = {
    # UI & Engine
    "zrowui_ui": "UI & Engine",
    "engine": "UI & Engine",
    "host": "UI & Engine",
    "lane": "UI & Engine",
    "secrets": "UI & Engine",
    "feel": "UI & Engine",
    "haptics": "UI & Engine",
    # Layout & Text
    "layout": "Layout & Text",
    "text": "Layout & Text",
    "text_engine": "Layout & Text",
    "core_text_doc": "Layout & Text",
    "unicode_tables": "Layout & Text",
    "ucd_tables": "Layout & Text",
    # Core Tree & Wire
    "core_tree": "Core Tree & Wire",
    "core_wire": "Core Tree & Wire",
    "core_anim": "Core Tree & Wire",
    "core_ax": "Core Tree & Wire",
    "core_input": "Core Tree & Wire",
    # Rendering & GPU
    "render": "Rendering & GPU",
    "render_raster": "Rendering & GPU",
    "gpu_core": "Rendering & GPU",
    "gpu_metal": "Rendering & GPU",
    "gpu_vulkan": "Rendering & GPU",
    "gpu_d3d12": "Rendering & GPU",
    "gpu_webgl2": "Rendering & GPU",
    "image": "Rendering & GPU",
    # Windowing & Chrome
    "window": "Windowing & Chrome",
    "chrome": "Windowing & Chrome",
    "services": "Windowing & Chrome",
    "terminal": "Windowing & Chrome",
    "ext": "Windowing & Chrome",
    "update": "Windowing & Chrome",
    "inspect": "Windowing & Chrome",
    "pack": "Windowing & Chrome",
    # Platforms
    "platform_macos": "Platforms",
    "platform_windows": "Platforms",
    "platform_linux": "Platforms",
    "platform_posix": "Platforms",
    "platform_ios": "Platforms",
    "platform_android": "Platforms",
    "platform_wasm": "Platforms",
    "wasm_runtime": "Platforms",
    # ABI & Codegen
    "abi": "ABI & Codegen",
    "root_abi": "ABI & Codegen",
    "ffi_shims": "ABI & Codegen",
    "vulkan_gen": "ABI & Codegen",
    "wayland_gen": "ABI & Codegen",
    # DevTools, Media & Bench
    "ai_harness": "DevTools, Media & Bench",
    "film": "DevTools, Media & Bench",
    "measure": "DevTools, Media & Bench",
    "verify_suite": "DevTools, Media & Bench",
    "bench_suite": "DevTools, Media & Bench",
}

SKILL_CATEGORIES: dict[str, str] = {
    "zrowui": "Core UI",
    "zrowui-style": "Core UI",
    "zrowui-input": "Core UI",
    "zrowui-motion": "Core UI",
    "zrowui-lists": "Core UI",
    "zrowui-feel": "Core UI",
    "zrowui-shaders": "Core UI",
    "zrowui-tray": "Core UI",
    "zrowui-lane": "Concurrency & Perf",
    "zrowui-secrets": "Core UI",
    "zrowui-measure": "Concurrency & Perf",
    "zrowui-diagnose": "Concurrency & Perf",
    "zrowui-ui-testing": "Testing & DevTools",
    "zrowui-ai-devtools": "Testing & DevTools",
    "zrowui-film": "Film & Video",
    "zrowui-film-app": "Film & Video",
    "zrowui-film-graphics": "Film & Video",
    "zrowui-film-sound": "Film & Video",
    "zrowui-phone": "Mobile & Release",
    "zrowui-abilities": "Mobile & Release",
    "zrowui-glance": "Mobile & Release",
    "zrowui-release": "Release",
    "zrowui-lib-release": "Release",
    "zrowui-ts": "TypeScript & C ABI",
}

CLI_SUMMARIES: dict[str, str] = {
    "shot": "Render a headless scene to PNG with optional DOM JSON and SHA-256 RGBA telemetry.",
    "record": "Capture an N-frame scene animation to filmstrip PNG, lossless Y4M, animated GIF, and JSON manifest.",
    "audit": "Run automated layout, hit-target, A11y label, WCAG 2.1 contrast, and focus-trap checks on a scene.",
    "diff": "Compare two PNG renders with configurable tolerance and emit a magenta diff heatmap.",
    "replay": "Deterministically replay a .zrepro interaction bundle and render a target frame.",
    "bench": "Run headless UI/engine benchmarks locally or on iOS, Android, and Linux devices with delta comparison.",
    "stalls": "Analyze main-thread stall logs and summarize slow spans.",
    "shaders": "Compile the .glsl shaders of an application for macOS, iOS, Linux, Android and Windows.",
    "codegen": "Emit TypeScript, C11, GLSL, Metal, and WGSL bindings from zrowui_abi and zrowui_vulkan_gen.",
    "ext-init": "Scaffold a pure-Blood Extension ABI 1.5 plugin package and manifest.",
    "ext-codegen": "Generate TypeScript (Bun/Solid) and C11 bindings from an Extension ABI plugin manifest or directory.",
    "install-skills": "Install packaged Agent Skills and optional llms.txt guides into a project directory.",
    "llms": "Emit compact llms.txt or complete llms-full.txt API reference to stdout or a file.",
    "run": "Build, install, and launch an iOS or Android app package on a device, simulator, or emulator.",
    "pack": "Package a desktop (macOS/Windows) or mobile (iOS/Android) application bundle.",
    "install-local": "Build, sign, and install a macOS app bundle locally (for example into /Applications).",
    "dmg": "Create and optionally sign a macOS DMG installer from a built .app bundle.",
    "release": "Build, package, optionally notarize, and assemble channel release artifacts.",
    "assets": "Generate platform icon and asset catalogs for macOS, Windows, Linux, iOS, or Android.",
}

PACKAGE_FALLBACK_SUMMARIES: dict[str, str] = {
    "zrowui_ui": "Pure Blood native UI framework: View<Msg>, fluent Style, AppSession<Msg>, UiDriver<Msg>, reconciler, widgets, and hot reload.",
    "abi": "Single-source-of-truth ABI constants across 18 domains, 165 KeyCodes, Extension ABI 1.5, and style/layout word definitions.",
    "root_abi": "C ABI cdylib entry points (@export symbols), generational handle table, and trap firewall for TypeScript/Bun/Solid hosts.",
    "engine": "Core EngineContext managing windows, layout passes, frames, input routing, resources, effects, and wire transactions.",
    "wasm_runtime": "Browser WASM32 runtime bridge hosting zrowui_ui scenes with WebGL2/Canvas2D rendering and DOM input/text callbacks.",
    "gpu_metal": "Apple Metal GPU backend, prebuilt embedded .metallib shaders, and builtin effect pipelines.",
    "gpu_vulkan": "Vulkan GPU backend with dynamic loader bridge and embedded SPIR-V shaders.",
    "gpu_d3d12": "Direct3D 12 GPU backend and HLSL shader bindings for Windows.",
    "gpu_webgl2": "WebGL2 atlas and rendering sink backend for browser/WASM32 hosts.",
    "gpu_core": "Shared GPU backend traits, picture caches, scratch surfaces, and effect program tables.",
    "render": "High-level display list builder, text/image batching, film renderer, and GPU backend abstraction.",
    "render_raster": "Software rasterizer and glyph/path rasterization utilities.",
    "layout": "CSS Flexbox and Grid layout engine.",
    "text": "Font metadata, text styles, and measurement helpers.",
    "text_engine": "HarfBuzz-backed text shaping, caching, and line breaking.",
    "core_text_doc": "Editable text buffer, selection, clipboard ports, IME preedit, and virtual text operations.",
    "core_tree": "Retained UI node tree, paint styles, colors, clipping, visibility, and culling.",
    "core_wire": "Wire transaction protocol, event ring, command queues, debug counters, and perf ledger.",
    "core_anim": "Animation timelines, springs, keyframes, transitions, and interpolation.",
    "core_ax": "Accessibility tree, roles, states, and semantics bridge.",
    "core_input": "Pointer, keyboard, scroll, gesture, hit-testing, and focus routing core.",
    "window": "Window configuration, frame pacing, monitors, and surface lifecycle abstractions.",
    "chrome": "Native menus, modals, dialogs, and window chrome coordination.",
    "services": "Audio, clipboard, file drops, media, notifications, and OS service abstractions.",
    "terminal": "Pure-Blood VT parser, PTY IO session management, and TerminalPane view.",
    "ext": "Extension ABI 1.5 loader, host API tables, and plugin lifecycle.",
    "update": "Signed self-update verification, tar archives, and RFC 8878 Zstd delta patching.",
    "inspect": "Headless DOM/tree JSON serialization, queries, and inspection helpers.",
    "pack": "Cross-platform desktop and mobile packaging, signing, DMG, asset generation, and release tooling.",
    "host": "Shared host abstractions for camera, permissions, back gestures, and system events.",
    "lane": "Structured worker threads (Lane, serve, serve_each, ears) keeping slow work off the UI main thread.",
    "secrets": "Passwords and tokens in the Keychain, the Credential Manager, the Secret Service or the Keystore, with one API.",
    "feel": "Synthesized interface sound recipes, cue table, renderer, and mixer.",
    "haptics": "Cross-platform haptic feedback cues for macOS trackpad, iOS, and custom hosts.",
    "film": "Pure-Blood video capture and promo film engine with shaders, camera, track, and synthesized audio.",
    "measure": "Structured UI and app benchmarking harness with p50/p95/p99, allocations, and regression comparison.",
    "ai_harness": "Headless screenshot, recording, audit linter, pixel diff, replay, codegen, and skill installer engine.",
    "image": "Image decoding/encoding including PNG, GIF, APNG, and Animated WebP.",
    "ffi_shims": "C runtime shims for event ring, threading, and FFI glue.",
    "unicode_tables": "Generated Unicode property and segmentation lookup tables.",
    "ucd_tables": "Generated Unicode Character Database lookup tables.",
    "vulkan_gen": "Generated Vulkan constants and shader layout source definitions.",
    "wayland_gen": "Generated Wayland protocol definitions and constants.",
    "platform_macos": "macOS AppKit host, NSWindow/CAMetalLayer, CoreText, tray, sound bank, IME, and OS services.",
    "platform_windows": "Windows Win32 host, loop wake, tray, sound bank, and OS integrations.",
    "platform_linux": "Linux Wayland host, xkb, D-Bus/AT-SPI2 accessibility, and loop integration.",
    "platform_posix": "Shared POSIX update HTTP, filesystem, and process helpers.",
    "platform_ios": "iOS UIKit host, staticlib bridge, lifecycle, and mobile integrations.",
    "platform_android": "Android JNI host, asset provider, back gesture interception, and Vulkan surface bridge.",
    "platform_wasm": "WASM32 browser host imports and event loop bindings.",
    "verify_suite": "Cross-subsystem verification tests and parity suites.",
    "bench_suite": "Engine microbenchmark and frame-path benchmark suites.",
}


def normalize_ws(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


def normalize_sig(text: str) -> str:
    s = normalize_ws(text)
    s = re.sub(r"\(\s+", "(", s)
    s = re.sub(r",\s*\)", ")", s)
    s = re.sub(r"\s+\)", ")", s)
    s = re.sub(r"\s+,", ",", s)
    return s


def run_git_short_sha(root: pathlib.Path) -> str:
    try:
        out = subprocess.check_output(
            ["git", "-C", str(root), "log", "-n", "1", "--format=%h", "--", *BLOOD_COMMIT_PATHS],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        if out:
            return out
        fallback = subprocess.check_output(
            ["git", "-C", str(root), "rev-parse", "--short", "HEAD"],
            stderr=subprocess.DEVNULL,
            text=True,
        ).strip()
        return fallback or "unknown"
    except (OSError, subprocess.SubprocessError):
        return "unknown"


def parse_workspace(root: pathlib.Path) -> tuple[str, list[str], list[str]]:
    ws_path = root / "workspace.blood"
    text = ws_path.read_text(encoding="utf-8")
    m_tc = re.search(r'toolchain\s*:\s*"([^"]+)"', text)
    toolchain = m_tc.group(1) if m_tc else "unknown"
    members = re.findall(r'"((?:pkg|app)/[^"]+)"', text)
    pkgs = sorted({m for m in members if m.startswith("pkg/") and (root / m).is_dir()})
    apps = sorted({m for m in members if m.startswith("app/") and (root / m).is_dir()})
    return toolchain, pkgs, apps


def iter_blood_files(directory: pathlib.Path) -> list[pathlib.Path]:
    out = []
    for p in sorted(directory.rglob("*.blood")):
        if p.name == "package.blood":
            continue
        if p.name.endswith("_tests.blood") or p.name.endswith("_spec.blood"):
            continue
        out.append(p)
    return out


def strip_blood_strings_and_comments_line(line: str) -> str:
    """Return line with // line comment stripped outside double-quoted strings."""
    in_str = False
    esc = False
    i = 0
    while i < len(line):
        ch = line[i]
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
        else:
            if ch == '"':
                in_str = True
            elif ch == "/" and i + 1 < len(line) and line[i + 1] == "/":
                return line[:i]
        i += 1
    return line


def find_matching_brace(text: str, open_idx: int) -> int:
    """Find matching '}' for '{' at open_idx, ignoring strings and // comments."""
    depth = 0
    i = open_idx
    n = len(text)
    in_str = False
    in_triple = False
    esc = False
    while i < n:
        ch = text[i]
        if in_triple:
            if text[i : i + 3] == '"""':
                in_triple = False
                i += 3
                continue
            i += 1
            continue
        if in_str:
            if esc:
                esc = False
            elif ch == "\\":
                esc = True
            elif ch == '"':
                in_str = False
            i += 1
            continue
        if ch == "/" and i + 1 < n and text[i + 1] == "/":
            nl = text.find("\n", i)
            if nl == -1:
                break
            i = nl + 1
            continue
        if text[i : i + 3] == '"""':
            in_triple = True
            i += 3
            continue
        if ch == '"':
            in_str = True
            i += 1
            continue
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return i
        i += 1
    return -1


def parse_brace_list(header: str, keyword: str) -> list[str]:
    """Extract comma-separated items inside `<keyword> { ... }` in a fn signature."""
    m = re.search(rf"\b{keyword}\s*\{{", header)
    if not m:
        return []
    open_idx = m.end() - 1
    close_idx = find_matching_brace(header, open_idx)
    if close_idx == -1:
        return []
    inner = header[open_idx + 1 : close_idx]
    items: list[str] = []
    cur: list[str] = []
    depth = 0
    for ch in inner:
        if ch in "<([":
            depth += 1
        elif ch in ">)]":
            depth = max(0, depth - 1)
        if ch == "," and depth == 0:
            val = normalize_ws("".join(cur))
            if val:
                items.append(val)
            cur = []
        else:
            cur.append(ch)
    tail = normalize_ws("".join(cur))
    if tail:
        items.append(tail)
    return items


def find_fn_body_open(lines: list[str], start_idx: int) -> tuple[int, int]:
    """Find (line_idx, char_col) of the '{' starting a function body.

    Skips braces belonging to `needs { ... }` and `fails { ... }` and `where`.
    Returns (-1, -1) if none found.
    """
    i = start_idx
    paren = 0
    angle = 0
    brace = 0
    in_clause_brace = False
    clause_buf = ""
    while i < len(lines) and i < start_idx + 60:
        code = strip_blood_strings_and_comments_line(lines[i])
        j = 0
        while j < len(code):
            ch = code[j]
            if ch == "(":
                paren += 1
            elif ch == ")":
                paren = max(0, paren - 1)
            elif ch == "<" and paren > 0:
                angle += 1
            elif ch == ">" and angle > 0 and (j == 0 or code[j - 1] != "-"):
                angle -= 1
            elif ch == "{" and paren == 0 and angle == 0:
                if brace == 0:
                    if re.search(r"\b(?:needs|fails)\s*$", clause_buf):
                        in_clause_brace = True
                        brace = 1
                        clause_buf = ""
                    else:
                        return i, j
                else:
                    brace += 1
            elif ch == "}" and brace > 0:
                brace -= 1
                if brace == 0:
                    in_clause_brace = False
            elif brace == 0 and paren == 0 and angle == 0:
                clause_buf = (clause_buf + ch)[-24:]
            j += 1
        if brace == 0 and paren == 0 and angle == 0:
            clause_buf = (clause_buf + " ")[-24:]
        i += 1
    return -1, -1


def parse_file_overview(lines: list[str]) -> str:
    """Extract leading // overview comment block (skipping namespace and GENERATED banners)."""
    doc_lines: list[str] = []
    started = False
    for line in lines[:40]:
        s = line.strip()
        if not s:
            if started:
                break
            continue
        if s.startswith("namespace "):
            if started:
                break
            continue
        if s.startswith("///"):
            if started:
                break
            continue
        if s.startswith("//"):
            body = s[2:].strip()
            if body.startswith("===") or body.startswith("---"):
                if started:
                    break
                continue
            if body.startswith("GENERATED "):
                return body
            started = True
            doc_lines.append(body)
        else:
            break
    return normalize_ws(" ".join(doc_lines))


def collect_preceding_doc_and_attrs(lines: list[str], decl_idx: int) -> tuple[str, str | None]:
    """Collect `///` doc comments and `@export("...")` directly above `decl_idx`."""
    doc_parts: list[str] = []
    export_sym: str | None = None
    k = decl_idx - 1
    while k >= 0:
        s = lines[k].strip()
        if s.startswith("///"):
            doc_parts.append(s[3:].strip())
            k -= 1
            continue
        if s.startswith("@"):
            m_exp = re.search(r'@export\(\s*"([^"]+)"\s*\)', s)
            if m_exp:
                export_sym = m_exp.group(1)
            k -= 1
            continue
        if s == "" and not doc_parts and export_sym is None:
            # Do not cross blank lines into unrelated comments.
            break
        break
    doc_parts.reverse()
    return normalize_ws(" ".join(doc_parts)), export_sym


def extract_block_members(
    text: str, line_offsets: list[int], start_idx: int, kind: str
) -> tuple[list[str], int]:
    """Extract struct fields, enum variants, or trait members inside `{ ... }`."""
    start_off = line_offsets[start_idx]
    open_abs = text.find("{", start_off)
    if open_abs == -1:
        return [], start_idx
    close_abs = find_matching_brace(text, open_abs)
    if close_abs == -1:
        return [], start_idx
    body = text[open_abs + 1 : close_abs]
    end_line = start_idx + text.count("\n", start_off, close_abs + 1)

    members: list[str] = []
    for raw in body.splitlines():
        no_comment = strip_blood_strings_and_comments_line(raw).strip().rstrip(",").strip()
        if not no_comment or no_comment.startswith("@"):
            continue
        if kind == "struct":
            # Split single-line multi-field structs like `pub x: f32, pub y: f32`
            if "," in no_comment and ":" in no_comment:
                parts: list[str] = []
                cur: list[str] = []
                depth = 0
                for ch in no_comment:
                    if ch in "<([":
                        depth += 1
                    elif ch in ">)]":
                        depth = max(0, depth - 1)
                    if ch == "," and depth == 0:
                        part = normalize_ws("".join(cur))
                        if part:
                            parts.append(part)
                        cur = []
                    else:
                        cur.append(ch)
                tail = normalize_ws("".join(cur))
                if tail:
                    parts.append(tail)
                members.extend(parts)
            else:
                members.append(normalize_ws(no_comment))
        elif kind == "enum":
            if "," in no_comment and not no_comment.startswith("pub "):
                parts = []
                cur = []
                depth = 0
                for ch in no_comment:
                    if ch in "<([":
                        depth += 1
                    elif ch in ">)]":
                        depth = max(0, depth - 1)
                    if ch == "," and depth == 0:
                        part = normalize_ws("".join(cur))
                        if part:
                            parts.append(part)
                        cur = []
                    else:
                        cur.append(ch)
                tail = normalize_ws("".join(cur))
                if tail:
                    parts.append(tail)
                members.extend(parts)
            else:
                members.append(normalize_ws(no_comment))
        else:
            # trait: capture method/type declarations concisely
            members.append(normalize_ws(no_comment))
    return members, end_line


def compact_type_signature(raw_header: str, kind: str, members: list[str]) -> str:
    head = normalize_ws(raw_header)
    if not members:
        return f"{head} {{}}"
    preview = ", ".join(members[:6])
    suffix = ", ..." if len(members) > 6 else ""
    if kind == "trait":
        return f"{head} {{ {len(members)} items }}"
    return f"{head} {{ {preview}{suffix} }}"


def parse_blood_file(
    root: pathlib.Path, path: pathlib.Path
) -> tuple[str, str, list[dict[str, Any]], list[dict[str, Any]], list[dict[str, Any]]]:
    """Parse one Blood file.

    Returns (namespace, overview, types, functions, constants).
    Each type dict may have internal key `_is_pub` (removed before JSON emit).
    """
    rel = path.relative_to(root).as_posix()
    text = path.read_text(encoding="utf-8", errors="replace")
    lines = text.splitlines()
    line_offsets: list[int] = []
    pos = 0
    for raw_line in text.splitlines(keepends=True):
        line_offsets.append(pos)
        pos += len(raw_line)
    namespace = ""
    for line in lines[:50]:
        m_ns = re.match(r"^namespace\s+([\w.]+)", line)
        if m_ns:
            namespace = m_ns.group(1)
            break
    overview = parse_file_overview(lines)

    types: list[dict[str, Any]] = []
    functions: list[dict[str, Any]] = []
    constants: list[dict[str, Any]] = []

    i = 0
    n = len(lines)
    while i < n:
        line = lines[i]
        # 1. Public or private struct / linear struct / enum / trait
        m_type = re.match(r"^(pub\s+)?(linear\s+)?(struct|enum|trait)\s+(\w+)(.*)$", line)
        if m_type and m_type.group(1):
            is_pub = True
            linear = (m_type.group(2) or "").strip()
            kind = m_type.group(3)
            name = m_type.group(4)
            doc, _ = collect_preceding_doc_and_attrs(lines, i)
            brace_pos = line.find("{")
            raw_head = line[:brace_pos].strip() if brace_pos != -1 else line.strip()
            # Multi-line generic/where header
            if brace_pos == -1:
                k = i + 1
                while k < n and k < i + 10:
                    bp = lines[k].find("{")
                    if bp != -1:
                        raw_head = normalize_ws(raw_head + " " + lines[k][:bp].strip())
                        break
                    raw_head = normalize_ws(raw_head + " " + lines[k].strip())
                    k += 1
            members, end_line = extract_block_members(text, line_offsets, i, kind)
            sig = compact_type_signature(raw_head, kind, members)
            if linear and "linear" not in sig:
                sig = sig.replace(f"pub {kind}", f"pub linear {kind}", 1)
            types.append(
                {
                    "kind": kind,
                    "name": name,
                    "signature": sig,
                    "doc": doc,
                    "file": rel,
                    "line": i + 1,
                    "members": members,
                    "methods": [],
                    "_is_pub": is_pub,
                }
            )
            i = max(i + 1, end_line + 1)
            continue

        # 2. Public function (free or receiver method)
        m_fn = re.match(r"^pub\s+fn\s+(?:(\w+)\.)?(\w+)", line)
        if m_fn:
            receiver = m_fn.group(1)
            name = m_fn.group(2)
            doc, export_sym = collect_preceding_doc_and_attrs(lines, i)
            open_line, open_col = find_fn_body_open(lines, i)
            if open_line == -1:
                header_text = strip_blood_strings_and_comments_line(line)
                next_i = i + 1
            elif open_line == i:
                header_text = line[:open_col]
                next_i = i + 1
            else:
                parts = [strip_blood_strings_and_comments_line(lines[k]) for k in range(i, open_line)]
                parts.append(lines[open_line][:open_col])
                header_text = " ".join(parts)
                next_i = i + 1
            sig = normalize_sig(header_text)
            needs = parse_brace_list(sig, "needs")
            fails = parse_brace_list(sig, "fails")
            functions.append(
                {
                    "name": name,
                    "receiver": receiver,
                    "signature": sig,
                    "doc": doc,
                    "needs": needs,
                    "fails": fails,
                    "exportSym": export_sym,
                    "file": rel,
                    "line": i + 1,
                }
            )
            i = next_i
            continue

        # 3. Public constant
        m_const = re.match(r"^pub\s+const\s+(\w+)\s*:\s*([^=]+?)\s*=\s*(.+)$", line)
        if m_const:
            cname = m_const.group(1)
            ctype = normalize_ws(m_const.group(2))
            val_raw = strip_blood_strings_and_comments_line(m_const.group(3)).strip()
            if val_raw in ("[", '"""') or val_raw.endswith("{") or len(val_raw) > 72:
                val_short = val_raw[:60] + ("..." if len(val_raw) > 60 else "")
            else:
                val_short = val_raw
            doc, _ = collect_preceding_doc_and_attrs(lines, i)
            constants.append(
                {
                    "name": cname,
                    "signature": f"pub const {cname}: {ctype} = {val_short}",
                    "doc": doc,
                    "file": rel,
                    "line": i + 1,
                }
            )
            i += 1
            continue

        i += 1

    return namespace, overview, types, functions, constants


def select_constants(pkg_id: str, constants: list[dict[str, Any]]) -> list[dict[str, Any]]:
    if len(constants) <= MAX_CONSTANTS_PER_PKG:
        return constants
    if pkg_id == "abi":
        def abi_rank(c: dict[str, Any]) -> tuple[int, str, int]:
            name = c["name"]
            if name in ("ABI_HASH", "ABI_DOMAIN_COUNT", "KEY_CODE_COUNT"):
                return (0, c["file"], c["line"])
            if name.startswith("DOMAIN_"):
                return (1, c["file"], c["line"])
            if name.endswith(("_VERSION", "_HASH", "_WORD_COUNT")):
                return (2, c["file"], c["line"])
            if name.startswith(ABI_CONST_PRIORITY_PREFIXES):
                return (3, c["file"], c["line"])
            if c["doc"]:
                return (4, c["file"], c["line"])
            return (5, c["file"], c["line"])

        ordered = sorted(constants, key=abi_rank)
        return ordered[:MAX_CONSTANTS_PER_PKG]

    # Prefer documented constants first, then preserve deterministic source order
    documented = [c for c in constants if c["doc"]]
    undocumented = [c for c in constants if not c["doc"]]
    return (documented + undocumented)[:MAX_CONSTANTS_PER_PKG]


def parse_abi_domain_summary(root: pathlib.Path) -> str:
    dom_file = root / "pkg/abi/domains.blood"
    if not dom_file.is_file():
        return PACKAGE_FALLBACK_SUMMARIES["abi"]
    text = dom_file.read_text(encoding="utf-8")
    m_hash = re.search(r"pub const ABI_HASH:\s*u32\s*=\s*(0x[0-9a-fA-F]+)u32", text)
    m_cnt = re.search(r"pub const ABI_DOMAIN_COUNT:\s*u32\s*=\s*(\d+)u32", text)
    domains = re.findall(r'DomainInfo\s*\{\s*id:\s*\w+,\s*name:\s*"([^"]+)"', text)
    abi_hash = m_hash.group(1) if m_hash else "unknown"
    dom_cnt = m_cnt.group(1) if m_cnt else str(len(domains))
    dom_list = ", ".join(domains) if domains else ""
    return (
        f"Canonical Blood ABI definitions (ABI_HASH={abi_hash}, {dom_cnt} domains: {dom_list}). "
        f"Constants list is capped to the top {MAX_CONSTANTS_PER_PKG} key constants."
    )


def first_readme_summary(md_text: str) -> str:
    lines = md_text.splitlines()
    para: list[str] = []
    for line in lines:
        s = line.strip()
        if not s:
            if para:
                break
            continue
        if s.startswith("#") or s.startswith("```") or s.startswith(">") or s.startswith("- "):
            if para:
                break
            continue
        para.append(s)
    return normalize_ws(" ".join(para))


def build_packages(root: pathlib.Path, pkg_paths: list[str]) -> tuple[list[dict[str, Any]], dict[str, int]]:
    packages: list[dict[str, Any]] = []
    total_fns = 0
    total_doc_fns = 0
    total_structs = 0
    total_enums = 0

    for pkg_rel in sorted(pkg_paths, key=lambda p: pathlib.Path(p).name):
        pkg_dir = root / pkg_rel
        pkg_id = pkg_dir.name
        files = iter_blood_files(pkg_dir)

        namespace = f"zrowui_{pkg_id}"
        overview_candidates: list[str] = []
        types_by_name: dict[str, dict[str, Any]] = {}
        all_types: list[dict[str, Any]] = []
        raw_functions: list[dict[str, Any]] = []
        raw_constants: list[dict[str, Any]] = []

        for f in files:
            ns, ov, f_types, f_fns, f_consts = parse_blood_file(root, f)
            if ns and namespace == f"zrowui_{pkg_id}":
                namespace = ns
            if ov and not ov.startswith("GENERATED ") and f.stem in (pkg_id, "lib", "view", "app", "lane", "cues", "film"):
                overview_candidates.insert(0, ov)
            elif ov and not ov.startswith("GENERATED "):
                overview_candidates.append(ov)
            for t in f_types:
                all_types.append(t)
                types_by_name.setdefault(t["name"], t)
            raw_functions.extend(f_fns)
            raw_constants.extend(f_consts)

        # Attach receiver methods to matching type entries; create stub type entry if receiver is external/private.
        free_functions: list[dict[str, Any]] = []
        for fn in raw_functions:
            total_fns += 1
            if fn["doc"]:
                total_doc_fns += 1
            recv = fn["receiver"]
            if recv:
                entry = types_by_name.get(recv)
                if entry is None:
                    entry = {
                        "kind": "struct",
                        "name": recv,
                        "signature": f"type {recv}",
                        "doc": "",
                        "file": fn["file"],
                        "line": fn["line"],
                        "members": [],
                        "methods": [],
                        "_is_pub": False,
                    }
                    types_by_name[recv] = entry
                    all_types.append(entry)
                entry["methods"].append(fn)
            else:
                free_functions.append(fn)

        for t in all_types:
            t["methods"].sort(key=lambda m: (m["name"], m["file"], m["line"]))
            if t.get("_is_pub"):
                if t["kind"] == "struct":
                    total_structs += 1
                elif t["kind"] == "enum":
                    total_enums += 1
            t.pop("_is_pub", None)

        all_types.sort(key=lambda t: (t["name"], t["kind"], t["file"], t["line"]))
        free_functions.sort(key=lambda m: (m["name"], m["file"], m["line"]))
        raw_constants.sort(key=lambda c: (c["file"], c["line"], c["name"]))
        constants = select_constants(pkg_id, raw_constants)

        readme_path = pkg_dir / "README.md"
        readme_md = readme_path.read_text(encoding="utf-8") if readme_path.is_file() else ""
        if pkg_id == "abi":
            summary = parse_abi_domain_summary(root)
        elif readme_md:
            summary = first_readme_summary(readme_md)
        elif pkg_id in PACKAGE_FALLBACK_SUMMARIES:
            summary = PACKAGE_FALLBACK_SUMMARIES[pkg_id]
        elif overview_candidates:
            summary = overview_candidates[0]
        else:
            summary = f"Blood workspace package {pkg_rel}."

        if len(raw_constants) > MAX_CONSTANTS_PER_PKG and pkg_id != "abi":
            summary = (
                f"{summary} (Showing top {MAX_CONSTANTS_PER_PKG} of {len(raw_constants)} public constants.)"
            )

        packages.append(
            {
                "id": pkg_id,
                "path": pkg_rel,
                "namespace": namespace,
                "category": PACKAGE_CATEGORIES.get(pkg_id, "Other"),
                "summary": summary,
                "readmeMarkdown": readme_md,
                "fileCount": len(files),
                "types": all_types,
                "functions": free_functions,
                "constants": constants,
            }
        )

    return packages, {
        "publicFnCount": total_fns,
        "documentedFnCount": total_doc_fns,
        "structCount": total_structs,
        "enumCount": total_enums,
    }


def extract_skill_title(skill_id: str, body: str) -> str:
    for line in body.splitlines():
        s = line.strip()
        if s.startswith("# "):
            title = s[2:].strip()
            # Clean trailing parentheticals like "(`zrowui`)" only if desired? Keep informative title.
            return title
    return skill_id.replace("-", " ").title()


FENCE_FROM = re.compile(r"^```blood ([\w/.-]+)#([\w-]+)\n```$", re.M)


def example(root: pathlib.Path, file: str, part: str, guide: str) -> str:
    """The lines between `// [part]` and `// [/part]` of an example, with the names as an app writes them that has the code in its own package."""
    path = root / file
    m = re.search(rf"^[ ]*// \[{re.escape(part)}\]\n(.*?)^[ ]*// \[/{re.escape(part)}\]$", path.read_text(encoding="utf-8") if path.is_file() else "", re.S | re.M)
    if not m:
        sys.exit(f"docs/guides/{guide}.md: {file} has no part [{part}]")
    return m.group(1).replace("zrowui_guide_examples.", "").strip("\n")


def guide_for_people(root: pathlib.Path, guide: str) -> str:
    """The guide that a person reads. Its code comes from app/guide_examples, which is compiled and tested. Empty when only agents have one."""
    path = root / "docs/guides" / f"{guide}.md"
    if not path.is_file():
        return ""
    text = FENCE_FROM.sub(lambda m: f"```blood\n{example(root, m.group(1), m.group(2), guide)}\n```", path.read_text(encoding="utf-8"))
    if re.search(r"^```blood ", text, re.M):
        sys.exit(f"docs/guides/{guide}.md: a block of code names its file as ```blood path#part and is closed on the next line")
    return text


def build_guides(root: pathlib.Path) -> list[dict[str, Any]]:
    cat_order = {
        "Core UI": 0,
        "Concurrency & Perf": 1,
        "Testing & DevTools": 2,
        "Film & Video": 3,
        "Mobile & Release": 4,
        "Release": 5,
        "TypeScript & C ABI": 6,
    }
    guides: list[dict[str, Any]] = []
    for skill_md in sorted(root.glob("skills/*/SKILL.md")):
        skill_id = skill_md.parent.name
        text = skill_md.read_text(encoding="utf-8")
        m = re.match(r"^---\nname:\s*(.+)\ndescription:\s*(.+)\n---\n(.*)$", text, re.S)
        if not m:
            sys.exit(f"{skill_md.relative_to(root)}: missing YAML frontmatter (name/description)")
        name = m.group(1).strip()
        desc = m.group(2).strip()
        body = m.group(3).lstrip("\n")
        if name != skill_id:
            sys.exit(f"{skill_md.relative_to(root)}: frontmatter name '{name}' != dir '{skill_id}'")
        guides.append(
            {
                "id": skill_id,
                "title": extract_skill_title(skill_id, body),
                "category": SKILL_CATEGORIES.get(skill_id, "Guides"),
                "description": desc,
                "sourceFile": skill_md.relative_to(root).as_posix(),
                "markdown": body,
                "text": guide_for_people(root, skill_id),
            }
        )
    for path in sorted(root.glob("docs/guides/*.md")):
        if path.stem not in {g["id"] for g in guides} | {"AGENTS", "CLAUDE"}:
            sys.exit(f"{path.relative_to(root)}: no skill has this name")
    guides.sort(key=lambda g: (cat_order.get(g["category"], 99), g["id"]))
    return guides


def build_cli(root: pathlib.Path) -> list[dict[str, Any]]:
    main_path = root / "app/zrowui_cli/main.blood"
    main_text = main_path.read_text(encoding="utf-8")
    main_lines = main_text.splitlines()

    # Collect usage strings from header comment block
    header_usages: dict[str, list[str]] = {}
    for line in main_lines:
        if line.startswith("pub fn main()"):
            break
        m = re.match(r"^//\s{2,}([a-z][a-z0-9-]*)\s+(.*)$", line)
        if m:
            cmd = m.group(1)
            usage = f"zrowui {cmd} {m.group(2).strip()}"
            header_usages.setdefault(cmd, []).append(usage)

    # Collect runtime usage lines across app/zrowui_cli/*.blood
    runtime_usages: dict[str, list[str]] = {}
    for p in sorted((root / "app/zrowui_cli").glob("*.blood")):
        txt = p.read_text(encoding="utf-8")
        for m in re.finditer(r"usage:\s*(zrowui\s+([a-z][a-z0-9-]*)[^\n\"]*)", txt):
            cmd = m.group(2)
            runtime_usages.setdefault(cmd, []).append(m.group(1).strip())

    # Map command -> dispatch line in pub fn main()
    cmd_order: list[str] = []
    cmd_line: dict[str, int] = {}
    in_main = False
    for idx, line in enumerate(main_lines, start=1):
        if line.startswith("pub fn main()"):
            in_main = True
            continue
        if in_main:
            m = re.search(r'cmd\s*==\s*"([a-z][a-z0-9-]*)"', line)
            if m:
                cmd = m.group(1)
                if cmd not in cmd_line:
                    cmd_order.append(cmd)
                    cmd_line[cmd] = idx

    cli: list[dict[str, Any]] = []
    for cmd in cmd_order:
        usages = header_usages.get(cmd) or runtime_usages.get(cmd) or [f"zrowui {cmd} [flags]"]
        usage_str = " | ".join(dict.fromkeys(usages))
        summary = CLI_SUMMARIES.get(cmd, f"zrowui {cmd} subcommand.")
        cli.append(
            {
                "name": cmd,
                "usage": usage_str,
                "summary": summary,
                "file": "app/zrowui_cli/main.blood",
                "line": cmd_line[cmd],
            }
        )
    return cli


def parse_md_table(text: str, heading: str) -> list[list[str]]:
    lines = text.splitlines()
    start = -1
    for i, line in enumerate(lines):
        if line.strip().startswith(heading):
            start = i + 1
            break
    if start == -1:
        return []
    rows: list[list[str]] = []
    saw_header = False
    for line in lines[start:]:
        s = line.strip()
        if not s:
            if saw_header:
                break
            continue
        if s.startswith("#"):
            break
        if s.startswith("|") and s.endswith("|"):
            cells = [c.strip() for c in s[1:-1].split("|")]
            if all(re.fullmatch(r":?-+:?", c) for c in cells):
                saw_header = True
                continue
            if saw_header:
                rows.append(cells)
            else:
                # header row
                continue
    return rows


def clean_md_cell(text: str) -> str:
    text = text.replace("**", "").replace("`", "")
    return normalize_ws(text)


def build_platforms(root: pathlib.Path) -> list[dict[str, Any]]:
    platforms: list[dict[str, Any]] = []

    readme_path = root / "README.md"
    if readme_path.is_file():
        readme_text = readme_path.read_text(encoding="utf-8")
        for row in parse_md_table(readme_text, "## Platform Matrix"):
            if len(row) < 3:
                continue
            target = clean_md_cell(row[0])
            if target.lower().startswith("macos"):
                pkgs = re.findall(r"pkg/[a-z0-9_]+", row[1])
                platforms.append(
                    {
                        "id": "macos",
                        "name": "macOS arm64",
                        "stack": "AppKit + Metal",
                        "packages": pkgs or ["pkg/platform_macos", "pkg/gpu_metal"],
                        "status": "Verified live",
                        "notes": clean_md_cell(row[2]),
                    }
                )
                break

    matrix_path = root / "docs/CROSS_PLATFORM_VERIFICATION.md"
    if matrix_path.is_file():
        matrix_text = matrix_path.read_text(encoding="utf-8")
        for row in parse_md_table(matrix_text, "## Summary Matrix"):
            if len(row) < 5:
                continue
            target_raw = clean_md_cell(row[0])
            pkgs = re.findall(r"pkg/[a-z0-9_]+", row[1])
            compiler_note = clean_md_cell(row[2])
            shim_note = clean_md_cell(row[3])
            status = clean_md_cell(row[4])
            tl = target_raw.lower()
            if "windows" in tl:
                pid, stack = "windows", "Win32 + D3D12 + Vulkan"
            elif "ios" in tl and "simulator" in tl:
                pid, stack = "ios-sim", "UIKit + Metal (Simulator)"
            elif "ios" in tl:
                pid, stack = "ios", "UIKit + Metal"
            elif "android" in tl:
                pid, stack = "android", "JNI + Vulkan"
            elif "wasm" in tl:
                pid, stack = "wasm32", "Browser + WebGL2"
            elif "linux" in tl:
                pid, stack = "linux", "Wayland + Vulkan"
            else:
                pid = re.sub(r"[^a-z0-9]+", "-", tl).strip("-")
                stack = target_raw
            platforms.append(
                {
                    "id": pid,
                    "name": target_raw,
                    "stack": stack,
                    "packages": pkgs,
                    "status": status,
                    "notes": f"{compiler_note} | {shim_note}",
                }
            )
    return platforms


def parse_cue_expr(expr: str) -> dict[str, Any] | None:
    expr = expr.strip()
    tap = "None"
    m_tap = re.search(r"\btapped\(.*,\s*\.(\w+)\s*\)\s*$", expr)
    if m_tap:
        tap = m_tap.group(1)
    paced = bool(re.search(r"\bpaced\(", expr))
    m_core = re.search(
        r'cue_of\(\s*\.(\w+)\s*,\s*"([^"]+)"\s*,\s*([^,]+?)\s*,\s*([-0-9.]+)\s*\)',
        expr,
    )
    if not m_core:
        return None
    kind = m_core.group(1)
    sound = m_core.group(2)
    rate_raw = m_core.group(3).strip()
    try:
        rate = float(rate_raw)
    except ValueError:
        rate = 1.0
    db = float(m_core.group(4))
    return {
        "kind": kind,
        "sound": sound,
        "rate": round(rate, 4),
        "db": db,
        "paced": paced,
        "tap": tap,
    }


def build_cues(root: pathlib.Path) -> list[dict[str, Any]]:
    path = root / "pkg/feel/cues.blood"
    text = path.read_text(encoding="utf-8")

    # Preserve order from cue_names()
    m_names = re.search(r"pub fn cue_names\(\) -> Vec<str>\s*\{(.*?)\}", text, re.S)
    ordered_names = re.findall(r'"([^"]+)"', m_names.group(1)) if m_names else []

    cue_map: dict[str, dict[str, Any]] = {}
    m_fn = re.search(r"pub fn cue\(name: str\) -> Option<Cue>\s*\{", text)
    if m_fn:
        open_idx = m_fn.end() - 1
        close_idx = find_matching_brace(text, open_idx)
        body = text[open_idx + 1 : close_idx]
        for line in body.splitlines():
            m_arm = re.match(r'\s*"([^"]+)"\s*=>\s*(.+)$', line)
            if m_arm:
                cname = m_arm.group(1)
                parsed = parse_cue_expr(m_arm.group(2))
                if parsed:
                    cue_map[cname] = {"name": cname, **parsed}

        # Handle note:0..note:7 formula arm
        if "note:" in body:
            m_note = re.search(r'cue_of\(\s*\.(\w+)\s*,\s*"([^"]+)"\s*,.*,\s*([-0-9.]+)\s*\)\s*,\s*\.(\w+)\)', body)
            if m_note:
                n_kind = m_note.group(1)
                n_sound = m_note.group(2)
                n_db = float(m_note.group(3))
                n_tap = m_note.group(4)
                for step in range(8):
                    cname = f"note:{step}"
                    cue_map[cname] = {
                        "name": cname,
                        "kind": n_kind,
                        "sound": n_sound,
                        "rate": round(2.0 ** (step / 6.0), 4),
                        "db": n_db,
                        "paced": False,
                        "tap": n_tap,
                    }

    cues: list[dict[str, Any]] = []
    seen: set[str] = set()
    for name in ordered_names:
        if name in cue_map:
            cues.append(cue_map[name])
            seen.add(name)
    for name in sorted(cue_map):
        if name not in seen:
            cues.append(cue_map[name])
    return cues


def build_shaders(root: pathlib.Path) -> list[dict[str, Any]]:
    path = root / "pkg/film/shaders.blood"
    rel = "pkg/film/shaders.blood"
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()

    const_docs: dict[str, tuple[str, int]] = {}
    for idx, line in enumerate(lines):
        m_c = re.match(r'^priv const ([A-Z0-9_]+):\s*str\s*=', line)
        if m_c:
            cname = m_c.group(1)
            doc, _ = collect_preceding_doc_and_attrs(lines, idx)
            const_docs[cname] = (doc, idx + 1)

    shaders: list[dict[str, Any]] = []
    in_stock = False
    for idx, line in enumerate(lines):
        if line.startswith("pub fn stock_shaders()"):
            in_stock = True
            continue
        if in_stock:
            if line.startswith("}"):
                break
            m_s = re.search(
                r'FilmShader\s*\{\s*name:\s*"([^"]+)",\s*msl:\s*film_shader\([^,]*,\s*(.+)\)\s*\}',
                line,
            )
            if m_s:
                sname = m_s.group(1)
                arg = m_s.group(2).strip()
                if arg in const_docs:
                    summary, _ = const_docs[arg]
                elif "mix(FROM(uv), TO(uv)" in arg:
                    summary = "Cross-dissolve between shots using smoothstep easing."
                else:
                    summary = f"Built-in film shader {sname}."
                shaders.append(
                    {
                        "name": sname,
                        "kind": "stock",
                        "summary": summary,
                        "file": rel,
                        "line": idx + 1,
                    }
                )
    return shaders


def build_audit_checks(root: pathlib.Path) -> list[dict[str, Any]]:
    path = root / "pkg/ai_harness/audit.blood"
    rel = "pkg/ai_harness/audit.blood"
    lines = path.read_text(encoding="utf-8").splitlines()

    # Extract AuditKind enum variants and line numbers
    variants: list[tuple[str, int]] = []
    in_enum = False
    for idx, line in enumerate(lines):
        if re.match(r"^pub enum AuditKind\s*\{", line):
            in_enum = True
            continue
        if in_enum:
            s = line.strip()
            if s == "}":
                break
            if s and not s.startswith("//") and re.fullmatch(r"\w+", s):
                variants.append((s, idx + 1))

    # Extract message / severity / threshold from push_issue calls
    text = "\n".join(lines)
    issue_summaries: dict[str, str] = {}
    for m in re.finditer(r"push_issue\((.*?)\n\s*\)", text, re.S):
        block = m.group(1)
        m_sev = re.search(r"\.(Error|Warn)\s*,\s*\.(\w+)\s*,", block)
        if not m_sev:
            continue
        sev = m_sev.group(1).lower()
        kind = m_sev.group(2)
        msgs = re.findall(r'"([^"]+)"', block)
        if kind == "TextOverflow":
            summary = "Text or HarfBuzz ink bounds exceed parent container bounds (warn)."
        elif kind == "WcagContrast":
            summary = "WCAG 2.1 contrast ratio below 4.5:1 for normal text or 3.0:1 for large text >= 18px (error)."
        elif msgs:
            summary = f"{msgs[0]} ({sev})."
        else:
            summary = f"Automated audit check {kind} ({sev})."
        issue_summaries[kind] = summary

    checks: list[dict[str, Any]] = []
    for name, line_no in variants:
        checks.append(
            {
                "name": name,
                "summary": issue_summaries.get(name, f"Automated audit check {name}."),
                "file": rel,
                "line": line_no,
            }
        )
    return checks


def upgrade_sort_key(stem: str) -> tuple[int, tuple[int, ...], str]:
    m = re.match(r"^v?(\d+)\.(\d+)\.(\d+)$", stem)
    if m:
        return (1, (int(m.group(1)), int(m.group(2)), int(m.group(3))), stem)
    nums = tuple(int(n) for n in re.findall(r"\d+", stem))
    return (0, nums, stem)


def build_upgrades(root: pathlib.Path) -> tuple[str, list[dict[str, str]]]:
    upgrade_path = root / "UPGRADE.txt"
    upgrade_guide = upgrade_path.read_text(encoding="utf-8") if upgrade_path.is_file() else ""
    upgrades: list[dict[str, str]] = []
    upgrades_dir = root / "upgrades"
    if upgrades_dir.is_dir():
        for p in upgrades_dir.glob("*.txt"):
            if p.is_file():
                upgrades.append(
                    {
                        "version": p.stem,
                        "file": f"upgrades/{p.name}",
                        "content": p.read_text(encoding="utf-8"),
                    }
                )
    upgrades.sort(key=lambda u: upgrade_sort_key(u["version"]), reverse=True)
    return upgrade_guide, upgrades


def generate_manifest(root: pathlib.Path, repo_url: str) -> dict[str, Any]:
    toolchain, pkg_paths, app_paths = parse_workspace(root)
    guides = build_guides(root)
    packages, counts = build_packages(root, pkg_paths)
    cli = build_cli(root)
    platforms = build_platforms(root)
    cues = build_cues(root)
    shaders = build_shaders(root)
    audit_checks = build_audit_checks(root)
    upgrade_guide, upgrades = build_upgrades(root)

    return {
        "schemaVersion": SCHEMA_VERSION,
        "toolchain": toolchain,
        "repoCommit": run_git_short_sha(root),
        "repoUrl": repo_url,
        "llmsTxtUrl": "./llms.txt",
        "llmsFullTxtUrl": "./llms-full.txt",
        "upgradeTxtUrl": "./UPGRADE.txt",
        "stats": {
            "packageCount": len(pkg_paths),
            "appCount": len(app_paths),
            "skillCount": len(guides),
            "cliCommandCount": len(cli),
            "publicFnCount": counts["publicFnCount"],
            "documentedFnCount": counts["documentedFnCount"],
            "structCount": counts["structCount"],
            "enumCount": counts["enumCount"],
        },
        "guides": guides,
        "upgradeGuide": upgrade_guide,
        "upgrades": upgrades,
        "packages": packages,
        "cli": cli,
        "platforms": platforms,
        "cues": cues,
        "shaders": shaders,
        "auditChecks": audit_checks,
    }


def sync_public_files(root: pathlib.Path, sync_dir: pathlib.Path, check: bool) -> list[str]:
    errors: list[str] = []
    synced: list[str] = []
    if not check:
        sync_dir.mkdir(parents=True, exist_ok=True)
    for name in PUBLIC_SYNC_FILES:
        src = root / name
        dst = sync_dir / name
        if not src.is_file():
            errors.append(f"error: source file {src} does not exist")
            continue
        src_bytes = src.read_bytes()
        if check:
            if not dst.is_file():
                errors.append(f"error: {dst} does not exist (run without --check to sync)")
            elif dst.read_bytes() != src_bytes:
                errors.append(
                    f"error: {dst} is out of date ({dst.stat().st_size} vs {len(src_bytes)} bytes)"
                )
        else:
            dst.write_bytes(src_bytes)
            synced.append(f"{dst} ({len(src_bytes):,} bytes)")
    if errors:
        for err in errors:
            sys.stderr.write(f"{err}\n")
        raise SystemExit(1)
    return synced


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate deterministic web docs JSON from zrowui source.")
    parser.add_argument(
        "--root",
        type=pathlib.Path,
        default=pathlib.Path(__file__).resolve().parent.parent,
        help="Path to zrowui repository root.",
    )
    parser.add_argument(
        "--out",
        type=pathlib.Path,
        required=True,
        help="Output JSON file path.",
    )
    parser.add_argument(
        "--sync-public",
        type=pathlib.Path,
        default=None,
        help="Directory to sync llms.txt, llms-full.txt, and UPGRADE.txt into (checked byte-for-byte with --check).",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Verify that --out (and --sync-public files, if set) match freshly generated output byte-for-byte.",
    )
    parser.add_argument(
        "--repo-url",
        default=DEFAULT_REPO_URL,
        help="Repository URL recorded in the manifest.",
    )
    args = parser.parse_args(argv)

    root = args.root.resolve()
    out_path = args.out.resolve()
    sync_dir = args.sync_public.resolve() if args.sync_public is not None else None

    manifest = generate_manifest(root, args.repo_url)
    rendered = json.dumps(manifest, indent=2, sort_keys=False, ensure_ascii=False) + "\n"

    if args.check:
        failed = False
        if not out_path.is_file():
            sys.stderr.write(f"error: {out_path} does not exist (run without --check to generate)\n")
            failed = True
        else:
            existing = out_path.read_text(encoding="utf-8")
            if existing != rendered:
                diff = list(
                    difflib.unified_diff(
                        existing.splitlines(keepends=True),
                        rendered.splitlines(keepends=True),
                        fromfile=str(out_path),
                        tofile="generated",
                        n=2,
                    )
                )
                preview = "".join(diff[:40])
                sys.stderr.write(
                    f"error: {out_path} is out of date ({len(existing.encode('utf-8'))} vs {len(rendered.encode('utf-8'))} bytes)\n"
                    f"{preview}"
                )
                if len(diff) > 40:
                    sys.stderr.write(f"... ({len(diff) - 40} more diff lines)\n")
                failed = True
        if sync_dir is not None:
            try:
                sync_public_files(root, sync_dir, check=True)
            except SystemExit:
                failed = True
        return 1 if failed else 0

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(rendered, encoding="utf-8")
    stats = manifest["stats"]
    size_bytes = len(rendered.encode("utf-8"))
    print(
        f"{out_path}: {size_bytes:,} bytes | "
        f"{stats['packageCount']} pkgs, {stats['appCount']} apps, {stats['skillCount']} skills, "
        f"{stats['cliCommandCount']} cli, {stats['publicFnCount']} pub fn ({stats['documentedFnCount']} doc), "
        f"{stats['structCount']} structs, {stats['enumCount']} enums"
    )
    if sync_dir is not None:
        synced = sync_public_files(root, sync_dir, check=False)
        for item in synced:
            print(f"synced: {item}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
