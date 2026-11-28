#!/usr/bin/env python3
"""Repository-wide brand migration: 妙喵/秒喵 -> 鲸鱼.

Unlike the earlier MiaoDesk->WhaleDesK migration (which handled the Latin name),
this pass retires the remaining Chinese brand. Rules:
  - 妙喵 AI   -> 鲸鱼 AI
  - 妙喵       -> 鲸鱼   (product/AI/workbench/content names)
  - 秒喵       -> 鲸鱼   (homophone typo variant)
  - The standalone 喵 character used as a *cat-content search keyword* is kept
    (cat wallpaper categories match on 猫/喵/cat); it is not a brand reference.
  - This script itself is skipped: it must retain the old strings as keys.
  - Binary formats (exe/dll/lib/image/audio/archive) are never rewritten.
"""
from __future__ import annotations
import pathlib
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
PAIRS = [
    ("妙喵", "鲸鱼"),
    ("秒喵", "鲸鱼"),
]
# 安装包显示名要的是完整产品名，单独处理（先替换，避免被通用规则拆开）。
SPECIAL = [
    ('DisplayName="妙喵"', 'DisplayName="鲸鱼桌面"'),
]
SELF = pathlib.Path(__file__).name
NON_REBRANDABLE = {
    ".exe", ".zip", ".mp4", ".lib", ".dll", ".jpg", ".jpeg", ".png",
    ".ico", ".webp", ".gif", ".pdf", ".pyc", ".node", ".wasm",
}
SKIP_PREFIXES = ("third_party/", "runtime/x64/node/", "runtime/arm64/node/", "node_modules/")
SKIP_PATHS = {f"scripts/{SELF}"}


def replace(value: str) -> str:
    for old, new in SPECIAL:
        value = value.replace(old, new)
    for old, new in PAIRS:
        value = value.replace(old, new)
    return value


def brand_hits(text: str) -> int:
    return sum(text.count(old) for old, _ in PAIRS)


def run() -> None:
    listed = subprocess.check_output(["git", "ls-files", "-z"], cwd=ROOT)
    tracked = [p.decode("utf-8") for p in listed.split(b"\0") if p]
    # Also cover untracked text files the user may have just created.
    extra = []
    for p in ROOT.rglob("*"):
        if not p.is_file() or ".git" in p.parts:
            continue
        rel = p.relative_to(ROOT).as_posix()
        if rel not in tracked:
            extra.append(rel)
    paths = sorted(set(tracked + extra))

    edits = 0
    changed_files = []
    for name in paths:
        if name in SKIP_PATHS or name.startswith(SKIP_PREFIXES):
            continue
        source = ROOT / name
        if not source.is_file() or source.suffix.lower() in NON_REBRANDABLE:
            continue
        data = source.read_bytes()
        if b"\0" in data:
            continue
        try:
            original = data.decode("utf-8")
        except UnicodeDecodeError:
            continue
        updated = replace(original)
        if updated != original:
            source.write_bytes(updated.encode("utf-8"))
            edits += 1
            changed_files.append((name, brand_hits(original)))

    print(f"Brand rename: edited {edits} text files")
    for name, hits in changed_files:
        print(f"  {hits:3}  {name}")

    # Verify no brand string survives in rebrandable text files.
    violations = []
    for name in paths:
        if name in SKIP_PATHS or name.startswith(SKIP_PREFIXES):
            continue
        source = ROOT / name
        if not source.is_file() or source.suffix.lower() in NON_REBRANDABLE:
            continue
        try:
            body = source.read_text(encoding="utf-8")
        except (UnicodeError, OSError):
            continue
        if brand_hits(body):
            violations.append(name)
    if violations:
        print("ERROR: remaining old brand references:", *violations, sep="\n  ")
        sys.exit(1)
    print("Verification: no 妙喵/秒喵 left in rebrandable files.")


if __name__ == "__main__":
    run()
