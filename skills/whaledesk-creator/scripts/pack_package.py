#!/usr/bin/env python3
"""
Pack a validated WhaleDesK content package directory into a distributable
single-file ZIP archive (.wdwall for wallpapers, .wdwidget for widgets).

Usage:
  python3 pack_package.py <package-dir> [--out <output.wdwall|.wdwidget>] [--no-validate] [--json]
"""

import json
import os
import sys
import zipfile

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import validate_package  # noqa: E402

SKIP_DIR_NAMES = {"_preview", "__pycache__", ".git", ".vs", ".cache"}
SKIP_FILE_PREFIXES = (".whaledesk-",)
SKIP_FILE_NAMES = {".ds_store", "thumbs.db"}
PRE_COMPRESSED_EXTS = {".png", ".jpg", ".jpeg", ".webp", ".gif", ".mp4", ".m4v", ".mov", ".webm", ".mkv", ".avi", ".wmv"}


def resolve_output_path(source_dir, explicit_out, errors):
    manifest_path = os.path.join(source_dir, "manifest.json")
    kind = "wallpaper"
    if os.path.isfile(manifest_path):
        try:
            with open(manifest_path, "r", encoding="utf-8") as f:
                manifest = json.load(f)
            if isinstance(manifest, dict) and manifest.get("kind") in ("wallpaper", "widget"):
                kind = manifest["kind"]
        except Exception as exc:
            errors.append(f"Cannot read manifest.json: {exc}")
            return None

    expected_ext = ".wdwidget" if kind == "widget" else ".wdwall"
    if explicit_out:
        out_path = os.path.abspath(explicit_out)
        if not os.path.splitext(out_path)[1]:
            out_path += expected_ext
        return out_path

    clean_src = os.path.abspath(source_dir)
    base, cur_ext = os.path.splitext(clean_src)
    if cur_ext.lower() in (".wdwall", ".wdwidget", ".mdwall", ".mdwidget"):
        return f"{base}{expected_ext}"
    return f"{clean_src}{expected_ext}"


def pack_directory(source_dir, explicit_out=None, skip_validate=False):
    errors = []
    warnings = []
    source_abs = os.path.abspath(source_dir)

    if not os.path.isdir(source_abs):
        return False, None, "unknown", [f"Source package directory does not exist: {source_dir}"], warnings

    route = "unknown"
    if not skip_validate:
        route = validate_package.validate_target(source_abs, errors, warnings)
        if errors:
            return False, None, route, errors, warnings

    out_path = resolve_output_path(source_abs, explicit_out, errors)
    if not out_path:
        return False, None, route, errors, warnings

    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    tmp_path = out_path + ".tmp"

    file_list = []
    for root, dirs, files in os.walk(source_abs):
        dirs[:] = sorted(d for d in dirs if d.lower() not in SKIP_DIR_NAMES and not d.startswith(".git"))
        for fname in sorted(files):
            low = fname.lower()
            if low in SKIP_FILE_NAMES or any(low.startswith(p) for p in SKIP_FILE_PREFIXES):
                continue
            full = os.path.join(root, fname)
            if os.path.islink(full):
                errors.append(f"Symlinks are forbidden in WhaleDesK packages: {full}")
                return False, None, route, errors, warnings
            rel = os.path.relpath(full, source_abs).replace(os.sep, "/")
            file_list.append((full, rel))

    with zipfile.ZipFile(tmp_path, "w", allowZip64=False) as zf:
        for full, rel in file_list:
            ext = os.path.splitext(rel)[1].lower()
            comp = zipfile.ZIP_STORED if ext in PRE_COMPRESSED_EXTS else zipfile.ZIP_DEFLATED
            zf.write(full, arcname=rel, compress_type=comp)

    os.replace(tmp_path, out_path)

    if not skip_validate:
        recheck_errors = []
        recheck_warnings = []
        route = validate_package.validate_target(out_path, recheck_errors, recheck_warnings)
        warnings.extend(w for w in recheck_warnings if w not in warnings)
        if recheck_errors:
            errors.extend(recheck_errors)
            return False, out_path, route, errors, warnings

    return True, out_path, route, errors, warnings


def main():
    args = sys.argv[1:]
    as_json = "--json" in args
    no_validate = "--no-validate" in args

    out_arg = None
    src_arg = None
    i = 0
    while i < len(args):
        if args[i] == "--out" and i + 1 < len(args):
            out_arg = args[i + 1]
            i += 2
        elif args[i].startswith("-"):
            i += 1
        elif src_arg is None:
            src_arg = args[i]
            i += 1
        else:
            print("Usage: python3 pack_package.py <package-dir> [--out <output.wdwall|.wdwidget>] [--no-validate] [--json]", file=sys.stderr)
            return 2

    if not src_arg:
        print("Usage: python3 pack_package.py <package-dir> [--out <output.wdwall|.wdwidget>] [--no-validate] [--json]", file=sys.stderr)
        return 2

    ok, archive_path, route, errors, warnings = pack_directory(
        src_arg, explicit_out=out_arg, skip_validate=no_validate
    )
    if as_json:
        print(json.dumps({
            "ok": ok,
            "archive": archive_path or "",
            "backendRoute": route,
            "errors": errors,
            "warnings": warnings,
        }, ensure_ascii=False, indent=2))
    else:
        status = "PACKED" if ok else "FAIL"
        print(f"[{status}] {archive_path or src_arg} (route={route}, errors={len(errors)}, warnings={len(warnings)})")
        for e in errors:
            print(f"  ERROR: {e}")
        for w in warnings:
            print(f"  WARN:  {w}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
