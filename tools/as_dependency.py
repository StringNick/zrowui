#!/usr/bin/env python3
"""Keeps the engine fit to be a dependency of another project, where every package is fetched into a folder of its own.

Rights. Inside this workspace Blood asks for none of them. As a fetched dependency the engine is refused by `blood pkg add` or `blood check` unless
every edge on the way to a package says what that package needs: `allow_ffi: true` for C code, `caps` for the host. A project that uses the
engine cannot widen an edge in here, it can only agree to it.

Headers. The C code of a package cannot read a header of its neighbour, so the few that are shared are copied.
Inline assembly and the frameworks that the SDK keeps in Cryptexes are refused there too, see `embed_c.py` and `webkit_types.h`.

Also writes app/zrowui_cli/starter_rights.blood: what an app has to agree to when it uses `zrowui_ui`, for `zrowui new`.

  tools/as_dependency.py          writes what is missing
  tools/as_dependency.py --check  says what is missing, and fails
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
# What the functions of a package need of the host, apart from its tests. `blood check` in a project that fetches the engine names a missing one.
OWN = {
    "zrowui_ai_harness": {"Env", "Fs"},
    "zrowui_bench_suite": {"Fs", "Stdio"},
    "zrowui_film": {"Env", "Fs", "Process"},
    "zrowui_gpu_vulkan": {"Fs"},
    "zrowui_lane": {"Clock", "Scheduler"},
    "zrowui_measure": {"Env", "Fs", "Stdio"},
    "zrowui_mobile": {"Clock", "Env", "Fs", "Process", "Stdio"},
    "zrowui_render": {"Fs"},
    "zrowui_terminal": {"Env"},
    "zrowui_ui": {"Env", "Fs", "Scheduler", "Stdio"},
}
DEP = re.compile(r'Dep \{ name: "(zrowui_\w+)"((?:[^{}]|\{[^{}]*\})*)\}')
# From, to: byte for byte the same.
SHARED = [("pkg/host/c/zh.h", "pkg/zrowui_ui/c/zh.h"), ("pkg/host/c/zh_apple.h", "pkg/zrowui_ui/c/zh_apple.h")]
OUTSIDE = re.compile(r'^\s*#\s*(?:include|import)\s+"(\.\./[^"]+)"', re.M)
STARTER = ROOT / "app/zrowui_cli/starter_rights.blood"
CAPS = re.compile(r",?\s*caps:\s*\[([^\]]*)\]")
FORBIDDEN_C_SOURCE_EXTS = (".cc", ".cpp", ".cxx", ".mm")


def skip_ws_and_comments(text: str, i: int) -> int:
    n = len(text)
    while i < n:
        c = text[i]
        if c.isspace():
            i += 1
        elif text.startswith("//", i):
            nl = text.find("\n", i + 2)
            i = n if nl < 0 else nl + 1
        elif text.startswith("/*", i):
            i += 2
            depth = 1
            while i < n and depth > 0:
                if text.startswith("/*", i):
                    depth += 1
                    i += 2
                elif text.startswith("*/", i):
                    depth -= 1
                    i += 2
                else:
                    i += 1
        else:
            break
    return i


def read_quoted_string(text: str, i: int) -> tuple[str, int, bool] | None:
    """Reads a normal `"..."` or raw `r#*"..."#*` string starting at index `i`, returning `(value, end, has_escape)`."""
    n = len(text)
    if i < n and text[i] == '"':
        i += 1
        buf = []
        has_escape = False
        while i < n:
            ch = text[i]
            if ch == "\\" and i + 1 < n:
                has_escape = True
                buf.append(text[i + 1])
                i += 2
            elif ch == "\\":
                has_escape = True
                buf.append(ch)
                i += 1
            elif ch == '"':
                return "".join(buf), i + 1, has_escape
            else:
                buf.append(ch)
                i += 1
        return "".join(buf), n, has_escape
    if i < n and text[i] == "r":
        j = i + 1
        hashes = 0
        while j < n and text[j] == "#":
            hashes += 1
            j += 1
        if j < n and text[j] == '"':
            end_delim = '"' + ("#" * hashes)
            end = text.find(end_delim, j + 1)
            if end < 0:
                return text[j + 1 :], n, False
            return text[j + 1 : end], end + len(end_delim), False
    return None


def iter_c_sources(text: str):
    """Yields `(value, has_escape)` for every quoted string inside a real `c_sources: [...]` list."""
    n = len(text)
    i = 0
    while i < n:
        i = skip_ws_and_comments(text, i)
        if i >= n:
            break
        s = read_quoted_string(text, i)
        if s is not None:
            i = s[1]
            continue
        ch = text[i]
        if ch.isalpha() or ch == "_":
            start = i
            while i < n and (text[i].isalnum() or text[i] == "_"):
                i += 1
            if text[start:i] != "c_sources":
                continue
            j = skip_ws_and_comments(text, i)
            if j >= n or text[j] != ":":
                continue
            j = skip_ws_and_comments(text, j + 1)
            if j >= n or text[j] != "[":
                continue
            j += 1
            while j < n:
                j = skip_ws_and_comments(text, j)
                if j >= n:
                    break
                if text[j] == "]":
                    j += 1
                    break
                item = read_quoted_string(text, j)
                if item is not None:
                    yield item[0], item[2]
                    j = item[1]
                else:
                    j += 1
            i = j
        else:
            i += 1


def said(caps: set, c_code: bool) -> str:
    parts = ["caps: [" + ", ".join("." + c for c in sorted(caps)) + "]"] if caps else []
    return ", ".join(parts + (["allow_ffi: true"] if c_code else []))


def starter(files: dict, name: dict, with_c: set, need: dict) -> str:
    """The `Grant` lines of an app that depends on `zrowui_ui` alone, by the way Blood finds first, as `blood pkg add` prints them."""
    any_dep = re.compile(r'Dep \{ name: "([\w.]+)"((?:[^{}]|\{[^{}]*\})*)\}')
    text = {name[p]: t for p, t in files.items()}
    paths = {n: p.parent.relative_to(ROOT).as_posix() for p, n in name.items()}
    ways, queue, grants = {"zrowui_ui": ["zrowui_ui"]}, ["zrowui_ui"], []
    for at in queue:
        for m in any_dep.finditer(re.sub(r"test_deps: \[.*?\n    \]", "", text.get(at, ""), flags=re.S)):
            to, rest = m.group(1), m.group(2)
            if to in ways:
                continue
            ways[to] = ways[at] + [to]
            queue.append(to)
            ours = to in need
            caps = need[to] if ours else set(re.findall(r"\.(\w+)", (CAPS.search(rest) or [0, ""])[1]))
            rights = said(caps, to in with_c or "allow_ffi" in rest)
            if rights:
                via = ", ".join(f'"{w}"' for w in ways[to])
                source = f'.Git {{ url: "REPO", path: "{paths[to]}" }}' if ours else ".Blood"
                grants.append(f"Grant {{ via: [{via}], source: {source}, {rights} }},")
    lines = "\n".join("        " + g for g in sorted(grants))
    return (
        "namespace zrowui_cli\n\n// Generated by tools/as_dependency.py from the manifests. Do not edit.\n\n"
        "/// What an app allows `zrowui_ui` itself.\n"
        f"const STARTER_RIGHTS: str = r#\"{said(need['zrowui_ui'], True)}\"#\n\n"
        "/// What it allows the packages under it.\n"
        f'const STARTER_GRANTS: str = r#"{lines}"#\n'
    )


def main() -> int:
    check = "--check" in sys.argv
    files = {p: p.read_text() for p in sorted(ROOT.glob("pkg/*/package.blood")) + sorted(ROOT.glob("app/*/package.blood"))}
    name = {p: re.search(r'^    name:\s*"([^"]+)"', t, re.M).group(1) for p, t in files.items()}
    with_c = {name[p] for p, t in files.items() if re.search(r"^    ffi:", t, re.M)}
    # What a package needs, and what the packages under it need.
    need = {n: set(OWN.get(n, ())) for n in name.values()}
    under = {name[p]: {m.group(1) for m in DEP.finditer(t)} for p, t in files.items()}
    grown = True
    while grown:
        grown = False
        for n, deps in under.items():
            for d in deps:
                if not need[d] <= need[n]:
                    need[n] |= need[d]
                    grown = True
    missing = []
    for path, text in files.items():

        def give(m: re.Match) -> str:
            to, rest = m.group(1), m.group(2).rstrip()
            has = CAPS.search(rest)
            caps = set(re.findall(r"\.(\w+)", has.group(1))) if has else set()
            lacks = need[to] - caps
            c_code = to in with_c and "allow_ffi" not in rest
            if not lacks and not c_code:
                return m.group(0)
            missing.append(f"{path.relative_to(ROOT)}: {to} {'C code ' if c_code else ''}{' '.join(sorted(lacks))}")
            rest = CAPS.sub("", rest)
            if c_code:
                rest += ", allow_ffi: true"
            if caps | lacks:
                rest += ", caps: [" + ", ".join("." + c for c in sorted(caps | lacks)) + "]"
            return f'Dep {{ name: "{to}"{rest} }}'

        fixed = DEP.sub(give, text)
        if fixed != text and not check:
            path.write_text(fixed)
    for line in missing:
        print(("missing  " if check else "given  ") + line)
    for source, copy in SHARED:
        text = (ROOT / source).read_bytes()
        if not (ROOT / copy).exists() or (ROOT / copy).read_bytes() != text:
            missing.append(copy)
            print(("old  " if check else "copied  ") + copy)
            if not check:
                (ROOT / copy).write_bytes(text)
    for path, text in files.items():
        if path.parent.parent.name == "pkg":
            for src, has_escape in iter_c_sources(text):
                if has_escape:
                    print(f"{path.relative_to(ROOT)} uses backslash escape in c_sources entry '{src}'; use plain forward-slash paths")
                    return 1
                if src.lower().endswith(FORBIDDEN_C_SOURCE_EXTS):
                    print(f"{path.relative_to(ROOT)} lists C++/ObjC++ source '{src}' in c_sources; use pure C or a prebuilt library")
                    return 1
    for path in sorted(p for p in ROOT.glob("pkg/*/**/*") if p.suffix in (".c", ".h", ".m", ".mm", ".cpp")):
        package = ROOT / "pkg" / path.relative_to(ROOT / "pkg").parts[0]
        text = path.read_text(errors="replace")
        if re.search(r"^\s*#\s*(?:import|include)\s+<(?:WebKit|JavaScriptCore)/", text, re.M):
            print(f"{path.relative_to(ROOT)} reads a header of WebKit: declare the types in webkit_types.h")
            return 1
        if re.search(r"\basm\b|__asm__", text) and "#ifndef __has_embed" not in text:
            print(f"{path.relative_to(ROOT)} holds inline assembly, which Blood refuses in a fetched package")
            return 1
        for m in OUTSIDE.finditer(text):
            if not (path.parent / m.group(1)).resolve().is_relative_to(package):
                print(f"{path.relative_to(ROOT)} reads {m.group(1)}, which another project does not have beside it: add it to SHARED")
                return 1
    made = starter(files, name, with_c, need)
    if not STARTER.exists() or STARTER.read_text() != made:
        missing.append(str(STARTER.relative_to(ROOT)))
        print(("old  " if check else "written  ") + missing[-1])
        if not check:
            STARTER.write_text(made)
    return 1 if check and missing else 0


sys.exit(main())
