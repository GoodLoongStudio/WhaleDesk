#!/usr/bin/env python3
"""
Scaffold a new WhaleDesK wallpaper or widget package from one of the 7 golden
templates under ../templates/. Pure Python stdlib (no Pillow/numpy required).

Usage:
  python3 scaffold_package.py --list
  python3 scaffold_package.py --template <name> --id <com.author.slug> --name "<Display Name>" --out <target-dir> [--author "<Author>"] [--no-cover] [--json]
"""

import argparse
import json
import math
import os
import re
import shutil
import struct
import sys
import zlib

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
TEMPLATES_DIR = os.path.abspath(os.path.join(SCRIPT_DIR, "..", "templates"))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import validate_package  # noqa: E402

ID_PATTERN = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]{0,159}$")


def list_templates():
    items = []
    if not os.path.isdir(TEMPLATES_DIR):
        return items
    for name in sorted(os.listdir(TEMPLATES_DIR)):
        tdir = os.path.join(TEMPLATES_DIR, name)
        mpath = os.path.join(tdir, "manifest.json")
        if not os.path.isdir(tdir) or not os.path.isfile(mpath):
            continue
        try:
            with open(mpath, "r", encoding="utf-8") as f:
                manifest = json.load(f)
        except Exception:
            manifest = {}
        items.append({
            "template": name,
            "kind": manifest.get("kind", "unknown"),
            "runtime": manifest.get("runtime", "unknown"),
            "name": manifest.get("name", name),
            "capabilities": manifest.get("capabilities", []),
        })
    return items


def png_chunk(chunk_type, data):
    return (
        struct.pack(">I", len(data))
        + chunk_type
        + data
        + struct.pack(">I", zlib.crc32(chunk_type + data) & 0xFFFFFFFF)
    )


def generate_cover_png(path, width=640, height=360, seed_text="whaledesk"):
    """Generate a crisp dark gradient + subtle nebula glow + starlight PNG."""
    seed = sum((idx + 1) * ord(ch) for idx, ch in enumerate(seed_text)) % 9973
    cx = 0.5 + 0.14 * math.sin(seed * 0.13)
    cy = 0.48 + 0.10 * math.cos(seed * 0.17)
    raw = bytearray()
    for y in range(height):
        ny = y / float(max(1, height - 1))
        raw.append(0)  # PNG filter type 0 (None)
        for x in range(width):
            nx = x / float(max(1, width - 1))
            dx = (nx - cx) * 1.45
            dy = ny - cy
            glow = math.exp(-(dx * dx + dy * dy) * 3.8)
            wave = 0.5 + 0.5 * math.sin(nx * 5.2 + ny * 2.1 + seed * 0.03)
            r = 8 + 26 * (1.0 - ny) + 74 * glow + 18 * wave * (1.0 - abs(ny - 0.55))
            g = 14 + 42 * (1.0 - ny) + 124 * glow + 20 * (1.0 - ny)
            b = 34 + 78 * (1.0 - ny) + 178 * glow + 34 * wave
            # Deterministic subtle starlight sparkles.
            h = ((x * 73856093) ^ (y * 19349663) ^ (seed * 83492791)) & 0xFFFF
            if h > 65455:
                boost = 110 + (h - 65455)
                r += boost * 0.85
                g += boost * 0.92
                b += boost
            raw.append(max(0, min(255, int(r))))
            raw.append(max(0, min(255, int(g))))
            raw.append(max(0, min(255, int(b))))
            raw.append(255)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    png_bytes = (
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", ihdr)
        + png_chunk(b"IDAT", idat)
        + png_chunk(b"IEND", b"")
    )
    with open(path, "wb") as f:
        f.write(png_bytes)


def _sdf_round_rect(px, py, cx, cy, hw, hh, radius):
    qx = abs(px - cx) - (hw - radius)
    qy = abs(py - cy) - (hh - radius)
    return math.hypot(max(qx, 0.0), max(qy, 0.0)) + min(max(qx, qy), 0.0) - radius


