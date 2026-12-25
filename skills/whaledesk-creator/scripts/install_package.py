#!/usr/bin/env python3
"""
Validate, pack (.wdwall / .wdwidget), optionally run real WhaleDesK.exe
validation & offscreen preview rendering, and optionally install/apply on Windows.

Never applies to the user's active desktop unless --apply is explicitly passed.

Usage:
  python3 install_package.py <package-dir-or-archive> [--out <archive.wdwall|.wdwidget>] [--preview-dir <dir>] [--apply] [--dry-run] [--json]
"""

import argparse
import json
import os
import subprocess
import sys

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)

import pack_package      # noqa: E402
import validate_package  # noqa: E402


def find_whaledesk_exe():
    env_exe = os.environ.get("WHALEDESK_EXE", "").strip()
    if env_exe and os.path.isfile(env_exe):
        return os.path.abspath(env_exe)

    candidates = [
        # Installed product layout: <install>/skills/whaledesk-creator/scripts/install_package.py
        os.path.abspath(os.path.join(SCRIPT_DIR, "..", "..", "..", "WhaleDesK.exe")),
    ]
    prog_files = os.environ.get("ProgramFiles", "")
    if prog_files:
        candidates.append(os.path.join(prog_files, "WhaleDesK", "WhaleDesK.exe"))
    local_app = os.environ.get("LOCALAPPDATA", "")
    if local_app:
        candidates.append(os.path.join(local_app, "Programs", "WhaleDesK", "WhaleDesK.exe"))

    for path in candidates:
        if path and os.path.isfile(path):
            return os.path.abspath(path)
    return None


def run_cmd(cmd):
    proc = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return proc.returncode, (proc.stdout or "").strip(), (proc.stderr or "").strip()


def main():
    parser = argparse.ArgumentParser(description="Validate, pack, preview, and optionally install a WhaleDesK package.")
    parser.add_argument("target", help="Source package directory or packed .wdwall/.wdwidget archive")
    parser.add_argument("--out", help="Output archive path when packing a directory")
    parser.add_argument("--preview-dir", help="Optional directory to render preview PNGs with WhaleDesK.exe")
    parser.add_argument("--apply", action="store_true", help="Install and apply package via WhaleDesK.exe --set-wallpaper")
    parser.add_argument("--dry-run", action="store_true", help="Show commands without executing WhaleDesK.exe")
    parser.add_argument("--json", action="store_true", help="Emit structured JSON output")
    args = parser.parse_args()

    target_abs = os.path.abspath(args.target)
    errors = []
    warnings = []
    actions = []
    previews = []
    archive_path = None
    route = "unknown"

    if os.path.isdir(target_abs):
        ok_pack, archive_path, route, pack_errors, pack_warnings = pack_package.pack_directory(
            target_abs, explicit_out=args.out, skip_validate=False
        )
        errors.extend(pack_errors)
        warnings.extend(pack_warnings)
        if not ok_pack:
            return emit(False, archive_path, route, None, actions, previews, errors, warnings, args.json)
        actions.append(f"packed:{archive_path}")
    elif os.path.isfile(target_abs):
        route = validate_package.validate_target(target_abs, errors, warnings)
        archive_path = target_abs
        if errors:
            return emit(False, archive_path, route, None, actions, previews, errors, warnings, args.json)
        actions.append(f"validated:{archive_path}")
    else:
        errors.append(f"Package path does not exist: {args.target}")
        return emit(False, None, route, None, actions, previews, errors, warnings, args.json)

    exe = find_whaledesk_exe()
    if args.preview_dir:
        preview_abs = os.path.abspath(args.preview_dir)
        val_cmd = [exe or "WhaleDesK.exe", "--validate-package", archive_path]
        ren_cmd = [
            exe or "WhaleDesK.exe",
            "--render-preview",
            archive_path,
            "--out",
            preview_abs,
            "--times",
            "0,0.4,1.2",
            "--width",
            "640",
            "--height",
            "360",
        ]
        if args.dry_run:
            actions.append("dry-run:" + " ".join(val_cmd))
            actions.append("dry-run:" + " ".join(ren_cmd))
        elif not exe:
            warnings.append("WhaleDesK.exe not found; skipped native --validate-package and --render-preview.")
        else:
            os.makedirs(preview_abs, exist_ok=True)
            rc, out, err = run_cmd(val_cmd)
            if rc != 0:
                errors.append(f"WhaleDesK.exe --validate-package failed (exit={rc}): {err or out}")
                return emit(False, archive_path, route, exe, actions, previews, errors, warnings, args.json)
            actions.append("native-validated")
            rc, out, err = run_cmd(ren_cmd)
            if rc != 0:
                errors.append(f"WhaleDesK.exe --render-preview failed (exit={rc}): {err or out}")
                return emit(False, archive_path, route, exe, actions, previews, errors, warnings, args.json)
            actions.append(f"rendered-preview:{preview_abs}")
            for name in sorted(os.listdir(preview_abs)):
                if name.lower().endswith(".png"):
                    previews.append(os.path.join(preview_abs, name))

    if args.apply:
        apply_cmd = [exe or "WhaleDesK.exe", "--set-wallpaper", archive_path]
        if args.dry_run:
            actions.append("dry-run:" + " ".join(apply_cmd))
        elif not exe:
            errors.append("WhaleDesK.exe not found; set WHALEDESK_EXE or install WhaleDesK before using --apply.")
            return emit(False, archive_path, route, exe, actions, previews, errors, warnings, args.json)
        else:
            rc, out, err = run_cmd(apply_cmd)
            if rc != 0:
                errors.append(f"WhaleDesK.exe --set-wallpaper failed (exit={rc}): {err or out}")
                return emit(False, archive_path, route, exe, actions, previews, errors, warnings, args.json)
            actions.append("applied")

    return emit(True, archive_path, route, exe, actions, previews, errors, warnings, args.json)


def emit(ok, archive_path, route, exe, actions, previews, errors, warnings, as_json):
    if as_json:
        print(json.dumps({
            "ok": ok,
            "archive": archive_path or "",
            "backendRoute": route,
            "whaledeskExe": exe or "",
            "actions": actions,
            "previews": previews,
            "errors": errors,
            "warnings": warnings,
        }, ensure_ascii=False, indent=2))
    else:
        status = "OK" if ok else "FAIL"
        print(f"[{status}] {archive_path or ''} (route={route}, errors={len(errors)}, warnings={len(warnings)})")
        if exe:
            print(f"  EXE:     {exe}")
        for act in actions:
            print(f"  ACTION:  {act}")
        for prev in previews:
            print(f"  PREVIEW: {prev}")
        for e in errors:
            print(f"  ERROR:   {e}")
        for w in warnings:
            print(f"  WARN:    {w}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
