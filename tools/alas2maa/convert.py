#!/usr/bin/env python3
"""Convert ALAS (AzurLaneAutoScript) UI element definitions to MaaFramework v2 pipeline.

ALAS stores every clickable element in ``module/**/*.py`` as one of:

    NAME = Button(area={...}, color={...}, button={...}, file={...})
    NAME = Template(file={...})
    NAME = ButtonGrid(origin=..., delta=..., button_shape=..., grid_shape=...)

Semantics confirmed against ``module/base/button.py``:

* ``file`` is a **full 1280x720 screenshot**; the real template is ``crop(file, area)``.
  ``Template`` files are already small crops and are used as-is.
* detection searches ``area`` expanded by ``offset`` (default 30) on each side.
* ``button`` is the click rect; when a match is found it is shifted by the match
  offset, so a static ``target`` is an approximation of ALAS behaviour.
* default similarity is 0.85.
* gif templates are animated; ALAS matches every frame, MaaPipeline takes one
  still image, so frame 0 is used here.

Output layout (drop into any MaaFramework resource directory):

    <out>/image/alas/<module>/<NAME>.png
    <out>/pipeline/alas_<module>.json
    <out>/report.json

Usage:
    python convert.py --alas ../../alas --out out --server cn
"""
from __future__ import annotations

import argparse
import ast
import json
import shutil
import sys
from collections import Counter, defaultdict
from pathlib import Path

from PIL import Image

SCREEN_W, SCREEN_H = 1280, 720
ROI_PAD = 30          # ALAS Button.match() default offset
THRESHOLD = 0.85      # ALAS Button.match() default similarity
MIN_TEMPLATE = 8      # px, below this template matching is meaningless
MISSING = object()

PROJECT = Path(__file__).resolve().parent.parent.parent
# --clean 默认只清这些由本脚本生成的产物；不整目录删，避免误删用户放在 out/ 里的东西。
CLEAN_TARGETS = ("pipeline", "image", "report.json", "assets.src.json")


def clean_out(out_root, force):
    """校验 --out 后清产物。force=False 只删已知产物；force=True 才整目录删。"""
    if out_root.name != "out":
        print("--clean 拒绝：--out 必须是名为 out 的目录，实际 %s" % out_root, file=sys.stderr)
        return False
    try:
        out_root.relative_to(PROJECT)
    except ValueError:
        print("--clean 拒绝：--out 必须在项目内（%s）" % PROJECT, file=sys.stderr)
        return False
    if not out_root.exists():
        return True
    if force:
        print("--clean --force: 整目录删除 %s" % out_root)
        shutil.rmtree(out_root)
        return True
    for name in CLEAN_TARGETS:
        target = out_root / name
        if target.is_dir():
            print("--clean: 删除 %s" % target)
            shutil.rmtree(target)
        elif target.exists():
            print("--clean: 删除 %s" % target)
            target.unlink()
    return True


# ---------------------------------------------------------------- value helpers

def pick(value, server: str):
    """Pick one server variant out of a {server: value} dict."""
    if isinstance(value, dict):
        if value.get(server) is not None:
            return value[server]
        if value.get("cn") is not None:
            return value["cn"]
        return MISSING
    return value


def as_rect(value):
    """(x1, y1, x2, y2) -> tuple, or None when unusable."""
    if value is MISSING or value is None:
        return None
    if isinstance(value, (list, tuple)) and len(value) == 4:
        try:
            x1, y1, x2, y2 = (int(v) for v in value)
        except (TypeError, ValueError):
            return None
        if x2 <= x1 or y2 <= y1:
            return None
        return x1, y1, x2, y2
    return None


def as_color(value):
    if value is MISSING or value is None:
        return None
    if isinstance(value, (list, tuple)) and len(value) == 3:
        try:
            rgb = [int(v) for v in value]
        except (TypeError, ValueError):
            return None
        if any(c < 0 or c > 255 for c in rgb):
            return None
        return rgb
    return None


def rect_to_xywh(rect):
    x1, y1, x2, y2 = rect
    return [x1, y1, x2 - x1, y2 - y1]


def clamp_roi(rect, pad=ROI_PAD):
    x1, y1, x2, y2 = rect
    x1 = max(0, x1 - pad)
    y1 = max(0, y1 - pad)
    x2 = min(SCREEN_W, x2 + pad)
    y2 = min(SCREEN_H, y2 + pad)
    if x2 <= x1 or y2 <= y1:
        return None
    return [x1, y1, x2 - x1, y2 - y1]


