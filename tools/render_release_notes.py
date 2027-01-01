#!/usr/bin/env python3
"""Render formatted GitHub Release notes for zrowui from upgrades/vX.Y.Z.txt, built assets, and commit changelog.

Usage:
  python3 tools/render_release_notes.py \
    --tag v0.4.3 \
    --upgrade upgrades/v0.4.3.txt \
    --assets dist/release-assets \
    --out dist/notes.md \
    [--prev-tag v0.4.2] \
    [--commits-md dist/commits.md] \
    [--repo StringNick/zrowui] \
    [--prerelease] \
    [--macos-signed true|false]
"""

from __future__ import annotations

import argparse
import hashlib
import re
from pathlib import Path


KNOWN_SECTIONS = {
    "Breaking Changes",
    "Renamed / Removed Symbols",
    "Before -> After Migration",
    "New Features & Fixes",
    "Remote Dependency Pin",
    "Verify",
}

ASSET_DESCRIPTIONS = {
    "zrowui-macos-arm64.tar.gz": "CLI (`zrowui`) — macOS arm64 (Apple silicon)",
    "zrowui-linux-x86_64.tar.gz": "CLI (`zrowui`) — Linux x86_64",
    "zrowui-linux-arm64.tar.gz": "CLI (`zrowui`) — Linux arm64",
    "zrowui-windows-x86_64.zip": "CLI (`zrowui.exe`) — Windows x86_64",
    "libzrowui-macos-arm64.tar.gz": "C ABI library (`libzrowui.dylib` + `zrowui.h`) — macOS arm64",
    "libzrowui-linux-x86_64.tar.gz": "C ABI library (`libzrowui.so` + `zrowui.h`) — Linux x86_64",
    "libzrowui-linux-arm64.tar.gz": "C ABI library (`libzrowui.so` + `zrowui.h`) — Linux arm64",
    "libzrowui-windows-x86_64.zip": "C ABI library (`zrowui.dll` + `zrowui.h`) — Windows x86_64",
    "zrowui-harfbuzz-windows-x64.zip": "Prebuilt HarfBuzz static lib (`zrowui_harfbuzz.lib`) — Windows x64",
    "zrowui_demo.wasm": "Web demo module (WASM32 + WebGL2)",
}


def human_size(num: int) -> str:
    if num >= 1024 * 1024:
        return f"{num / (1024 * 1024):.1f} MiB"
    if num >= 1024:
        return f"{num / 1024:.1f} KiB"
    return f"{num} B"


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_upgrade(text: str) -> tuple[dict[str, str], dict[str, list[str]]]:
    meta: dict[str, str] = {}
    sections: dict[str, list[str]] = {}
    current: str | None = None

    for raw_line in text.splitlines():
        line = raw_line.rstrip()
        if current is None and line.endswith(":"):
            header = line[:-1].strip()
            if header in KNOWN_SECTIONS:
                current = header
                sections.setdefault(current, [])
                continue
        if current is not None and line.endswith(":"):
            header = line[:-1].strip()
            if header in KNOWN_SECTIONS:
                current = header
                sections.setdefault(current, [])
                continue
        if current is None:
            m = re.match(r"^(Version|From|Blood Toolchain|ABI Hashes):\s*(.+)$", line)
            if m:
                meta[m.group(1)] = m.group(2).strip()
        else:
            sections[current].append(line)

    for k, lines in list(sections.items()):
        while lines and not lines[0].strip():
            lines.pop(0)
        while lines and not lines[-1].strip():
            lines.pop()
    return meta, sections


def section_is_none(lines: list[str]) -> bool:
    cleaned = [l.strip().lstrip("-").strip().lower() for l in lines if l.strip()]
    return not cleaned or cleaned in (["none"], ["none."], ["unchanged"], ["unchanged."])


def render_assets_table(assets_dir: Path) -> str:
    files = sorted(
        p for p in assets_dir.iterdir()
        if p.is_file() and not p.name.endswith(".sha256")
    )
    if not files:
        return "_No prebuilt archives attached._\n"

    rows = [
        "| Asset | Contents | Size | SHA-256 |",
        "| --- | --- | ---: | --- |",
    ]
    for p in files:
        desc = ASSET_DESCRIPTIONS.get(p.name, p.name)
        digest_file = assets_dir / f"{p.name}.sha256"
        if digest_file.exists():
            digest = digest_file.read_text().strip().split()[0]
        else:
            digest = sha256_file(p)
        rows.append(f"| `{p.name}` | {desc} | {human_size(p.stat().st_size)} | `{digest}` |")
    return "\n".join(rows) + "\n"


