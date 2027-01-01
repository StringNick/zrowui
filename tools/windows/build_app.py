#!/usr/bin/env python3
"""Builds the Windows program (x64) of an app that fetches zrowui as a dependency, on a Mac or Linux.

Blood takes no C++ from a fetched package, and the text engine has some for Windows. A member of the workspace may have it. So this lays a copy of this
checkout in the target folder of the app, puts a copy of the app in it as one more member, and builds that. The app itself is left as it is.

  tools/windows/build_app.py ~/hello/app                        a release, in ~/hello/target/app.exe
  tools/windows/build_app.py ~/hello/app -o hello.exe --dev     a quicker one that keeps a console for what the program prints
  tools/windows/build_app.py ~/hello/app --beside ~/hello/assets      for an app that embeds files of a folder next to it

Check out the version of zrowui that the app names first. Needs zig 0.17 or newer, in ZIG or on the path, and a C compiler for this computer.
"""
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
SOURCE = re.compile(r'source:\s*\.Git\s*\{[^{}]*zrowui(?:\.git)?"[^{}]*\}\s*,?')
GRANT = re.compile(r'Grant\s*\{(?:[^{}]|\{[^{}]*\})*\}')
IGNORE = shutil.ignore_patterns("target", ".git", "node_modules")


def workspace_of(app: Path) -> Path:
    for at in [app, *app.parents]:
        if (at / "workspace.blood").is_file():
            return at
    sys.exit(f"{app} is in no Blood workspace")


def blood_grants(workspace: str) -> list:
    """What an app allows the packages of Blood, as its copy has to. A member allows its own dependencies itself, and Blood refuses to hear that twice.
    So the way to a package begins behind the members, and one that is a single step long is left out."""
    out = []
    for grant in GRANT.findall(workspace):
        way = re.search(r"via:\s*\[([^\]]*)\]", grant)
        if not way or not re.search(r"source:\s*\.Blood", grant):
            continue
        names = re.findall(r'"([^"]+)"', way[1])
        while names and names[0].startswith("zrowui_"):
            names.pop(0)
        short = grant[: way.start(1)] + ", ".join(f'"{n}"' for n in names) + grant[way.end(1) :]
        if len(names) > 1 and short not in out:
            out.append(short)
    return out


def lay(tree: Path, app: Path, beside: list) -> str:
    """Fills `tree` with this checkout, as it is on the disk, and with the app. Gives the member that the app is."""
    shutil.rmtree(tree, ignore_errors=True)
    listed = subprocess.run(["git", "ls-files", "-z", "--cached", "--others", "--exclude-standard"], cwd=ROOT, check=True, capture_output=True).stdout
    for name in filter(None, listed.decode().split("\0")):
        here, there = ROOT / name, tree / name
        if here.is_symlink() or here.is_file():
            there.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(here, there, follow_symlinks=False)
    member = f"outside/{app.name}"
    for folder in [app, *beside]:
        shutil.copytree(folder, tree / "outside" / folder.name, ignore=IGNORE)

    # The packages of zrowui come from beside the app, and not from git.
    manifest = tree / member / "package.blood"
    manifest.write_text(SOURCE.sub("", manifest.read_text()))

    grants = blood_grants((workspace_of(app) / "workspace.blood").read_text())
    ours = tree / "workspace.blood"
    text = ours.read_text()
    if "grants:" in text:
        sys.exit("the workspace of zrowui has grants of its own now: teach tools/windows/build_app.py to add to them")
    text = text.replace("members: [", f'members: [\n        "{member}",', 1)
    ours.write_text(text[: text.rindex("}")] + "    grants: [\n" + "".join(f"        {g},\n" for g in grants) + "    ],\n}\n")
    return member


def without_console(exe: Path) -> None:
    """Marks a program as one with windows, so that Windows opens no console beside them."""
    with exe.open("r+b") as f:
        f.seek(0x3C)
        at = struct.unpack("<I", f.read(4))[0]
        f.seek(at)
        if f.read(4) != b"PE\0\0":
            sys.exit(f"{exe} is no Windows program")
        f.seek(at + 0x5C)
        f.write(struct.pack("<H", 2))


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("app", type=Path, help="the folder with the package.blood of the app")
    p.add_argument("-o", dest="out", type=Path)
    p.add_argument("--dev", action="store_true")
    p.add_argument("--beside", type=Path, action="append", default=[], metavar="FOLDER")
    a = p.parse_args()
    app = a.app.resolve()
    beside = [b.resolve() for b in a.beside]
    if not (app / "package.blood").is_file():
        sys.exit(f"{app} has no package.blood")
    for b in beside:
        if not b.is_dir():
            sys.exit(f"{b} is no folder")
    zig = os.environ.get("ZIG") or shutil.which("zig")
    if not zig:
        sys.exit("zig is missing: get it from https://ziglang.org/download and put it on the path, or name it in ZIG")
    target = workspace_of(app) / "target"
    out = (a.out or target / f"{app.name}.exe").resolve()
    out.parent.mkdir(parents=True, exist_ok=True)
    tree = target / "zrowui-windows"
    member = lay(tree, app, beside)
    cc = tree / "wincc"
    subprocess.run([os.environ.get("CC", "cc"), "-O1", str(tree / "tools/windows/cc.c"), "-o", str(cc)], check=True)
    env = {**os.environ, "ZIG": zig, "BLOOD_CC": str(cc)}
    for step in (["pkg", "lock"], ["build", member, "--dev" if a.dev else "--release", "--target", "windows-x64", "-o", str(out)]):
        if subprocess.run(["blood", *step], cwd=tree, env=env).returncode:
            sys.exit(1)
    if not a.dev:
        without_console(out)
    print(out)


if __name__ == "__main__":
    main()