def in_screen(rect):
    x1, y1, x2, y2 = rect
    return 0 <= x1 and 0 <= y1 and x2 <= SCREEN_W and y2 <= SCREEN_H


# ---------------------------------------------------------------- AST extraction

def literal_kwargs(call: ast.Call):
    kwargs = {}
    for kw in call.keywords:
        if kw.arg is None:
            raise ValueError("**kwargs")
        kwargs[kw.arg] = ast.literal_eval(kw.value)
    return kwargs


def find_definitions(py_path: Path):
    """Yield (name, kind, kwargs, lineno) for top-level Button/Template/ButtonGrid."""
    try:
        source = py_path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError):
        return
    try:
        tree = ast.parse(source)
    except SyntaxError:
        return

    for node in tree.body:                      # top-level only
        if not isinstance(node, ast.Assign):
            continue
        if len(node.targets) != 1 or not isinstance(node.targets[0], ast.Name):
            continue
        call = node.value
        if not isinstance(call, ast.Call):
            continue
        func = getattr(call.func, "id", None)
        if func not in ("Button", "Template", "ButtonGrid"):
            continue
        try:
            kwargs = literal_kwargs(call)
        except Exception:
            yield node.targets[0].id, func, None, node.lineno
            continue
        yield node.targets[0].id, func, kwargs, node.lineno


# ---------------------------------------------------------------- conversion

