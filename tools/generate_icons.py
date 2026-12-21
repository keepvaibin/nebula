#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Generate all Nebula platform, website, installer, and reference icon assets from canonical Dark/Light masters."""

import argparse
import io
import math
import pathlib
import shutil
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont


def fit_centered(src: Image.Image, canvas_size: int, fill_ratio: float) -> Image.Image:
    """Crop transparent margins, scale proportionally to canvas_size * fill_ratio, and center on transparent canvas."""
    rgba = src.convert("RGBA")
    bbox = rgba.getbbox()
    if bbox is None:
        raise ValueError("Source icon is completely transparent")
    cropped = rgba.crop(bbox)
    cw, ch = cropped.size
    target = max(1, int(round(canvas_size * fill_ratio)))
    scale = target / max(cw, ch)
    nw = max(1, int(round(cw * scale)))
    nh = max(1, int(round(ch * scale)))
    resized = cropped.resize((nw, nh), Image.LANCZOS)
    out = Image.new("RGBA", (canvas_size, canvas_size), (0, 0, 0, 0))
    ox = (canvas_size - nw) // 2
    oy = (canvas_size - nh) // 2
    out.alpha_composite(resized, (ox, oy))
    return out


def make_monochrome(mark_rgba: Image.Image) -> Image.Image:
    """Derive a crisp pure-white monochrome silhouette preserving smooth anti-aliased alpha."""
    arr = np.array(mark_rgba.convert("RGBA"), dtype=np.uint8)
    out = np.zeros_like(arr)
    out[..., 0] = 255
    out[..., 1] = 255
    out[..., 2] = 255
    out[..., 3] = arr[..., 3]
    return Image.fromarray(out, mode="RGBA")


def make_cosmic_radial_bg(size: int) -> Image.Image:
    """Match platform/android/app/src/main/res/drawable/ic_launcher_background.xml radial cosmic navy gradient."""
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    cx = size * (62.0 / 108.0)
    cy = size * (44.0 / 108.0)
    rad = size * (86.0 / 108.0)
    t = np.clip(np.hypot(xx - cx, yy - cy) / rad, 0.0, 1.0)

    c0 = np.array([0x2B, 0x1F, 0x66], dtype=np.float32)
    c1 = np.array([0x11, 0x14, 0x37], dtype=np.float32)
    c2 = np.array([0x05, 0x06, 0x0D], dtype=np.float32)

    rgb = np.zeros((size, size, 3), dtype=np.float32)
    m = t <= 0.55
    u0 = np.clip(t / 0.55, 0.0, 1.0)[..., None]
    u1 = np.clip((t - 0.55) / 0.45, 0.0, 1.0)[..., None]
    rgb = np.where(m[..., None], c0 * (1.0 - u0) + c1 * u0, c1 * (1.0 - u1) + c2 * u1)
    return Image.fromarray(np.clip(np.round(rgb), 0, 255).astype(np.uint8), mode="RGB")


def write_png_ico(src: Image.Image, out_path: pathlib.Path, sizes: list[int], fill_ratio: float = 0.88) -> None:
    """Write a multi-resolution PNG-encoded ICO compatible with Windows and installer/package-linux.sh."""
    png_blobs: list[tuple[int, bytes]] = []
    for sz in sizes:
        frame = fit_centered(src, sz, fill_ratio)
        buf = io.BytesIO()
        frame.save(buf, format="PNG", optimize=True)
        png_blobs.append((sz, buf.getvalue()))

    count = len(png_blobs)
    header = struct.pack("<HHH", 0, 1, count)
    offset = 6 + 16 * count
    entries = bytearray()
    payload = bytearray()
    for sz, blob in png_blobs:
        dim = 0 if sz >= 256 else sz
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(blob), offset)
        payload += blob
        offset += len(blob)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(header + bytes(entries) + bytes(payload))