def generate_widget_cover_png(path, width=640, height=400, seed_text="whaledesk"):
    """Generate a 16:10 widget cover: soft desktop-like backdrop + frosted rounded card.

    Pure stdlib PNG writer so scaffolded .wdwidget packages never ship a plain
    single-color/gradient placeholder cover. The card contains an accent badge,
    title bar, hero value bar and secondary lines (all with safe margins).
    """
    seed = sum((idx + 1) * ord(ch) for idx, ch in enumerate(seed_text)) % 9973
    palettes = [
        ((0.05, 0.10, 0.20), (0.10, 0.20, 0.42), (0.24, 0.62, 1.00)),
        ((0.04, 0.14, 0.16), (0.08, 0.28, 0.30), (0.30, 0.88, 0.76)),
        ((0.10, 0.08, 0.20), (0.24, 0.14, 0.42), (0.72, 0.52, 1.00)),
        ((0.16, 0.08, 0.10), (0.38, 0.16, 0.20), (1.00, 0.56, 0.42)),
    ]
    top, mid, accent = palettes[seed % len(palettes)]
    card_x, card_y = width * 0.5, height * 0.5
    card_hw, card_hh = width * 0.435, height * 0.385
    card_r = min(width, height) * 0.065
    # Card inner content geometry (all relative to card, safe margins >= 9%).
    in_left = card_x - card_hw + card_hw * 0.18
    badge_cx = in_left + card_hh * 0.14
    badge_cy = card_y - card_hh * 0.52
    badge_r = card_hh * 0.105
    title_y = card_y - card_hh * 0.50
    hero_y = card_y - card_hh * 0.06
    sub_y = card_y + card_hh * 0.42
    raw = bytearray()
    for y in range(height):
        ny = y / float(max(1, height - 1))
        raw.append(0)
        for x in range(width):
            nx = x / float(max(1, width - 1))
            # Backdrop: deep vertical gradient + soft radial glow behind the card.
            r = top[0] * (1.0 - ny) + mid[0] * ny
            g = top[1] * (1.0 - ny) + mid[1] * ny
            b = top[2] * (1.0 - ny) + mid[2] * ny
            gx = (nx - 0.72) * 1.3
            gy = ny - 0.22
            glow = math.exp(-(gx * gx + gy * gy) * 3.2)
            r += accent[0] * 0.22 * glow
            g += accent[1] * 0.22 * glow
            b += accent[2] * 0.22 * glow
            # Subtle vignette so the card pops.
            vig = 1.0 - 0.28 * (((nx - 0.5) * 2.0) ** 2 + ((ny - 0.5) * 2.0) ** 2)
            r *= vig
            g *= vig
            b *= vig
            # Soft card shadow.
            sd = _sdf_round_rect(x + 0.5, y + 0.5 + height * 0.018, card_x, card_y, card_hw, card_hh, card_r)
            shadow = max(0.0, 1.0 - abs(sd) / (height * 0.075))
            shadow = (shadow * shadow) * 0.45
            r *= (1.0 - shadow)
            g *= (1.0 - shadow)
            b *= (1.0 - shadow)
            # Frosted card body (alpha blend inside SDF).
            sd = _sdf_round_rect(x + 0.5, y + 0.5, card_x, card_y, card_hw, card_hh, card_r)
            inside = max(0.0, min(1.0, 0.5 - sd))
            if inside > 0.0:
                cy_rel = (y + 0.5 - (card_y - card_hh)) / (2.0 * card_hh)
                cr = 0.10 + 0.10 * (1.0 - cy_rel) + accent[0] * 0.08
                cg = 0.14 + 0.14 * (1.0 - cy_rel) + accent[1] * 0.08
                cb = 0.24 + 0.20 * (1.0 - cy_rel) + accent[2] * 0.08
                # Border highlight near the edge.
                edge = max(0.0, 1.0 - abs(sd + 1.5) / 1.5) * 0.55
                cr = cr * (1.0 - edge) + 0.92 * edge
                cg = cg * (1.0 - edge) + 0.97 * edge
                cb = cb * (1.0 - edge) + 1.00 * edge
                r = r * (1.0 - inside) + cr * inside
                g = g * (1.0 - inside) + cg * inside
                b = b * (1.0 - inside) + cb * inside
                # Accent badge (rounded square) top-left.
                bsd = _sdf_round_rect(x + 0.5, y + 0.5, badge_cx, badge_cy, badge_r, badge_r, badge_r * 0.42)
                bin_ = max(0.0, min(1.0, 0.5 - bsd))
                if bin_ > 0.0:
                    r = r * (1.0 - bin_) + accent[0] * bin_
                    g = g * (1.0 - bin_) + accent[1] * bin_
                    b = b * (1.0 - bin_) + accent[2] * bin_
                # Title bar, hero bar and secondary lines (rounded pills).
                pills = [
                    (in_left + card_hw * 0.40, title_y, card_hw * 0.34, card_hh * 0.040, 0.90, 0.95, 1.00, 0.88),
                    (in_left + card_hw * 0.30, hero_y, card_hw * 0.52, card_hh * 0.135, 0.96, 0.98, 1.00, 0.95),
                    (in_left + card_hw * 0.24, sub_y, card_hw * 0.36, card_hh * 0.042, 0.80, 0.88, 1.00, 0.62),
                    (in_left + card_hw * 0.22, sub_y + card_hh * 0.115, card_hw * 0.28, card_hh * 0.036, 0.74, 0.84, 1.00, 0.46),
                ]
                for pcx, pcy, phw, phh, pr, pg, pb, pa in pills:
                    psd = _sdf_round_rect(x + 0.5, y + 0.5, pcx, pcy, phw, phh, min(phw, phh))
                    pin = max(0.0, min(1.0, 0.5 - psd)) * pa
                    if pin > 0.0:
                        r = r * (1.0 - pin) + pr * pin
                        g = g * (1.0 - pin) + pg * pin
                        b = b * (1.0 - pin) + pb * pin
            raw.append(max(0, min(255, int(r * 255.0))))
            raw.append(max(0, min(255, int(g * 255.0))))
            raw.append(max(0, min(255, int(b * 255.0))))
            raw.append(255)
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    idat = zlib.compress(bytes(raw), level=6)
    png_bytes = (
        b"\x89PNG\r\n\x1a\n"
        + png_chunk(b"IHDR", ihdr)
        + png_chunk(b"IDAT", idat)
        + png_chunk(b"IEND", b"")
    )
    with open(path, "wb") as f:
        f.write(png_bytes)


