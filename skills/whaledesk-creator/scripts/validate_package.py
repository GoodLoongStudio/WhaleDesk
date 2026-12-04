#!/usr/bin/env python3
"""
Cross-platform zero-dependency static precheck for WhaleDesK content packages
(.mdwall / .mdwidget Scene packages AND Web wallpaper folders).

Usage:
  python3 validate_package.py <package-dir> [--json]
"""

import json
import os
import re
import sys

VALID_CAPABILITIES = {
    "clock.read",
    "weather.read",
    "tasks.read",
    "music.read",
    "stock.read",
    "theme.wallpaper",
}
BUILTIN_IDS = {
    "com.goodloong.whalecloud",
    "com.goodloong.neoncity",
    "com.goodloong.mysticmoon",
    "com.goodloong.glassclock",
    "com.goodloong.todaytasks",
    "com.goodloong.weatherglass",
}
VALID_INPUTS = {
    "input://frame/time",
    "input://audio/level",
    "input://audio/bass",
    "input://audio/lowmid",
    "input://audio/mid",
    "input://audio/highmid",
    "input://audio/treble",
    "input://audio/beat",
    "input://audio/spectrum",
    "input://pointer/x",
    "input://pointer/y",
    "input://pointer/inside",
    "input://pointer/down",
    "input://event/pointer/enter",
    "input://event/pointer/leave",
    "input://event/pointer/click",
    "input://event/pulse",
}
VALID_BLEND_MODES = {"normal", "additive", "multiply", "screen"}
VALID_MASK_CHANNELS = {"luma", "alpha", "red", "invertLuma"}
VALID_SPRITE_EFFECTS = {"none", "depthParallax", "waterFlow", "ripple", "foliageSway"}
VALID_PUPPET_MODES = {"none", "breathe", "sway", "spring", "blink"}
VALID_POSTFX = {
    "copy", "vignette", "noise", "colorMatrix",
    "blurHorizontal", "blurVertical",
    "bloomThreshold", "bloomCombine",
    "godRays", "chromaticAberration", "glitch", "depthOfField", "colorGrading",
}
VALID_RESPONSES = {
    "linear", "square", "cube", "sqrt", "smoothstep", "elastic", "threshold", "invert",
}
VALID_LIGHT_TYPES = {"point", "spot", "tube", "directional"}
VALID_FOG_MODES = {"linear", "exponential"}
ASSET_EXTS = {
    "image": {".png", ".jpg", ".jpeg", ".bmp", ".webp", ".gif"},
    "font": {".ttf", ".otf", ".ttc", ".otc"},
    "video": {".mp4", ".m4v", ".mov", ".wmv", ".webm", ".mkv", ".avi"},
    "mesh": {".obj", ".fbx", ".gltf", ".glb"},
    "shader": {".hlsl", ".fx", ".ps", ".vs"},
}
FORBIDDEN_WEB_PATTERNS = (
    "chrome.webview.postMessage",
    "external.postMessage",
    "window.external",
)


def is_safe_relpath(root, rel):
    if not isinstance(rel, str) or not rel or os.path.isabs(rel):
        return False, "path must be a non-empty relative path"
    norm = os.path.normpath(rel)
    if norm.startswith("..") or norm.startswith("\\") or norm.startswith("/"):
        return False, f"path escapes package root: {rel}"
    full = os.path.abspath(os.path.join(root, norm))
    root_abs = os.path.abspath(root)
    if not (full == root_abs or full.startswith(root_abs + os.sep)):
        return False, f"resolved path escapes package root: {rel}"
    if os.path.islink(full):
        return False, f"symlinks are forbidden: {rel}"
    return True, full


def load_json(path, errors, label):
    if not os.path.isfile(path):
        errors.append(f"Missing required file: {label}")
        return None
    try:
        with open(path, "r", encoding="utf-8") as f:
            return json.load(f)
    except Exception as exc:
        errors.append(f"Invalid JSON in {label}: {exc}")
        return None


def validate_web_folder(root, errors, warnings):
    html_path = os.path.join(root, "index.html")
    if not os.path.isfile(html_path):
        errors.append("Web wallpaper folder must contain index.html")
        return "web"
    with open(html_path, "r", encoding="utf-8", errors="replace") as f:
        html = f.read()
    for pat in FORBIDDEN_WEB_PATTERNS:
        if pat in html:
            errors.append(f"index.html contains forbidden page->host call: {pat}")
    if re.search(r'https?://(?:cdn\.|unpkg\.|jsdelivr\.|fonts\.googleapis\.)', html, re.I):
        warnings.append("index.html references an external CDN URL; web wallpapers should be 100% offline.")
    for param_file in ("parameters.json", "project.json"):
        p = os.path.join(root, param_file)
        if os.path.isfile(p):
            load_json(p, errors, param_file)
    return "web"