def render_body(
    tag: str,
    repo: str,
    meta: dict[str, str],
    sections: dict[str, list[str]],
    assets_dir: Path | None,
    prev_tag: str,
    commits_md: str,
    prerelease: bool,
    macos_signed: str,
) -> str:
    version = tag.removeprefix("v")
    parts: list[str] = []

    if prerelease:
        parts.append("> **Prerelease:** this build is published for testing and does not update `latest`.")
        parts.append("")

    # Compact metadata summary
    meta_bits: list[str] = []
    if "Blood Toolchain" in meta:
        meta_bits.append(f"**Blood:** `{meta['Blood Toolchain']}`")
    if "ABI Hashes" in meta:
        meta_bits.append(f"**ABI:** {meta['ABI Hashes']}")
    if prev_tag:
        meta_bits.append(f"**From:** `{prev_tag}`")
    if macos_signed == "true":
        meta_bits.append("**macOS binaries:** Developer ID signed & notarized")
    elif macos_signed == "false":
        meta_bits.append("**macOS binaries:** unsigned (configure Apple Developer ID secrets in `release` environment to sign)")
    if meta_bits:
        parts.append(" · ".join(meta_bits))
        parts.append("")

    # Highlights / New Features & Fixes
    features = sections.get("New Features & Fixes", [])
    if features and not section_is_none(features):
        parts.append("### Highlights")
        parts.append("")
        parts.extend(features)
        parts.append("")

    # Breaking Changes + Migration
    breaking = sections.get("Breaking Changes", [])
    renamed = sections.get("Renamed / Removed Symbols", [])
    migration = sections.get("Before -> After Migration", [])
    if (breaking and not section_is_none(breaking)) or (renamed and not section_is_none(renamed)):
        parts.append("### Breaking Changes")
        parts.append("")
        if breaking and not section_is_none(breaking):
            parts.extend(breaking)
            parts.append("")
        if renamed and not section_is_none(renamed):
            parts.append("**Renamed / Removed Symbols**")
            parts.append("")
            parts.extend(renamed)
            parts.append("")
        if migration and not section_is_none(migration):
            parts.append("<details>")
            parts.append("<summary><b>Before → After Migration</b></summary>")
            parts.append("")
            parts.extend(migration)
            parts.append("")
            parts.append("</details>")
            parts.append("")

    # Install quickstart
    parts.append("### Install")
    parts.append("")
    parts.append("```sh")
    parts.append("# macOS arm64 / Linux (x86_64, arm64)")
    parts.append(f"ZROWUI_VERSION={version} curl -fsSL https://ui.zrow.dev/install.sh | sh")
    parts.append("")
    parts.append("# Add to a Blood project (exact release tag)")
    parts.append(
        f"blood pkg add github:{repo}@{tag} --name zrowui_ui --path pkg/zrowui_ui "
        "--caps Clock,Env,Fs,Scheduler,Stdio --allow-ffi"
    )
    parts.append("```")
    parts.append("")
    parts.append(
        "On **Windows x86_64**, download `zrowui-windows-x86_64.zip`, verify its `.sha256`, and extract `zrowui.exe` to a directory on `PATH`."
    )
    parts.append("")

    # Downloads table
    if assets_dir and assets_dir.exists():
        parts.append("### Downloads")
        parts.append("")
        parts.append(render_assets_table(assets_dir).rstrip("\n"))
        parts.append("")

    # Verification commands from upgrade guide
    verify = sections.get("Verify", [])
    if verify and not section_is_none(verify):
        parts.append("### Verify")
        parts.append("")
        parts.append("```sh")
        for line in verify:
            parts.append(line.lstrip("- ").rstrip() if line.startswith("- ") else line)
        parts.append("```")
        parts.append("")

    # Auto-generated commit/PR changelog
    if commits_md.strip():
        parts.append("### Full Changelog")
        parts.append("")
        parts.append(commits_md.strip())
        parts.append("")

    # Footer links
    parts.append("---")
    parts.append(f"Upgrade notes: [`upgrades/{tag}.txt`](https://github.com/{repo}/blob/{tag}/upgrades/{tag}.txt)")
    if prev_tag:
        parts.append(f"Compare changes: https://github.com/{repo}/compare/{prev_tag}...{tag}")

    return "\n".join(parts).rstrip() + "\n"


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--tag", required=True)
    ap.add_argument("--upgrade", required=True, type=Path)
    ap.add_argument("--assets", type=Path, default=None)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--prev-tag", default="")
    ap.add_argument("--commits-md", type=Path, default=None)
    ap.add_argument("--repo", default="StringNick/zrowui")
    ap.add_argument("--prerelease", action="store_true")
    ap.add_argument("--macos-signed", choices=("true", "false", ""), default="")
    args = ap.parse_args()

    meta, sections = parse_upgrade(args.upgrade.read_text(encoding="utf-8"))
    commits_md = args.commits_md.read_text(encoding="utf-8") if args.commits_md and args.commits_md.exists() else ""
    body = render_body(
        tag=args.tag,
        repo=args.repo,
        meta=meta,
        sections=sections,
        assets_dir=args.assets,
        prev_tag=args.prev_tag,
        commits_md=commits_md,
        prerelease=args.prerelease,
        macos_signed=args.macos_signed,
    )
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(body, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
