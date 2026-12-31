#!/usr/bin/env python3
"""
Cross-platform zero-dependency static precheck AND ZIP packager helper for
WhaleDesK content packages (.wdwall / .wdwidget ZIP archives or directories,
plus legacy .mdwall / .mdwidget and Web wallpaper folders).

Usage:
  python3 validate_package.py <package-dir-or-archive> [--json]
"""

import json
import os
import re
import stat
import struct
import sys
import tempfile
import zipfile

VALID_ARCHIVE_EXTS = {".wdwall", ".wdwidget", ".mdwall", ".mdwidget"}
WALLPAPER_EXTS = {".wdwall", ".mdwall"}
WIDGET_EXTS = {".wdwidget", ".mdwidget"}

VALID_CAPABILITIES = {
    "clock.read",
    "weather.read",
    "tasks.read",
    "music.read",
    "stock.read",
    "system.read",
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
            pdata = load_json(p, errors, param_file)
            if param_file == "parameters.json" and isinstance(pdata, dict):
                if pdata.get("schema") != 1:
                    warnings.append("parameters.json: recommended schema is 1")
                params = pdata.get("parameters", [])
                if not isinstance(params, list):
                    errors.append("parameters.json: parameters must be a list")
                else:
                    for item in params:
                        if not isinstance(item, dict):
                            errors.append("parameters.json: each parameter entry must be an object")
                            continue
                        pid = item.get("id")
                        ptype = item.get("type")
                        default = item.get("default")
                        if not isinstance(pid, str) or not pid:
                            errors.append("parameters.json: parameter entry missing 'id'")
                        if not isinstance(ptype, str) or not ptype:
                            errors.append(f"parameters.json: '{pid}' missing 'type'")
                        if ptype in ("float", "int") and isinstance(default, (int, float)) and not isinstance(default, bool):
                            mn, mx = item.get("min"), item.get("max")
                            if isinstance(mn, (int, float)) and not isinstance(mn, bool) and default < mn:
                                errors.append(f"parameters.json: '{pid}' default {default} < min {mn}")
                            if isinstance(mx, (int, float)) and not isinstance(mx, bool) and default > mx:
                                errors.append(f"parameters.json: '{pid}' default {default} > max {mx}")
    return "web"


def validate_scene_package(root, errors, warnings, original_ext=None):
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
    if original_ext:
        ext_low = original_ext.lower()
        if ext_low in VALID_ARCHIVE_EXTS:
            if kind == "wallpaper" and ext_low not in WALLPAPER_EXTS:
                errors.append(f"Extension {original_ext} expects wallpaper manifest kind, got {kind!r}")
            elif kind == "widget" and ext_low not in WIDGET_EXTS:
                errors.append(f"Extension {original_ext} expects widget manifest kind, got {kind!r}")

    runtime = manifest.get("runtime")
    if runtime not in ("scene", "web"):
        errors.append(f"manifest.json: runtime must be 'scene' or 'web' (got {runtime!r})")

    preview_rel = manifest.get("preview")
    if preview_rel is not None:
        if not isinstance(preview_rel, str) or not preview_rel.strip():
            errors.append("manifest.json: preview must be a non-empty relative image path")
        else:
            ok_prev, prev_full = is_safe_relpath(root, preview_rel)
            if not ok_prev:
                errors.append(f"manifest.json: preview path invalid: {prev_full}")
            elif not os.path.isfile(prev_full):
                errors.append(f"manifest.json: preview file missing: {preview_rel}")
            else:
                prev_ext = os.path.splitext(prev_full)[1].lower()
                if prev_ext not in ASSET_EXTS["image"]:
                    errors.append(f"manifest.json: preview '{preview_rel}' must be an image file")
                elif os.path.getsize(prev_full) > 32 * 1024 * 1024:
                    errors.append(f"manifest.json: preview '{preview_rel}' exceeds 32 MiB limit")
                else:
                    _check_preview_dimensions(prev_full, kind, preview_rel, warnings)
    elif kind in ("wallpaper", "widget"):
        has_fallback_cover = any(
            os.path.isfile(os.path.join(root, cand))
            for cand in ("preview.png", "preview.jpg", "preview.webp", "cover.png", "cover.jpg", "assets/background.jpg", "assets/background.png")
        )
        if not has_fallback_cover:
            if kind == "widget":
                warnings.append("manifest.json: missing 'preview' cover image (recommended: preview.png 640x400 16:10 so widget cards show a designed thumbnail).")
            else:
                warnings.append("manifest.json: missing 'preview' cover image (recommended: preview.png 1280x720 so library cards show a crisp thumbnail).")

    if runtime == "web":
        entry_rel = manifest.get("entry", "index.html")
        ok, full = is_safe_relpath(root, entry_rel)
        if not ok:
            errors.append(f"manifest.json entry invalid: {full}")
            return "web"
        if not os.path.isfile(full):
            errors.append(f"Web manifest entry missing: {entry_rel}")
        return validate_web_folder(root, errors, warnings)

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
                if not isinstance(val, (int, float)) or isinstance(val, bool) or not (0.05 <= val <= 0.95):
                    errors.append(f"manifest.json: geometry.{dim} must be normalized in [0.05, 0.95]")
            dw, dh = geom.get("defaultWidth"), geom.get("defaultHeight")
            for lo_key, hi_key, def_key in (
                ("minWidth", "maxWidth", "defaultWidth"),
                ("minHeight", "maxHeight", "defaultHeight"),
            ):
                lo, hi, dv = geom.get(lo_key), geom.get(hi_key), geom.get(def_key)
                if lo is not None:
                    if not isinstance(lo, (int, float)) or isinstance(lo, bool) or not (0.0 < lo <= 1.0):
                        errors.append(f"manifest.json: geometry.{lo_key} must be in (0, 1]")
                if hi is not None:
                    if not isinstance(hi, (int, float)) or isinstance(hi, bool) or not (0.0 < hi <= 1.0):
                        errors.append(f"manifest.json: geometry.{hi_key} must be in (0, 1]")
                if (isinstance(lo, (int, float)) and not isinstance(lo, bool) and
                        isinstance(hi, (int, float)) and not isinstance(hi, bool) and lo > hi):
                    errors.append(f"manifest.json: geometry.{lo_key} > geometry.{hi_key}")
                if (isinstance(lo, (int, float)) and not isinstance(lo, bool) and
                        isinstance(dv, (int, float)) and not isinstance(dv, bool) and dv < lo):
                    errors.append(f"manifest.json: geometry.{def_key} < geometry.{lo_key}")
                if (isinstance(hi, (int, float)) and not isinstance(hi, bool) and
                        isinstance(dv, (int, float)) and not isinstance(dv, bool) and dv > hi):
                    errors.append(f"manifest.json: geometry.{def_key} > geometry.{hi_key}")
            ar = geom.get("aspectRatio")
            if ar is not None and ar != "free":
                if not isinstance(ar, (int, float)) or isinstance(ar, bool) or ar <= 0:
                    errors.append("manifest.json: geometry.aspectRatio must be a positive number or 'free'")
                elif (isinstance(dw, (int, float)) and not isinstance(dw, bool) and
                      isinstance(dh, (int, float)) and not isinstance(dh, bool) and dh > 0):
                    if abs((dw / dh) - ar) > 0.001:
                        errors.append(
                            f"manifest.json: geometry defaultWidth/defaultHeight ({dw / dh:.4f}) != aspectRatio ({ar})"
                        )

    param_rel = manifest.get("parameters")
    param_ids = set()
    if param_rel:
        ok, full = is_safe_relpath(root, param_rel)
        if not ok:
            errors.append(f"manifest.json parameters invalid: {full}")
        else:
            pdata = load_json(full, errors, param_rel)
            if isinstance(pdata, dict):
                for p in pdata.get("parameters", []):
                    pid = p.get("id")
                    if pid:
                        param_ids.add(pid)
                    ptype = p.get("type")
                    default = p.get("default")
                    if ptype in ("float", "int") and isinstance(default, (int, float)):
                        mn, mx = p.get("min"), p.get("max")
                        if mn is not None and default < mn:
                            errors.append(f"{param_rel}: '{pid}' default {default} < min {mn}")
                        if mx is not None and default > mx:
                            errors.append(f"{param_rel}: '{pid}' default {default} > max {mx}")

    entry_rel = manifest.get("entry", "scene.json")
    ok, scene_path = is_safe_relpath(root, entry_rel)
    if not ok:
        errors.append(f"manifest.json entry invalid: {scene_path}")
        return "unknown"
    scene = load_json(scene_path, errors, entry_rel)
    if not isinstance(scene, dict):
        return "unknown"

    if scene.get("schema") != 1:
        errors.append("scene.json: schema must be 1")
    if kind and scene.get("kind") != kind:
        errors.append(f"scene.json: kind {scene.get('kind')!r} != manifest kind {kind!r}")

    spatial = scene.get("spatial", "2d")
    uses_gpu = spatial == "3d"
    nodes = scene.get("nodes", [])
    node_ids = {n.get("id") for n in nodes if isinstance(n, dict) and n.get("id")}
    if scene.get("rootNodeId") not in node_ids:
        errors.append(f"scene.json: rootNodeId {scene.get('rootNodeId')!r} missing from nodes[]")

    # Assets
    asset_map = {}
    for asset in scene.get("assets", []):
        aid = asset.get("id", "")
        atype = asset.get("type", "")
        src = asset.get("source", "")
        if not aid.startswith("asset://"):
            errors.append(f"scene.json asset id must start with 'asset://': {aid!r}")
        ok, full = is_safe_relpath(root, src)
        if not ok:
            errors.append(f"scene.json asset '{aid}': {full}")
            continue
        if not os.path.isfile(full):
            errors.append(f"scene.json asset '{aid}' missing file: {src}")
            continue
        ext = os.path.splitext(full)[1].lower()
        if atype in ASSET_EXTS and ext not in ASSET_EXTS[atype]:
            warnings.append(f"scene.json asset '{aid}' has unexpected extension '{ext}' for type '{atype}'")
        size = os.path.getsize(full)
        limit = 250 * 1024 * 1024 if atype == "video" else (256 * 1024 if atype == "shader" else 25 * 1024 * 1024)
        if size > limit:
            errors.append(f"scene.json asset '{aid}' exceeds size limit ({size} > {limit} bytes)")
        if atype in ("mesh", "video", "shader"):
            uses_gpu = True
        asset_map[aid] = asset

    # Shaders & Materials
    shader_ids = set()
    for sh in scene.get("shaders", []):
        sid = sh.get("id", "")
        if not sid.startswith("shader://"):
            errors.append(f"scene.json shader id must start with 'shader://': {sid!r}")
        shader_ids.add(sid)
        src = sh.get("source", "")
        if src:
            ok, full = is_safe_relpath(root, src)
            if not ok or not os.path.isfile(full):
                errors.append(f"scene.json shader '{sid}' missing HLSL file: {src}")

    mat_map = {}
    for mat in scene.get("materials", []):
        mid = mat.get("id", "")
        if not mid.startswith("material://"):
            errors.append(f"scene.json material id must start with 'material://': {mid!r}")
        model = mat.get("model", "")
        if model == "builtin":
            bname = mat.get("builtinName")
            if bname != "solidColor":
                errors.append(f"scene.json material '{mid}': builtinName must be 'solidColor' (got {bname!r})")
        elif model == "programmable":
            uses_gpu = True
            if mat.get("shaderId") not in shader_ids:
                errors.append(f"scene.json material '{mid}': unknown shaderId {mat.get('shaderId')!r}")
        else:
            errors.append(f"scene.json material '{mid}': model must be 'builtin' or 'programmable'")
        mat_map[mid] = mat

    # Nodes & Components
    comp_ids = set()
    used_cap_prefixes = set()
    for node in nodes:
        pid = node.get("parentId", "")
        if pid and pid not in node_ids:
            errors.append(f"scene.json node '{node.get('id')}': parentId '{pid}' not found")
        for comp in node.get("components", []):
            cid = comp.get("id", "")
            ckind = comp.get("kind", "")
            if cid:
                comp_ids.add(cid)
            props = {p.get("name"): p.get("default") for p in comp.get("properties", []) if isinstance(p, dict)}

            if ckind == "spriteRenderer":
                has_tex = bool(props.get("texture"))
                has_mat = bool(props.get("materialId"))
                if has_tex and has_mat:
                    errors.append(f"scene.json component '{cid}': spriteRenderer cannot set BOTH texture and materialId (t0 exclusive)")
                if props.get("texture") and props["texture"] not in asset_map:
                    errors.append(f"scene.json component '{cid}': unknown texture asset '{props['texture']}'")
                if props.get("maskTexture") and props["maskTexture"] not in asset_map:
                    errors.append(f"scene.json component '{cid}': unknown maskTexture '{props['maskTexture']}'")
                if props.get("materialId") and props["materialId"] not in mat_map:
                    errors.append(f"scene.json component '{cid}': unknown materialId '{props['materialId']}'")
                bm = props.get("blendMode")
                if bm and bm not in VALID_BLEND_MODES:
                    errors.append(f"scene.json component '{cid}': invalid blendMode '{bm}'")
                if bm and bm != "normal":
                    uses_gpu = True
                mc = props.get("maskChannel")
                if mc and mc not in VALID_MASK_CHANNELS:
                    errors.append(f"scene.json component '{cid}': invalid maskChannel '{mc}'")
                if props.get("maskTexture"):
                    uses_gpu = True
                eff = props.get("effect")
                if eff and eff not in VALID_SPRITE_EFFECTS:
                    errors.append(f"scene.json component '{cid}': invalid effect '{eff}'")
                if eff and eff != "none":
                    uses_gpu = True
                if eff == "depthParallax" and not props.get("depthTexture"):
                    errors.append(f"scene.json component '{cid}': depthParallax requires depthTexture")
                if props.get("depthTexture") and props["depthTexture"] not in asset_map:
                    errors.append(f"scene.json component '{cid}': unknown depthTexture '{props['depthTexture']}'")
                pm = props.get("puppetMode")
                if pm and pm not in VALID_PUPPET_MODES:
                    errors.append(f"scene.json component '{cid}': invalid puppetMode '{pm}'")
                if pm and pm != "none":
                    uses_gpu = True
            elif ckind == "videoRenderer":
                uses_gpu = True
                if props.get("video") not in asset_map:
                    errors.append(f"scene.json component '{cid}': videoRenderer requires valid video asset")
            elif ckind == "meshRenderer":
                uses_gpu = True
                if not props.get("mesh") and not props.get("meshPrimitive"):
                    errors.append(f"scene.json component '{cid}': meshRenderer requires mesh or meshPrimitive")
            elif ckind == "custom":
                mesh_asset = props.get("meshAsset")
                if mesh_asset:
                    uses_gpu = True
                    if mesh_asset not in asset_map:
                        errors.append(f"scene.json component '{cid}': unknown meshAsset '{mesh_asset}'")
            elif ckind == "textRenderer":
                if "value" not in props and ("template" in props or "text" in props):
                    warnings.append(
                        f"scene.json component '{cid}': textRenderer reads property 'value', not 'template'/'text'"
                    )
                tmpl = props.get("value") if isinstance(props.get("value"), str) else (
                    props.get("template") or props.get("text") or ""
                )
                if isinstance(tmpl, str):
                    if re.search(r"\{\{\s*data\.", tmpl):
                        errors.append(
                            f"scene.json component '{cid}': drop the 'data.' prefix in textRenderer placeholders "
                            "— use '{{time.hhmm}}', not '{{data.time.hhmm}}'"
                        )
                    else:
                        for m in re.findall(r"\{\{\s*([a-z]+)\.", tmpl):
                            used_cap_prefixes.add(m)

    prefix_to_cap = {
        "time": "clock.read",
        "weather": "weather.read",
        "tasks": "tasks.read",
        "music": "music.read",
        "stock": "stock.read",
        "system": "system.read",
    }
    for pref in used_cap_prefixes:
        req = prefix_to_cap.get(pref)
        if not req:
            errors.append(f"scene.json uses unknown placeholder prefix '{{{{{pref}.*}}}}'")
        elif req not in caps:
            errors.append(f"scene.json uses '{{{{{pref}.*}}}}' but manifest.json did not declare capability '{req}'")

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


def safe_extract_archive(archive_path, extract_dir, errors):
    if not zipfile.is_zipfile(archive_path):
        errors.append(f"Package file is not a valid ZIP archive: {archive_path}")
        return None
    with zipfile.ZipFile(archive_path, "r") as zf:
        members = zf.infolist()
        if len(members) > 4096:
            errors.append("Archive exceeds maximum entry count (4096)")
            return None
        total_size = 0
        file_names = []
        for info in members:
            raw_name = info.filename.replace("\\", "/")
            if not raw_name or raw_name.endswith("/"):
                continue
            if raw_name.startswith("/") or re.match(r"^[A-Za-z]:", raw_name):
                errors.append(f"Archive contains unsafe absolute path: {info.filename}")
                return None
            parts = [p for p in raw_name.split("/") if p and p != "."]
            if not parts or any(p == ".." for p in parts):
                errors.append(f"Archive contains path traversal: {info.filename}")
                return None
            unix_mode = (info.external_attr >> 16) & 0o170000
            if unix_mode == stat.S_IFLNK:
                errors.append(f"Archive cannot contain symbolic links: {info.filename}")
                return None
            total_size += info.file_size
            if total_size > 512 * 1024 * 1024:
                errors.append("Archive uncompressed payload exceeds 512 MiB limit")
                return None
            file_names.append((info, "/".join(parts)))

        strip_prefix = None
        lower_names = {p.lower() for _, p in file_names}
        if "manifest.json" not in lower_names and "index.html" not in lower_names and file_names:
            tops = {p.split("/", 1)[0] for _, p in file_names if "/" in p}
            if len(tops) == 1:
                candidate = next(iter(tops))
                if f"{candidate}/manifest.json".lower() in lower_names or f"{candidate}/index.html".lower() in lower_names:
                    strip_prefix = candidate + "/"

        for info, clean_rel in file_names:
            target_rel = clean_rel[len(strip_prefix):] if (strip_prefix and clean_rel.startswith(strip_prefix)) else clean_rel
            if not target_rel:
                continue
            out_path = os.path.abspath(os.path.join(extract_dir, target_rel))
            if not out_path.startswith(os.path.abspath(extract_dir) + os.sep):
                errors.append(f"Archive entry escapes extraction root: {clean_rel}")
                return None
            os.makedirs(os.path.dirname(out_path), exist_ok=True)
            with zf.open(info, "r") as src, open(out_path, "wb") as dst:
                dst.write(src.read())
    return extract_dir


def validate_target(target, errors, warnings):
    if os.path.isdir(target):
        ext = os.path.splitext(target)[1] or None
        if os.path.isfile(os.path.join(target, "manifest.json")):
            return validate_scene_package(target, errors, warnings, original_ext=ext)
        if os.path.isfile(os.path.join(target, "index.html")):
            return validate_web_folder(target, errors, warnings)
        errors.append("Directory contains neither manifest.json (Scene package) nor index.html (Web wallpaper).")
        return "unknown"

    if os.path.isfile(target):
        ext = os.path.splitext(target)[1].lower()
        if ext not in VALID_ARCHIVE_EXTS:
            warnings.append(f"Archive extension '{ext}' is non-standard (expected .wdwall / .wdwidget).")
        with tempfile.TemporaryDirectory(prefix="whaledesk_val_") as tmp:
            extracted = safe_extract_archive(target, tmp, errors)
            if not extracted:
                return "unknown"
            if os.path.isfile(os.path.join(extracted, "manifest.json")):
                return validate_scene_package(extracted, errors, warnings, original_ext=ext)
            if os.path.isfile(os.path.join(extracted, "index.html")):
                return validate_web_folder(extracted, errors, warnings)
            errors.append("Archive contains neither manifest.json nor index.html.")
            return "unknown"

    errors.append(f"Package path does not exist: {target}")
    return "unknown"


def main():
    args = sys.argv[1:]
    as_json = "--json" in args
    paths = [a for a in args if not a.startswith("-")]
    if len(paths) != 1:
        print("Usage: python3 validate_package.py <package-dir-or-archive> [--json]", file=sys.stderr)
        return 2

    target = paths[0]
    errors = []
    warnings = []
    route = validate_target(target, errors, warnings)

    ok = len(errors) == 0
    if as_json:
        print(json.dumps({"ok": ok, "backendRoute": route, "errors": errors, "warnings": warnings}, ensure_ascii=False, indent=2))
    else:
        status = "PASS" if ok else "FAIL"
        print(f"[{status}] {target} (route={route}, errors={len(errors)}, warnings={len(warnings)})")
        for e in errors:
            print(f"  ERROR: {e}")
        for w in warnings:
            print(f"  WARN:  {w}")
    return 0 if ok else 1


def _check_preview_dimensions(path, kind, preview_rel, warnings):
    """Warn when a preview image is too small or has the wrong aspect for its card."""
    try:
        with open(path, "rb") as f:
            head = f.read(24)
    except Exception:
        return
    if len(head) < 24 or head[:8] != b"\x89PNG\r\n\x1a\n":
        return
    width, height = struct.unpack(">II", head[16:24])
    if width < 320 or height < 180:
        warnings.append(f"manifest.json: preview '{preview_rel}' is only {width}x{height}; use at least 640x360 (wallpaper) / 640x400 (widget) so cards stay crisp.")
    if width > 0 and height > 0:
        expected = 16.0 / 10.0 if kind == "widget" else 16.0 / 9.0
        actual = width / float(height)
        if abs(actual - expected) / expected > 0.15:
            hint = "16:10 (640x400)" if kind == "widget" else "16:9 (1280x720 or 640x360)"
            warnings.append(f"manifest.json: preview '{preview_rel}' is {width}x{height} ({actual:.2f}:1); expected {hint} so the card is not cropped.")



if __name__ == "__main__":
    sys.exit(main())