def validate_scene_package(root, errors, warnings):
    manifest = load_json(os.path.join(root, "manifest.json"), errors, "manifest.json")
    if not isinstance(manifest, dict):
        return "unknown"

    if manifest.get("schema") != 1:
        errors.append("manifest.json: schema must be 1")
    pkg_id = manifest.get("id", "")
    if not isinstance(pkg_id, str) or not pkg_id.strip():
        errors.append("manifest.json: id must be a non-empty string")
    elif pkg_id in BUILTIN_IDS:
        errors.append(f"manifest.json: id '{pkg_id}' collides with a built-in package")

    kind = manifest.get("kind")
    if kind not in ("wallpaper", "widget"):
        errors.append(f"manifest.json: kind must be 'wallpaper' or 'widget' (got {kind!r})")
    if manifest.get("runtime") != "scene":
        errors.append(f"manifest.json: runtime must be 'scene' for Scene packages (got {manifest.get('runtime')!r})")

    caps = manifest.get("capabilities", [])
    if not isinstance(caps, list):
        errors.append("manifest.json: capabilities must be a list")
        caps = []
    for c in caps:
        if c not in VALID_CAPABILITIES:
            errors.append(f"manifest.json: unsupported capability '{c}'")

    if kind == "widget":
        geom = manifest.get("geometry")
        if not isinstance(geom, dict):
            errors.append("manifest.json: widget package must declare geometry")
        else:
            for dim in ("defaultWidth", "defaultHeight"):
                val = geom.get(dim)
                if not isinstance(val, (int, float)) or not (0.05 <= val <= 0.95):
                    errors.append(f"manifest.json: geometry.{dim} must be normalized in [0.05, 0.95]")

    param_ids = set()
    param_rel = manifest.get("parameters")
    if param_rel:
        ok, ppath = is_safe_relpath(root, param_rel)
        if not ok:
            errors.append(f"manifest.json parameters: {ppath}")
        else:
            pdoc = load_json(ppath, errors, param_rel)
            if isinstance(pdoc, dict):
                if pdoc.get("schema") != 1:
                    errors.append(f"{param_rel}: schema must be 1")
                for item in pdoc.get("parameters", []):
                    pid = item.get("id", "")
                    if not isinstance(pid, str) or not pid.startswith("param://"):
                        errors.append(f"{param_rel}: parameter id must start with 'param://': {pid!r}")
                    else:
                        param_ids.add(pid)
                    if item.get("type") == "float":
                        lo, hi, dv = item.get("min"), item.get("max"), item.get("default")
                        if isinstance(lo, (int, float)) and isinstance(hi, (int, float)) and isinstance(dv, (int, float)):
                            if dv < lo or dv > hi:
                                errors.append(f"{param_rel}: float '{pid}' default {dv} outside [{lo}, {hi}]")

    entry_rel = manifest.get("entry", "scene.json")
    ok, scene_path = is_safe_relpath(root, entry_rel)
    if not ok:
        errors.append(f"manifest.json entry: {scene_path}")
        return "unknown"

    scene = load_json(scene_path, errors, entry_rel)
    if not isinstance(scene, dict):
        return "unknown"

    if scene.get("schema") != 1:
        errors.append("scene.json: schema must be 1")
    spatial = scene.get("spatial", "2d")
    if spatial not in ("2d", "3d"):
        errors.append(f"scene.json: spatial must be '2d' or '3d' (got {spatial!r})")

    uses_gpu = spatial == "3d"

    # Assets
    assets = {}
    for a in scene.get("assets", []):
        aid = a.get("id", "")
        atype = a.get("type", "")
        src = a.get("source", "")
        if not aid.startswith("asset://"):
            errors.append(f"scene.json asset id must start with 'asset://': {aid!r}")
        assets[aid] = atype
        ok, full = is_safe_relpath(root, src)
        if not ok:
            errors.append(f"scene.json asset '{aid}': {full}")
            continue
        if not os.path.isfile(full):
            errors.append(f"scene.json asset '{aid}' file not found: {src}")
            continue
        size = os.path.getsize(full)
        ext = os.path.splitext(full)[1].lower()
        if atype in ASSET_EXTS and ext not in ASSET_EXTS[atype]:
            errors.append(f"scene.json asset '{aid}' ({atype}) has unsupported extension '{ext}'")
        if atype == "image" and size > 25 * 1024 * 1024:
            errors.append(f"scene.json image '{aid}' exceeds 25 MiB limit")
        if atype == "video" and size > 250 * 1024 * 1024:
            errors.append(f"scene.json video '{aid}' exceeds 250 MiB limit")
        if atype == "shader" and size > 256 * 1024:
            errors.append(f"scene.json shader '{aid}' exceeds 256 KiB safety limit")

    # Materials
    materials = {}
    for m in scene.get("materials", []):
        mid = m.get("id", "")
        model = m.get("model", "")
        materials[mid] = model
        if model == "builtin" and m.get("builtinName") != "solidColor":
            errors.append(f"scene.json material '{mid}': only builtinName='solidColor' is supported")
        if model == "programmable":
            uses_gpu = True

    # Nodes & components
    nodes = scene.get("nodes", [])
    node_ids = {n.get("id") for n in nodes if isinstance(n, dict)}
    if scene.get("rootNodeId") not in node_ids:
        errors.append(f"scene.json: rootNodeId '{scene.get('rootNodeId')}' does not exist in nodes[]")

    comp_ids = set()
    used_data_prefixes = set()
    for n in nodes:
        pid = n.get("parentId", "")
        if pid and pid not in node_ids:
            errors.append(f"scene.json node '{n.get('id')}': dangling parentId '{pid}'")
        for c in n.get("components", []):
            cid = c.get("id", "")
            ckind = c.get("kind", "")
            comp_ids.add(cid)
            props = {p.get("name"): p.get("default") for p in c.get("properties", []) if isinstance(p, dict)}
            if ckind == "script":
                errors.append(f"scene.json component '{cid}': script components are not allowed in Scene packages")
            if ckind == "particleSystem":
                uses_gpu = True
            if ckind == "videoRenderer":
                uses_gpu = True
                vid_ref = props.get("video") or props.get("source")
                if not vid_ref or assets.get(vid_ref) != "video":
                    errors.append(f"scene.json videoRenderer '{cid}' must reference a valid video asset")
            if ckind == "spriteRenderer":
                mat_id = props.get("materialId", "")
                tex_id = props.get("texture", "")
                if mat_id and mat_id not in materials:
                    errors.append(f"scene.json spriteRenderer '{cid}': unknown materialId '{mat_id}'")
                if tex_id and tex_id not in assets:
                    errors.append(f"scene.json spriteRenderer '{cid}': unknown texture '{tex_id}'")
                if tex_id and mat_id and materials.get(mat_id) == "programmable":
                    errors.append(f"scene.json spriteRenderer '{cid}': cannot set both texture and programmable materialId (shared t0)")
                bm = props.get("blendMode", "normal")
                if bm not in VALID_BLEND_MODES:
                    errors.append(f"scene.json spriteRenderer '{cid}': invalid blendMode '{bm}'")
                elif bm != "normal":
                    uses_gpu = True
                if props.get("maskTexture"):
                    uses_gpu = True
                    if props["maskTexture"] not in assets:
                        errors.append(f"scene.json spriteRenderer '{cid}': unknown maskTexture '{props['maskTexture']}'")
                mc = props.get("maskChannel", "luma")
                if mc not in VALID_MASK_CHANNELS:
                    errors.append(f"scene.json spriteRenderer '{cid}': invalid maskChannel '{mc}'")
                fx = props.get("effect", "none")
                if fx not in VALID_SPRITE_EFFECTS:
                    errors.append(f"scene.json spriteRenderer '{cid}': invalid effect '{fx}'")
                elif fx != "none":
                    uses_gpu = True
                pm = props.get("puppetMode", "none")
                if pm not in VALID_PUPPET_MODES:
                    errors.append(f"scene.json spriteRenderer '{cid}': invalid puppetMode '{pm}'")
                elif pm != "none":
                    uses_gpu = True
            if ckind == "textRenderer":
                val = str(props.get("value", ""))
                for m in re.finditer(r"\{\{\s*data\.([a-z]+)\.", val):
                    used_data_prefixes.add(m.group(1))
                fa = props.get("fontAsset", "")
                if fa and assets.get(fa) != "font":
                    errors.append(f"scene.json textRenderer '{cid}': fontAsset '{fa}' must reference a font asset")

    prefix_to_cap = {
        "time": "clock.read",
        "weather": "weather.read",
        "tasks": "tasks.read",
        "music": "music.read",
        "stock": "stock.read",
    }
    for pref in used_data_prefixes:
        req = prefix_to_cap.get(pref)
        if req and req not in caps:
            errors.append(f"scene.json uses '{{{{data.{pref}.*}}}}' but manifest.json did not declare capability '{req}'")

    # Inputs & Bindings
    input_ids = set()
    for inp in scene.get("inputs", []):
        iid = inp.get("id", "")
        if iid not in VALID_INPUTS:
            errors.append(f"scene.json: unknown input channel '{iid}'")
        input_ids.add(iid)
        if kind == "wallpaper" and iid in ("input://pointer/down", "input://event/pointer/click"):
            warnings.append(f"Wallpaper declares '{iid}', which disables desktop click-through.")

    for b in scene.get("bindings", []):
        sk = b.get("sourceKind")
        sid = b.get("sourceId", "")
        if sk == "parameter" and sid not in param_ids:
            errors.append(f"scene.json binding '{b.get('id')}': unknown parameter '{sid}'")
        if sk == "input" and sid not in input_ids:
            errors.append(f"scene.json binding '{b.get('id')}': undeclared input '{sid}'")
        resp = b.get("response")
        if resp and resp not in VALID_RESPONSES:
            errors.append(f"scene.json binding '{b.get('id')}': invalid response curve '{resp}'")
        tgt = b.get("target", {})
        if isinstance(tgt, dict) and tgt.get("componentId") not in comp_ids:
            errors.append(f"scene.json binding '{b.get('id')}': unknown target component '{tgt.get('componentId')}'")

    # Post-processes
    enabled_post = []
    for pp in scene.get("postProcesses", []):
        ef = pp.get("effect", "")
        if ef not in VALID_POSTFX:
            errors.append(f"scene.json postProcess '{pp.get('id')}': unknown effect '{ef}'")
        if pp.get("enabled", True):
            enabled_post.append(ef)
            uses_gpu = True
    if "bloomThreshold" in enabled_post and "bloomCombine" not in enabled_post:
        errors.append("scene.json: bloomThreshold requires a paired bloomCombine pass")

    # 3D Lights & Fog
    lights = scene.get("lights", [])
    fog = scene.get("fog", [])
    if spatial != "3d" and (lights or fog):
        errors.append("scene.json: lights[] and fog[] require spatial='3d'")
    if len(lights) > 12:
        errors.append(f"scene.json: at most 12 lights are supported (got {len(lights)})")
    for l in lights:
        if not str(l.get("id", "")).startswith("light://"):
            errors.append(f"scene.json light id must start with 'light://': {l.get('id')!r}")
        if l.get("type") not in VALID_LIGHT_TYPES:
            errors.append(f"scene.json light '{l.get('id')}': invalid type '{l.get('type')}'")
        if l.get("nodeId") not in node_ids:
            errors.append(f"scene.json light '{l.get('id')}': dangling nodeId '{l.get('nodeId')}'")
    for fg in fog:
        if not str(fg.get("id", "")).startswith("fog://"):
            errors.append(f"scene.json fog id must start with 'fog://': {fg.get('id')!r}")
        if fg.get("mode") not in VALID_FOG_MODES:
            errors.append(f"scene.json fog '{fg.get('id')}': invalid mode '{fg.get('mode')}'")

    return "d3d11" if uses_gpu else "d2d"