def build_icon_sheet(
    out_path: pathlib.Path,
    dark_1024: Image.Image,
    light_1024: Image.Image,
    ios_1024: Image.Image,
    android_mark: Image.Image,
    android_mono: Image.Image,
    brand_logo: Image.Image,
    apple_touch: Image.Image,
    icon_192: Image.Image,
    fav_32: Image.Image,
) -> None:
    """Generate a clean multi-platform visual icon reference sheet."""
    W, H = 1920, 1120
    canvas = Image.new("RGBA", (W, H), (14, 17, 30, 255))
    draw = ImageDraw.Draw(canvas)

    # Light preview band on top half, dark preview band on bottom half
    draw.rectangle([40, 96, W - 40, 560], fill=(244, 246, 252, 255), outline=(45, 52, 82, 255), width=2)
    draw.rectangle([40, 590, W - 40, H - 40], fill=(10, 13, 26, 255), outline=(45, 52, 82, 255), width=2)

    try:
        font_title = ImageFont.truetype(r"C:\Windows\Fonts\segoeui.ttf", 30)
        font_lbl = ImageFont.truetype(r"C:\Windows\Fonts\segoeui.ttf", 20)
        font_sm = ImageFont.truetype(r"C:\Windows\Fonts\segoeui.ttf", 16)
    except Exception:
        font_title = font_lbl = font_sm = ImageFont.load_default()

    draw.text((48, 32), "Nebula Default Icon Reference Sheet — Derived from Canonical Dark & Light Border Masters", fill=(238, 241, 255, 255), font=font_title)

    # Top row (Light background): Dark Border Master, Windows/Linux ICO sizes, macOS 1024, Website Favicons
    top_items = [
        (80, "Master Dark (SVG / 1024)", dark_1024.resize((320, 320), Image.LANCZOS)),
        (480, "macOS / Linux (1024 -> .icns)", dark_1024.resize((280, 280), Image.LANCZOS)),
        (860, "iOS AppIcon (1024 Opaque)", ios_1024.convert("RGBA").resize((280, 280), Image.LANCZOS)),
        (1240, "Android Adaptive + Mono", None),
    ]
    for x, label, im in top_items:
        draw.text((x, 116), label, fill=(24, 28, 48, 255), font=font_lbl)
        if im is not None:
            canvas.alpha_composite(im, (x, 165))

    # Android Adaptive circle preview + Monochrome preview
    bg_and = make_cosmic_radial_bg(240).convert("RGBA")
    bg_and.alpha_composite(android_mark.resize((240, 240), Image.LANCZOS))
    mask = Image.new("L", (240, 240), 0)
    ImageDraw.Draw(mask).ellipse([0, 0, 239, 239], fill=255)
    bg_and.putalpha(mask)
    canvas.alpha_composite(bg_and, (1240, 175))

    mono_card = Image.new("RGBA", (240, 240), (36, 40, 68, 255))
    mono_card.alpha_composite(android_mono.resize((240, 240), Image.LANCZOS))
    mono_card.putalpha(mask)
    canvas.alpha_composite(mono_card, (1520, 175))
    draw.text((1290, 430), "Adaptive", fill=(55, 62, 90, 255), font=font_sm)
    draw.text((1570, 430), "Monochrome", fill=(55, 62, 90, 255), font=font_sm)

    # Bottom row (Dark background): Light Border Master, Website Brand Logo, Apple Touch Icon, Multi-Size ICO Strip
    draw.text((80, 614), "Master Light (SVG / 1024)", fill=(235, 238, 255, 255), font=font_lbl)
    canvas.alpha_composite(light_1024.resize((320, 320), Image.LANCZOS), (80, 665))

    draw.text((480, 614), "Website Brand / PWA / Touch", fill=(235, 238, 255, 255), font=font_lbl)
    canvas.alpha_composite(brand_logo, (480, 680))
    draw.text((480, 825), "brand-logo 128", fill=(180, 188, 220, 255), font=font_sm)
    canvas.alpha_composite(apple_touch.convert("RGBA"), (650, 665))
    draw.text((650, 860), "apple-touch 180", fill=(180, 188, 220, 255), font=font_sm)
    canvas.alpha_composite(icon_192, (865, 665))
    draw.text((895, 870), "icon-192", fill=(180, 188, 220, 255), font=font_sm)

    draw.text((1130, 614), "Windows & Linux .ico Multi-Size Strip (Dark & Light)", fill=(235, 238, 255, 255), font=font_lbl)
    cx = 1130
    for sz in (128, 96, 64, 48, 32, 24, 16):
        canvas.alpha_composite(fit_centered(dark_1024, sz, 0.88), (cx, 680 + (128 - sz) // 2))
        canvas.alpha_composite(fit_centered(light_1024, sz, 0.88), (cx, 845 + (128 - sz) // 2))
        draw.text((cx + max(0, sz // 2 - 12), 988), str(sz), fill=(180, 188, 220, 255), font=font_sm)
        cx += sz + 24

    canvas.alpha_composite(fav_32, (480, 900))
    draw.text((525, 906), "favicon-32 + favicon.ico (16/32/48)", fill=(180, 188, 220, 255), font=font_sm)

    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_path, format="PNG", optimize=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parent.parent)
    ap.add_argument("--source-dir", type=pathlib.Path, required=True, help="Folder containing Nebula Icon Dark/Light Border SVGs and PNGs")
    args = ap.parse_args()

    repo = args.repo.resolve()
    src = args.source_dir.resolve()

    dark_svg = src / "Nebula Icon Dark Border.svg"
    light_svg = src / "Nebula Icon Light Border.svg"
    dark_png = src / "Nebula_Icon_Dark_Border.png"
    light_png = src / "Nebula_Icon_Light_Border.png"
    for p in (dark_svg, light_svg, dark_png, light_png):
        if not p.is_file():
            sys.exit(f"Missing required icon source: {p}")

    # 1. Canonical SVGs for installer/desktop and website brand references
    for dst in (
        repo / "installer/assets/nebula-icon-dark.svg",
        repo / "website/assets/brand/nebula-icon-dark.svg",
    ):
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(dark_svg, dst)
    for dst in (
        repo / "installer/assets/nebula-icon-light.svg",
        repo / "website/assets/brand/nebula-icon-light.svg",
    ):
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(light_svg, dst)

    im_dark = Image.open(dark_png).convert("RGBA")
    im_light = Image.open(light_png).convert("RGBA")

    # 2. Master 1024 px PNGs (macOS .icns source, Light master, opaque iOS App Store master)
    dark_1024 = fit_centered(im_dark, 1024, 0.82)
    dark_1024.save(repo / "installer/assets/nebula-1024.png", format="PNG", optimize=True)

    light_1024 = fit_centered(im_light, 1024, 0.82)
    light_1024.save(repo / "installer/assets/nebula-icon-light-1024.png", format="PNG", optimize=True)

    ios_bg = make_cosmic_radial_bg(1024).convert("RGBA")
    ios_bg.alpha_composite(fit_centered(im_dark, 1024, 0.78))
    ios_1024 = ios_bg.convert("RGB")
    ios_1024.save(repo / "installer/assets/nebula-ios-1024.png", format="PNG", optimize=True)

    # 3. Windows & Linux multi-size PNG-in-ICO
    write_png_ico(im_dark, repo / "installer/assets/nebula.ico", [16, 20, 24, 32, 40, 48, 64, 96, 128, 256], fill_ratio=0.88)

    # 4. Android adaptive foreground & monochrome silhouette
    android_mark = fit_centered(im_dark, 640, 0.70)
    android_mark.save(repo / "platform/android/app/src/main/res/drawable-nodpi/nebula_mark.png", format="PNG", optimize=True)
    android_mono = make_monochrome(android_mark)
    android_mono.save(repo / "platform/android/app/src/main/res/drawable-nodpi/nebula_mark_mono.png", format="PNG", optimize=True)

    # 5. Website public assets
    brand_logo = fit_centered(im_light, 128, 0.86)
    brand_logo.save(repo / "website/public/brand-logo.png", format="PNG", optimize=True)

    icon_192 = fit_centered(im_dark, 192, 0.84)
    icon_192.save(repo / "website/public/icon-192.png", format="PNG", optimize=True)

    fav_32 = fit_centered(im_dark, 32, 0.88)
    fav_32.save(repo / "website/public/favicon-32.png", format="PNG", optimize=True)

    write_png_ico(im_dark, repo / "website/public/favicon.ico", [16, 32, 48], fill_ratio=0.88)

    touch_bg = Image.new("RGBA", (180, 180), (5, 11, 32, 255))
    touch_bg.alpha_composite(fit_centered(im_dark, 180, 0.78))
    apple_touch = touch_bg.convert("RGB")
    apple_touch.save(repo / "website/public/apple-touch-icon.png", format="PNG", optimize=True)

    # 6. Visual icon reference sheet
    build_icon_sheet(
        repo / "installer/assets/nebula-icon-sheet.png",
        dark_1024,
        light_1024,
        ios_1024,
        android_mark,
        android_mono,
        brand_logo,
        apple_touch,
        icon_192,
        fav_32,
    )
    print("Generated all Nebula icon assets cleanly from", src)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
