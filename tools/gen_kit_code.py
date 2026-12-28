#!/usr/bin/env python3
"""Copies every look of app/showcase/kits.blood and kits_more.blood into kit_code.blood, so that the page shows the code it runs.

    python3 tools/gen_kit_code.py            write app/showcase/kit_code.blood
    python3 tools/gen_kit_code.py --check    exit 1 when it is out of date
"""
import pathlib
import re
import sys

DEMO = pathlib.Path(__file__).resolve().parent.parent / "app" / "showcase"
KITS = ["shadcn", "material", "beui", "ant", "chakra"]
PARTS = ["button", "switch", "slider", "tabs", "checkbox"]

source = "".join((DEMO / name).read_text() for name in ("kits.blood", "kits_more.blood"))
looks = []
for kit in KITS:
    for part in PARTS:
        found = re.search(rf"^((?:///[^\n]*\n)+fn {kit}_{part}\(.*?\n}}\n)", source, re.M | re.S)
        if not found:
            sys.exit(f"kits.blood and kits_more.blood have no documented fn {kit}_{part}")
        looks.append((f"{kit}_{part}".upper(), found.group(1).rstrip("\n")))

out = ["// Written by tools/gen_kit_code.py from kits.blood and kits_more.blood. Do not edit.", "namespace zrowui_showcase", ""]
for name, text in looks:
    body = text.replace("\\", "\\\\").replace("$", "$$")
    out.append(f'const {name}_CODE: str = """\n{body}\n"""\n')
out.append("/// The source of a look: `kit * 5 + part`.\npub fn kit_code(at: u32) -> str {\n    match at {")
for i, (name, _) in enumerate(looks[:-1]):
    out.append(f"        {i}u32 => {name}_CODE,")
out.append(f"        _ => {looks[-1][0]}_CODE,\n    }}\n}}\n")
text = "\n".join(out)

target = DEMO / "kit_code.blood"
if "--check" in sys.argv:
    if not target.exists() or target.read_text() != text:
        sys.exit("app/showcase/kit_code.blood is out of date: run python3 tools/gen_kit_code.py")
else:
    target.write_text(text)