def main():
    args = sys.argv[1:]
    as_json = "--json" in args
    paths = [a for a in args if not a.startswith("-")]
    if len(paths) != 1:
        print("Usage: python3 validate_package.py <package-dir> [--json]", file=sys.stderr)
        return 2

    root = paths[0]
    errors = []
    warnings = []
    if not os.path.isdir(root):
        errors.append(f"Package directory does not exist: {root}")
        route = "unknown"
    elif os.path.isfile(os.path.join(root, "manifest.json")):
        route = validate_scene_package(root, errors, warnings)
    elif os.path.isfile(os.path.join(root, "index.html")):
        route = validate_web_folder(root, errors, warnings)
    else:
        errors.append("Directory contains neither manifest.json (Scene package) nor index.html (Web wallpaper).")
        route = "unknown"

    ok = len(errors) == 0
    if as_json:
        print(json.dumps({"ok": ok, "backendRoute": route, "errors": errors, "warnings": warnings}, ensure_ascii=False, indent=2))
    else:
        status = "PASS" if ok else "FAIL"
        print(f"[{status}] {root} (route={route}, errors={len(errors)}, warnings={len(warnings)})")
        for e in errors:
            print(f"  ERROR: {e}")
        for w in warnings:
            print(f"  WARN:  {w}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