def scaffold(template_name, pkg_id, display_name, out_dir, author="WhaleDesK Creator", make_cover=True):
    errors = []
    warnings = []

    if not ID_PATTERN.match(pkg_id):
        return False, None, "unknown", [f"Invalid package id '{pkg_id}' (allowed: A-Z a-z 0-9 . _ -, max 160 chars)."], warnings
    if pkg_id in validate_package.BUILTIN_IDS:
        return False, None, "unknown", [f"Package id '{pkg_id}' collides with a built-in package."], warnings

    src_dir = os.path.join(TEMPLATES_DIR, template_name)
    if not os.path.isdir(src_dir) or not os.path.isfile(os.path.join(src_dir, "manifest.json")):
        available = ", ".join(item["template"] for item in list_templates())
        return False, None, "unknown", [f"Unknown template '{template_name}'. Available: {available}"], warnings

    out_abs = os.path.abspath(out_dir)
    if os.path.exists(out_abs):
        if os.path.isfile(out_abs):
            return False, out_abs, "unknown", [f"Output path exists and is a file: {out_abs}"], warnings
        if os.listdir(out_abs):
            return False, out_abs, "unknown", [f"Output directory is not empty: {out_abs}"], warnings
        shutil.rmtree(out_abs)

    shutil.copytree(src_dir, out_abs)

    manifest_path = os.path.join(out_abs, "manifest.json")
    with open(manifest_path, "r", encoding="utf-8") as f:
        manifest = json.load(f)

    manifest["id"] = pkg_id
    manifest["name"] = display_name
    manifest["author"] = author
    manifest["version"] = "1.0.0"

    if make_cover and not manifest.get("preview"):
        cover_path = os.path.join(out_abs, "preview.png")
        if manifest.get("kind") == "widget":
            generate_widget_cover_png(cover_path, width=640, height=400, seed_text=pkg_id)
        else:
            generate_cover_png(cover_path, width=640, height=360, seed_text=pkg_id)
        manifest["preview"] = "preview.png"

    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)
        f.write("\n")

    scene_path = os.path.join(out_abs, "scene.json")
    if os.path.isfile(scene_path):
        with open(scene_path, "r", encoding="utf-8") as f:
            scene = json.load(f)
        if isinstance(scene, dict):
            slug = pkg_id.rsplit(".", 1)[-1]
            scene["id"] = f"scene://{slug}"
            with open(scene_path, "w", encoding="utf-8") as f:
                json.dump(scene, f, ensure_ascii=False, indent=2)
                f.write("\n")

    route = validate_package.validate_target(out_abs, errors, warnings)
    return len(errors) == 0, out_abs, route, errors, warnings


def main():
    parser = argparse.ArgumentParser(description="Scaffold a WhaleDesK package from a golden template.")
    parser.add_argument("--list", action="store_true", help="List available golden templates")
    parser.add_argument("--template", help="Template directory name under templates/")
    parser.add_argument("--id", dest="pkg_id", help="Stable package id (e.g. com.author.my-theme)")
    parser.add_argument("--name", help="Display name shown inside WhaleDesK")
    parser.add_argument("--out", help="Destination package directory (must be empty or absent)")
    parser.add_argument("--author", default="WhaleDesK Creator", help="Author name written to manifest.json")
    parser.add_argument("--no-cover", action="store_true", help="Skip generating default preview.png cover")
    parser.add_argument("--json", action="store_true", help="Emit structured JSON output")
    args = parser.parse_args()

    if args.list:
        templates = list_templates()
        if args.json:
            print(json.dumps({"templates": templates}, ensure_ascii=False, indent=2))
        else:
            for item in templates:
                caps = ",".join(item["capabilities"]) or "-"
                print(f"  {item['template']:<26} kind={item['kind']:<9} runtime={item['runtime']:<5} caps={caps} ({item['name']})")
        return 0

    if not args.template or not args.pkg_id or not args.name or not args.out:
        parser.error("--template, --id, --name, and --out are required (or pass --list).")

    ok, out_abs, route, errors, warnings = scaffold(
        args.template,
        args.pkg_id,
        args.name,
        args.out,
        author=args.author,
        make_cover=not args.no_cover,
    )
    if args.json:
        print(json.dumps({
            "ok": ok,
            "path": out_abs or "",
            "template": args.template,
            "id": args.pkg_id,
            "backendRoute": route,
            "errors": errors,
            "warnings": warnings,
        }, ensure_ascii=False, indent=2))
    else:
        status = "SCAFFOLDED" if ok else "FAIL"
        print(f"[{status}] {out_abs or args.out} (template={args.template}, route={route}, errors={len(errors)}, warnings={len(warnings)})")
        for e in errors:
            print(f"  ERROR: {e}")
        for w in warnings:
            print(f"  WARN:  {w}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
