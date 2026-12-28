#!/usr/bin/env python3
"""Deterministic generator for zrowui's official Sliders icon & brand kit.

Outputs:
  - icon-1024.png            (Dark / default 15x15 ceramic mosaic master)
  - icon-light-1024.png      (Light variant 15x15 ceramic mosaic master)
  - icon-tinted-1024.png     (Crisp monochrome pearl sliders on transparent canvas)
  - icon-512.png, icon-192.png, apple-touch-icon.png (180x180), favicon-32.png
  - favicon.ico              (multi-size 16/32/48 ICO)
  - favicon.svg              (crisp vector icon for modern browsers)
  - logo.svg                 (compact transparent SVG mark for dark UIs / headers)
  - logo-mono.svg            (single-color currentColor mark for docs / watermarks)
  - AppIcon.icns, Assets.car (compiled via `xcrun actool` on macOS when available)
"""
import json
import shutil
import subprocess
import tempfile
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFilter

S = 1024
N = 15

SLIDERS = [
    # (col, fill_top_row, knob_row, fill_rgb_dark, fill_rgb_light)
    (3, 7, 6, (252, 128, 72), (242, 114, 56)),   # coral / orange
    (7, 4, 3, (78, 178, 255), (46, 140, 238)),   # ice blue
    (11, 9, 8, (88, 226, 176), (42, 186, 138)),  # mint / emerald
]


def render_mosaic(grid_rgb: np.ndarray, out_size: int = S, bg_bevel: float = 0.68,
                  seed: int = 114, grout_factor: float = 0.72) -> Image.Image:
    n = grid_rgb.shape[0]
    rng = np.random.default_rng(seed)
    coords = np.linspace(0, n, out_size, endpoint=False, dtype=np.float32)
    gx_i = np.clip(np.floor(coords).astype(np.int32), 0, n - 1)
    gy_i = np.clip(np.floor(coords).astype(np.int32), 0, n - 1)
    FX = (coords - gx_i)[None, :]
    FY = (coords - gy_i)[:, None]

    jitter = rng.uniform(-2.6, 2.6, size=(n, n, 1)).astype(np.float32)
    base_grid = np.clip(grid_rgb + jitter, 0, 255)
    base = base_grid[gy_i[:, None], gx_i[None, :]]

    edge_dist = np.minimum(np.minimum(FX, 1.0 - FX), np.minimum(FY, 1.0 - FY))
    r_c = 0.075
    cx = np.maximum(0.0, np.abs(FX - 0.5) - (0.5 - r_c))
    cy = np.maximum(0.0, np.abs(FY - 0.5) - (0.5 - r_c))
    corner_d = np.sqrt(cx * cx + cy * cy)
    seam_w = 0.025
    tile_mask = np.minimum(
        np.clip((edge_dist - 0.008) / seam_w, 0.0, 1.0),
        np.clip((r_c - corner_d) / (seam_w * 0.9), 0.0, 1.0),
    )

    top_hi = np.clip(1.0 - FY * 6.2, 0.0, 1.0) * tile_mask
    left_hi = np.clip(1.0 - FX * 6.2, 0.0, 1.0) * tile_mask
    bot_sh = np.clip(1.0 - (1.0 - FY) * 5.8, 0.0, 1.0) * tile_mask
    right_sh = np.clip(1.0 - (1.0 - FX) * 5.8, 0.0, 1.0) * tile_mask
    dome = 1.0 - 0.065 * bg_bevel * ((FX - 0.36) ** 2 + (FY - 0.32) ** 2)

    col = base * dome[..., None]
    col += (top_hi[..., None] * 26.0 + left_hi[..., None] * 17.0) * bg_bevel
    col -= (bot_sh[..., None] * 28.0 + right_sh[..., None] * 19.0) * bg_bevel
    col = col * tile_mask[..., None] + (base * grout_factor) * (1.0 - tile_mask[..., None])

    return Image.fromarray(np.clip(col, 0, 255).astype(np.uint8), mode="RGB").convert("RGBA")


