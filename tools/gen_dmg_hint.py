#!/usr/bin/env python3
"""Draws the words of the installer window into pkg/pack/dmg_hint.blood.

The packer has no text engine, so the line is kept as a picture: white with the letters in its alpha, at 2x.
Needs Pillow and InterVariable.ttf (OFL): python3 tools/gen_dmg_hint.py <InterVariable.ttf>
"""
import base64, io, pathlib, sys
from PIL import Image, ImageDraw, ImageFont

TEXT = "Drag to Applications to install"
font = ImageFont.truetype(sys.argv[1], 34)
font.set_variation_by_axes([{b"Optical Size": 32, b"Weight": 500}.get(a["name"], a["default"]) for a in font.get_variation_axes()])
box = font.getbbox(TEXT)
w, h = box[2] - box[0] + 4, box[3] - box[1] + 4
mask = Image.new("L", (w, h), 0)
ImageDraw.Draw(mask).text((2 - box[0], 2 - box[1]), TEXT, fill=255, font=font)
img = Image.new("RGBA", (w, h), (255, 255, 255, 0))
img.putalpha(mask)
buf = io.BytesIO()
img.save(buf, "PNG", optimize=True)
out = pathlib.Path(__file__).resolve().parent.parent / "pkg/pack/dmg_hint.blood"
out.write_text(f'''namespace zrowui_pack

// Made by tools/gen_dmg_hint.py, do not edit. "{TEXT}" in Inter (OFL), {w} x {h}, a PNG in Base64.

const DMG_HINT_PNG: str = "{base64.b64encode(buf.getvalue()).decode()}"
''')
print(f"{out.name}: {w} x {h}, {len(buf.getvalue())} bytes")