class Converter:
    def __init__(self, alas_root: Path, out_root: Path, server: str):
        self.alas_root = alas_root
        self.out_root = out_root
        self.server = server
        self.nodes = defaultdict(dict)          # module -> {node_name: node}
        self.used_images = {}                   # dest path -> source
        self.used_names = defaultdict(set)      # module -> node names
        self.stats = Counter()
        self.skipped = []
        self.warnings = []
        self.manifest = []                      # 溯源清单，ID 由 C++ 侧派生

    # -- helpers ---------------------------------------------------------
    def skip(self, reason, path, name, lineno, extra=""):
        self.skipped.append({
            "reason": reason,
            "file": str(path.relative_to(self.alas_root)).replace("\\", "/"),
            "name": name,
            "line": lineno,
            "extra": extra,
        })
        self.stats[f"skip:{reason}"] += 1

    def unique_node_name(self, module, base):
        name = f"ALAS_{module}_{base}"
        if name not in self.used_names[module]:
            self.used_names[module].add(name)
            return name
        i = 2
        while f"{name}_{i}" in self.used_names[module]:
            i += 1
        name = f"{name}_{i}"
        self.used_names[module].add(name)
        return name

    def make_template(self, source: Path, area, module: str, base: str):
        """Crop (full-screenshot assets) or copy (small templates) into out/image.

        Returns (relative template path, (w, h)) or None on failure.
        """
        try:
            with Image.open(source) as raw:
                if getattr(raw, "n_frames", 1) > 1:
                    raw.seek(0)                 # gif -> first frame
                img = raw.convert("RGB")
        except Exception as exc:                # noqa: BLE001 - report and skip
            self.stats["err:image"] += 1
            self.warnings.append(f"{module}/{base}: cannot open {source}: {exc}")
            return None

        cropped = False
        if area:
            x1, y1 = max(0, area[0]), max(0, area[1])
            x2, y2 = min(img.width, area[2]), min(img.height, area[3])
            if x2 <= x1 or y2 <= y1:
                self.stats["err:empty_crop"] += 1
                return None
            if (x2 - x1, y2 - y1) != img.size:
                img = img.crop((x1, y1, x2, y2))
                cropped = True
        if min(img.size) < MIN_TEMPLATE:
            self.warnings.append(f"{module}/{base}: tiny template {img.size[0]}x{img.size[1]}")

        rel_dir = Path("alas") / module.lower()
        dest_dir = self.out_root / "image" / rel_dir
        dest_dir.mkdir(parents=True, exist_ok=True)
        dest = dest_dir / f"{base}.png"
        if str(dest) in self.used_images and self.used_images[str(dest)] != source:
            i = 2
            while (dest_dir / f"{base}_{i}.png").exists():
                i += 1
            dest = dest_dir / f"{base}_{i}.png"

        img.save(dest, "PNG")
        self.used_images[str(dest)] = source
        self.stats["images"] += 1
        if cropped:
            self.stats["cropped"] += 1
        return str(rel_dir / dest.name).replace("\\", "/"), img.size

    def add_node(self, module, base, node, path=None, lineno=0):
        full = self.unique_node_name(module, base)
        self.nodes[module][full] = node
        self.stats["nodes"] += 1
        # 溯源清单：只记「哪个文件的哪个变量产出哪个节点」，不参与命名。
        # ID 由 C++ 侧按 (file, name) 派生，所以这里绝不能提前拼名字。
        template = node.get("template")
        if path is not None:
            self.manifest.append({
                "module": module,
                "name": base,
                "node": full,
                "file": str(path.relative_to(self.alas_root)).replace("\\", "/"),
                "line": lineno,
                "kind": "template" if template else "direct",
                "tmpl": template[0] if isinstance(template, list) and template else "",
                "roi": node.get("roi") or [0, 0, 0, 0],
            })
        return full

    # -- per definition --------------------------------------------------
    def convert_button(self, module, name, kwargs, path, lineno):
        area = as_rect(pick(kwargs.get("area", MISSING), self.server))
        button = as_rect(pick(kwargs.get("button", MISSING), self.server))
        color = as_color(pick(kwargs.get("color", MISSING), self.server))
        file_value = pick(kwargs.get("file", MISSING), self.server)

        node = {}
        if isinstance(file_value, str) and file_value:
            source = (self.alas_root / file_value.lstrip("./")).resolve()
            if not source.is_file():
                self.skip("missing_image", path, name, lineno, file_value)
                return
            result = self.make_template(source, area, module, name)
            if result is None:
                self.skip("crop_failed", path, name, lineno, file_value)
                return
            template, (tw, th) = result

            if area and not in_screen(area):
                self.warnings.append(f"{module}/{name}: area {area} outside 1280x720")
            if button and not in_screen(button):
                self.warnings.append(f"{module}/{name}: button {button} outside 1280x720")

            roi = clamp_roi(area) if area else None
            if roi and (roi[2] < tw or roi[3] < th):
                self.warnings.append(f"{module}/{name}: roi {roi} < template {tw}x{th}, dropped")
                roi = None

            node["recognition"] = "TemplateMatch"
            node["template"] = [template]
            if roi:
                node["roi"] = roi
            node["threshold"] = THRESHOLD
            node["action"] = "Click" if button else "DoNothing"
            if button:
                node["target"] = rect_to_xywh(button)
        elif color is not None and area is not None:
            node["recognition"] = "ColorMatch"
            node["roi"] = rect_to_xywh(area)
            node["expected"] = [color]
            node["count"] = max(1, ((area[2] - area[0]) * (area[3] - area[1])) // 8)
            node["action"] = "Click" if button else "DoNothing"
            if button:
                node["target"] = rect_to_xywh(button)
            self.stats["color_nodes"] += 1
        elif button is not None:
            node["recognition"] = "DirectHit"
            node["action"] = "Click"
            node["target"] = rect_to_xywh(button)
            self.stats["direct_nodes"] += 1
        else:
            self.skip("no_image_no_color_no_button", path, name, lineno)
            return

        self.add_node(module, name, node, path, lineno)

    def convert_template(self, module, name, kwargs, path, lineno):
        file_value = pick(kwargs.get("file", MISSING), self.server)
        if not isinstance(file_value, str) or not file_value:
            self.skip("template_without_file", path, name, lineno)
            return
        source = (self.alas_root / file_value.lstrip("./")).resolve()
        if not source.is_file():
            self.skip("missing_image", path, name, lineno, file_value)
            return
        result = self.make_template(source, None, module, name)   # already a small crop
        if result is None:
            self.skip("crop_failed", path, name, lineno, file_value)
            return
        template, (tw, th) = result
        if tw >= SCREEN_W or th >= SCREEN_H:
            self.stats["skip:fullscreen_template"] += 1
            self.skip("fullscreen_template", path, name, lineno, f"{tw}x{th}")
            return

        self.add_node(module, name, {
            "recognition": "TemplateMatch",
            "template": [template],
            "threshold": THRESHOLD,
            "action": "DoNothing",
        }, path, lineno)

    def convert_grid(self, module, name, kwargs, path, lineno):
        try:
            origin = tuple(int(v) for v in kwargs["origin"])
            delta = tuple(int(v) for v in kwargs["delta"])
            shape = tuple(int(v) for v in kwargs["button_shape"])
            grid = tuple(int(v) for v in kwargs["grid_shape"])
        except Exception:
            self.skip("grid_dynamic_args", path, name, lineno)
            return

        cols, rows = grid[0], grid[1]
        bw, bh = shape[0], shape[1]
        if cols <= 0 or rows <= 0 or bw <= 0 or bh <= 0:
            self.skip("grid_invalid_shape", path, name, lineno)
            return
        if cols * rows > 400:
            self.skip("grid_too_large", path, name, lineno, f"{cols}x{rows}")
            return

        for gy in range(rows):
            for gx in range(cols):
                bx = origin[0] + gx * delta[0]
                by = origin[1] + gy * delta[1]
                if not in_screen((bx, by, bx + bw, by + bh)):
                    self.warnings.append(f"{module}/{name}[{gx},{gy}]: target outside screen")
                self.add_node(module, f"{name}_{gx}_{gy}", {
                    "recognition": "DirectHit",
                    "action": "Click",
                    "target": [bx, by, bw, bh],
                }, path, lineno)

    # -- driver ----------------------------------------------------------
    def run(self):
        py_files = sorted((self.alas_root / "module").rglob("*.py"))
        for py_path in py_files:
            rel = py_path.relative_to(self.alas_root / "module")
            module = (rel.parts[0] if len(rel.parts) > 1 else rel.stem).upper()
            if module == "BASE":
                continue
            for name, kind, kwargs, lineno in find_definitions(py_path):
                if kwargs is None:
                    self.skip("non_literal_args", py_path, name, lineno)
                    continue
                self.stats[f"def:{kind}"] += 1
                if kind == "Button":
                    self.convert_button(module, name, kwargs, py_path, lineno)
                elif kind == "Template":
                    self.convert_template(module, name, kwargs, py_path, lineno)
                else:
                    self.convert_grid(module, name, kwargs, py_path, lineno)

    def write(self):
        pipeline_dir = self.out_root / "pipeline"
        pipeline_dir.mkdir(parents=True, exist_ok=True)
        for module, nodes in sorted(self.nodes.items()):
            out = pipeline_dir / f"alas_{module.lower()}.json"
            out.write_text(json.dumps(nodes, indent=4, ensure_ascii=False), encoding="utf-8")
            self.stats["pipeline_files"] += 1

        # 溯源清单：只给原料，ID 与校验由 maa_mcp 的 asset_registry 负责
        manifest_path = self.out_root / "assets.src.json"
        manifest_path.write_text(
            json.dumps({"version": 1, "assets": self.manifest}, indent=2, ensure_ascii=False),
            encoding="utf-8",
        )

        report = {
            "alas_root": str(self.alas_root),
            "server": self.server,
            "stats": dict(self.stats),
            "warnings": self.warnings,
            "skipped": self.skipped,
            "manifest_entries": len(self.manifest),
            "nodes_per_module": {m: len(n) for m, n in sorted(self.nodes.items())},
        }
        (self.out_root / "report.json").write_text(
            json.dumps(report, indent=2, ensure_ascii=False), encoding="utf-8"
        )
        return report


def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("--alas", default="../../alas", help="ALAS repository root")
    parser.add_argument("--out", default="out", help="output root")
    parser.add_argument("--server", default="cn", choices=["cn", "en", "jp", "tw"])
    parser.add_argument("--clean", action="store_true",
                        help="wipe generated pipeline/ image/ and manifest files first")
    parser.add_argument("--force", action="store_true",
                        help="with --clean, rmtree the whole --out dir (still restricted to project out/)")
    args = parser.parse_args(argv)

    alas_root = Path(args.alas).resolve()
    if not (alas_root / "module").is_dir():
        print(f"not an ALAS repo: {alas_root}", file=sys.stderr)
        return 2

    out_root = Path(args.out).resolve()
    if args.clean and not clean_out(out_root, args.force):
        return 2
    if args.force and not args.clean:
        print("--force 需要配合 --clean", file=sys.stderr)
        return 2

    converter = Converter(alas_root, out_root, args.server)
    converter.run()
    report = converter.write()

    stats = report["stats"]
    print(f"server      : {report['server']}")
    print(f"definitions : Button={stats.get('def:Button', 0)} "
          f"Template={stats.get('def:Template', 0)} ButtonGrid={stats.get('def:ButtonGrid', 0)}")
    print(f"nodes       : {stats.get('nodes', 0)}")
    print(f"images      : {stats.get('images', 0)} (cropped {stats.get('cropped', 0)})")
    print(f"pipeline    : {stats.get('pipeline_files', 0)} files")
    print(f"skipped     : {len(report['skipped'])}")
    for reason, count in sorted((k, v) for k, v in stats.items() if k.startswith("skip:")):
        print(f"  - {reason[5:]}: {count}")
    print(f"warnings    : {len(report['warnings'])}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