def composite_raised(bg: Image.Image, cells, out_size: int = S, seed: int = 114,
                     shadow_alpha: int = 140, shadow_blur: int = 12,
                     shadow_dy: int = 12, shadow_dx: int = 4) -> Image.Image:
    layer = np.zeros((out_size, out_size, 4), dtype=np.uint8)
    tile_px = out_size / N
    rng = np.random.default_rng(seed)

    for gx, gy, rgb, kind in cells:
        x0 = int(round(gx * tile_px))
        y0 = int(round(gy * tile_px))
        x1 = int(round((gx + 1) * tile_px))
        y1 = int(round((gy + 1) * tile_px))
        tw, th = x1 - x0, y1 - y0
        yy, xx = np.mgrid[0:th, 0:tw].astype(np.float32)
        xx /= max(1, tw - 1)
        yy /= max(1, th - 1)

        gap, rc = 0.020, 0.095
        ed = np.minimum(np.minimum(xx, 1.0 - xx), np.minimum(yy, 1.0 - yy))
        cx = np.maximum(0.0, np.abs(xx - 0.5) - (0.5 - rc - gap))
        cy = np.maximum(0.0, np.abs(yy - 0.5) - (0.5 - rc - gap))
        cd = np.sqrt(cx * cx + cy * cy)
        alpha = np.minimum(
            np.clip((ed - gap) / 0.025, 0.0, 1.0),
            np.clip((rc - cd) / 0.025, 0.0, 1.0),
        )

        top_hi = np.clip(1.0 - yy * 5.8, 0.0, 1.0)
        left_hi = np.clip(1.0 - xx * 5.8, 0.0, 1.0)
        bot_sh = np.clip(1.0 - (1.0 - yy) * 5.2, 0.0, 1.0)
        right_sh = np.clip(1.0 - (1.0 - xx) * 5.2, 0.0, 1.0)
        dome = 1.0 - 0.10 * ((xx - 0.34) ** 2 + (yy - 0.30) ** 2)

        dv = float(rng.uniform(-2.6, 2.6))
        base = np.array(rgb, dtype=np.float32) + dv
        if kind == "track":
            col = base[None, None, :] * dome[..., None]
            col += (top_hi[..., None] * 18.0 + left_hi[..., None] * 12.0)
            col -= (bot_sh[..., None] * 24.0 + right_sh[..., None] * 16.0)
        elif kind == "knob":
            col = base[None, None, :] * dome[..., None]
            col += (top_hi[..., None] * 46.0 + left_hi[..., None] * 30.0)
            col -= (bot_sh[..., None] * 42.0 + right_sh[..., None] * 26.0)
        else:
            col = base[None, None, :] * dome[..., None]
            col += (top_hi[..., None] * 40.0 + left_hi[..., None] * 26.0)
            col -= (bot_sh[..., None] * 42.0 + right_sh[..., None] * 28.0)

        col_u8 = np.clip(col, 0, 255).astype(np.uint8)
        al_f = np.clip(alpha, 0.0, 1.0)[..., None]
        patch = layer[y0:y1, x0:x1]
        dst_a = patch[..., 3:4].astype(np.float32) / 255.0
        out_a = al_f + dst_a * (1.0 - al_f)
        safe_a = np.where(out_a > 1e-5, out_a, 1.0)
        out_rgb = (col_u8.astype(np.float32) * al_f + patch[..., :3].astype(np.float32) * dst_a * (1.0 - al_f)) / safe_a
        patch[..., :3] = np.clip(out_rgb, 0, 255).astype(np.uint8)
        patch[..., 3] = np.clip(out_a[..., 0] * 255.0, 0, 255).astype(np.uint8)

    fg = Image.fromarray(layer, mode="RGBA")
    if shadow_alpha > 0:
        a = fg.split()[3]
        sh1 = Image.new("RGBA", (out_size, out_size), (0, 0, 0, 0))
        sh1.paste((8, 12, 24, shadow_alpha), (shadow_dx, shadow_dy), a)
        sh1 = sh1.filter(ImageFilter.GaussianBlur(shadow_blur))
        sh2 = Image.new("RGBA", (out_size, out_size), (0, 0, 0, 0))
        sh2.paste((6, 10, 20, int(shadow_alpha * 0.78)), (shadow_dx // 2, shadow_dy // 3), a)
        sh2 = sh2.filter(ImageFilter.GaussianBlur(max(2, shadow_blur // 3)))
        bg = Image.alpha_composite(bg, sh1)
        bg = Image.alpha_composite(bg, sh2)
    return Image.alpha_composite(bg, fg)


def grad_bg(top, mid, bot) -> np.ndarray:
    g = np.zeros((N, N, 3), dtype=np.float32)
    ct, cm, cb = np.array(top, np.float32), np.array(mid, np.float32), np.array(bot, np.float32)
    for r in range(N):
        t = r / (N - 1)
        g[r, :] = ct * (1 - t / 0.5) + cm * (t / 0.5) if t < 0.5 else cm * (1 - (t - 0.5) / 0.5) + cb * ((t - 0.5) / 0.5)
    return g


def add_subtle_glows(canvas: Image.Image, dark: bool = True) -> Image.Image:
    sz = canvas.width
    strength = 0.20 if dark else 0.10
    for col, _, knob_r, rgb_d, rgb_l in SLIDERS:
        rgb = rgb_d if dark else rgb_l
        cx_n = (col + 0.5) / N
        cy_n = (knob_r + 1.5) / N
        yy, xx = np.mgrid[0:sz, 0:sz].astype(np.float32) / sz
        d = np.sqrt((xx - cx_n) ** 2 + (yy - cy_n) ** 2) / 0.28
        a = np.exp(-(d ** 2) * 1.8) * strength
        layer = Image.new("RGBA", (sz, sz), (*rgb, 0))
        layer.putalpha(Image.fromarray(np.clip(a * 255, 0, 255).astype(np.uint8), mode="L"))
        canvas = Image.alpha_composite(canvas, layer)
    return canvas


def render_sliders_dark() -> Image.Image:
    g = grad_bg((30, 34, 48), (38, 44, 62), (22, 26, 38))
    c = render_mosaic(g, bg_bevel=0.68, seed=114, grout_factor=0.68)
    c = add_subtle_glows(c, dark=True)
    cells = []
    for col, fill_top, knob_r, rgb_d, _ in SLIDERS:
        for r in range(2, 13):
            cells.append((col, r, (56, 64, 88), "track"))
        for r in range(fill_top, 13):
            cells.append((col, r, rgb_d, "fill"))
        for c_off in (-1, 0, 1):
            cells.append((col + c_off, knob_r, (250, 252, 255), "knob"))
    return composite_raised(c, cells, seed=114, shadow_alpha=145).convert("RGB")


def render_sliders_light() -> Image.Image:
    g = grad_bg((248, 249, 252), (238, 242, 248), (224, 230, 242))
    c = render_mosaic(g, bg_bevel=0.60, seed=114, grout_factor=0.84)
    c = add_subtle_glows(c, dark=False)
    cells = []
    for col, fill_top, knob_r, _, rgb_l in SLIDERS:
        for r in range(2, 13):
            cells.append((col, r, (198, 206, 224), "track"))
        for r in range(fill_top, 13):
            cells.append((col, r, rgb_l, "fill"))
        for c_off in (-1, 0, 1):
            cells.append((col + c_off, knob_r, (34, 40, 62), "knob"))
    return composite_raised(c, cells, seed=114, shadow_alpha=105).convert("RGB")


def render_sliders_tinted() -> Image.Image:
    """Monochrome pearl-white sliders on transparent background for macOS Tinted / Clear & iOS."""
    bg = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    cells = []
    for col, fill_top, knob_r, _, _ in SLIDERS:
        for r in range(2, 13):
            if r < knob_r:
                cells.append((col, r, (190, 198, 214), "track"))
            elif r > knob_r:
                cells.append((col, r, (242, 246, 252), "fill"))
        for c_off in (-1, 0, 1):
            cells.append((col + c_off, knob_r, (255, 255, 255), "knob"))
    return composite_raised(bg, cells, seed=114, shadow_alpha=0)


def round_squircle(img: Image.Image, radius_frac: float = 0.22) -> Image.Image:
    sz = img.width
    mask = Image.new("L", (sz, sz), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, sz - 1, sz - 1], radius=int(sz * radius_frac), fill=255)
    out = Image.new("RGBA", (sz, sz), (0, 0, 0, 0))
    out.paste(img, (0, 0), mask)
    return out


FAVICON_SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="64" height="64">
  <title>zrowui</title>
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1">
      <stop offset="0%" stop-color="#22273a"/>
      <stop offset="52%" stop-color="#262c3e"/>
      <stop offset="100%" stop-color="#161a26"/>
    </linearGradient>
    <linearGradient id="seam" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="rgba(255,255,255,0.06)"/>
      <stop offset="100%" stop-color="rgba(0,0,0,0.16)"/>
    </linearGradient>
  </defs>
  <rect width="64" height="64" rx="14" fill="url(#bg)"/>
  <rect x="0.75" y="0.75" width="62.5" height="62.5" rx="13.25" fill="none" stroke="url(#seam)" stroke-width="1.5"/>
  <!-- Left slider: coral / orange -->
  <rect x="14" y="10" width="6" height="44" rx="3" fill="#3a425b"/>
  <rect x="14" y="29" width="6" height="25" rx="3" fill="#fc8048"/>
  <rect x="10" y="25" width="14" height="6.5" rx="2.5" fill="#fafcff"/>
  <!-- Middle slider: ice blue -->
  <rect x="29" y="10" width="6" height="44" rx="3" fill="#3a425b"/>
  <rect x="29" y="17" width="6" height="37" rx="3" fill="#4eb2ff"/>
  <rect x="25" y="13" width="14" height="6.5" rx="2.5" fill="#fafcff"/>
  <!-- Right slider: mint / emerald -->
  <rect x="44" y="10" width="6" height="44" rx="3" fill="#3a425b"/>
  <rect x="44" y="38" width="6" height="16" rx="3" fill="#58e2b0"/>
  <rect x="40" y="34" width="14" height="6.5" rx="2.5" fill="#fafcff"/>
</svg>
"""

LOGO_SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="64" height="64">
  <title>zrowui</title>
  <!-- Left slider: coral / orange -->
  <rect x="11" y="6" width="8" height="52" rx="4" fill="#3a425b"/>
  <rect x="11" y="28" width="8" height="30" rx="4" fill="#fc8048"/>
  <rect x="6" y="23" width="18" height="8" rx="3" fill="#fafcff"/>
  <!-- Middle slider: ice blue -->
  <rect x="28" y="6" width="8" height="52" rx="4" fill="#3a425b"/>
  <rect x="28" y="16" width="8" height="42" rx="4" fill="#4eb2ff"/>
  <rect x="23" y="11" width="18" height="8" rx="3" fill="#fafcff"/>
  <!-- Right slider: mint / emerald -->
  <rect x="45" y="6" width="8" height="52" rx="4" fill="#3a425b"/>
  <rect x="45" y="39" width="8" height="19" rx="4" fill="#58e2b0"/>
  <rect x="40" y="34" width="18" height="8" rx="3" fill="#fafcff"/>
</svg>
"""

LOGO_MONO_SVG = """<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 64 64" width="64" height="64" fill="currentColor">
  <title>zrowui</title>
  <rect x="11" y="6" width="8" height="15" rx="4" opacity="0.35"/>
  <rect x="11" y="33" width="8" height="25" rx="4"/>
  <rect x="6" y="23" width="18" height="8" rx="3"/>

  <rect x="28" y="6" width="8" height="3" rx="1.5" opacity="0.35"/>
  <rect x="28" y="21" width="8" height="37" rx="4"/>
  <rect x="23" y="11" width="18" height="8" rx="3"/>

  <rect x="45" y="6" width="8" height="26" rx="4" opacity="0.35"/>
  <rect x="45" y="44" width="8" height="14" rx="4"/>
  <rect x="40" y="34" width="18" height="8" rx="3"/>
</svg>
"""


def compile_macos_assets(dark_png: Path, light_png: Path, tinted_png: Path, out_icns: Path, out_car: Path):
    if shutil.which("xcrun") is None:
        return
    tmp = Path(tempfile.mkdtemp(prefix="zrowui-actool-"))
    try:
        icon_dir = tmp / "AppIcon.icon"
        (icon_dir / "Assets").mkdir(parents=True)
        shutil.copy(dark_png, icon_dir / "Assets/dark.png")
        shutil.copy(light_png, icon_dir / "Assets/light.png")
        shutil.copy(tinted_png, icon_dir / "Assets/tinted.png")
        icon_json = {
            "fill": {"solid": "extended-srgb:0.11,0.13,0.19,1.0"},
            "groups": [
                {
                    "layers": [
                        {
                            "image-name": "light.png",
                            "name": "light",
                            "hidden-specializations": [
                                {"value": False},
                                {"appearance": "dark", "value": True},
                                {"appearance": "tinted", "value": True},
                            ],
                        },
                        {
                            "image-name": "dark.png",
                            "name": "dark",
                            "hidden-specializations": [
                                {"value": True},
                                {"appearance": "dark", "value": False},
                                {"appearance": "tinted", "value": True},
                            ],
                        },
                        {
                            "image-name": "tinted.png",
                            "name": "tinted",
                            "hidden-specializations": [
                                {"value": True},
                                {"appearance": "tinted", "value": False},
                            ],
                        },
                    ],
                    "shadow": {"kind": "none", "opacity": 0.0},
                    "translucency": {"enabled": False, "value": 0.0},
                }
            ],
            "supported-platforms": {"squares": "shared"},
        }
        (icon_dir / "icon.json").write_text(json.dumps(icon_json, indent=2) + "\n")
        compiled = tmp / "compiled"
        compiled.mkdir()
        res = subprocess.run([
            "xcrun", "actool", str(icon_dir),
            "--compile", str(compiled),
            "--output-format", "human-readable-text",
            "--warnings", "--errors",
            "--app-icon", "AppIcon",
            "--include-all-app-icons",
            "--enable-on-demand-resources", "NO",
            "--development-region", "en",
            "--target-device", "mac",
            "--minimum-deployment-target", "14.0",
            "--platform", "macosx",
            "--output-partial-info-plist", str(compiled / "Info.plist"),
        ], capture_output=True, text=True)
        if res.returncode == 0 and (compiled / "Assets.car").exists():
            shutil.copy(compiled / "Assets.car", out_car)
            shutil.copy(compiled / "AppIcon.icns", out_icns)
            print(f"compiled {out_car.name} ({out_car.stat().st_size // 1024} KB), {out_icns.name} ({out_icns.stat().st_size // 1024} KB)")
        else:
            print(f"actool skipped/failed (rc={res.returncode}): {res.stderr.strip()[:200]}")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def generate_kit(assets_dir: Path, compile_car: bool = True):
    assets_dir.mkdir(parents=True, exist_ok=True)
    dark = render_sliders_dark()
    light = render_sliders_light()
    tinted = render_sliders_tinted()

    dark_path = assets_dir / "icon-1024.png"
    light_path = assets_dir / "icon-light-1024.png"
    tinted_path = assets_dir / "icon-tinted-1024.png"
    dark.save(dark_path, optimize=True)
    light.save(light_path, optimize=True)
    tinted.save(tinted_path, optimize=True)

    # Web/PWA/favicon raster exports (dark squircle master)
    sq = round_squircle(dark.convert("RGBA"), 0.22)
    dark.resize((512, 512), Image.Resampling.LANCZOS).save(assets_dir / "icon-512.png", optimize=True)
    dark.resize((192, 192), Image.Resampling.LANCZOS).save(assets_dir / "icon-192.png", optimize=True)
    dark.resize((180, 180), Image.Resampling.LANCZOS).save(assets_dir / "apple-touch-icon.png", optimize=True)
    sq.resize((32, 32), Image.Resampling.LANCZOS).save(assets_dir / "favicon-32.png", optimize=True)
    sq.resize((48, 48), Image.Resampling.LANCZOS).save(
        assets_dir / "favicon.ico",
        format="ICO",
        sizes=[(16, 16), (32, 32), (48, 48)],
    )

    (assets_dir / "favicon.svg").write_text(FAVICON_SVG)
    (assets_dir / "logo.svg").write_text(LOGO_SVG)
    (assets_dir / "logo-mono.svg").write_text(LOGO_MONO_SVG)

    if compile_car:
        compile_macos_assets(dark_path, light_path, tinted_path, assets_dir / "AppIcon.icns", assets_dir / "Assets.car")

    print(f"wrote zrowui Sliders asset kit -> {assets_dir}")


if __name__ == "__main__":
    out = Path(__file__).resolve().parent.parent / "assets"
    generate_kit(out, compile_car=True)
