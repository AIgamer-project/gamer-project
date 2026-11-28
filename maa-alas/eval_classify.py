#!/usr/bin/env python3
"""离线分类器评估：用保存的截图跑 PAGE_CLASSIFY 同款逻辑，算逐页准确率。

分类链、roi（已在 build_classify.py 里外扩 30 px）、阈值、模板路径全部读
`alas_nav_classify.json`，算法与 MaaFramework TemplateMatcher 一致：
cv2.matchTemplate + TM_CCOEFF_NORMED，按 next 顺序第一个命中生效。

标注文件一行一个样本：
    {"image": "relative/or/absolute.png", "page": "page_main_white"}

用法：
    python eval_classify.py --labels labels.jsonl
    python eval_classify.py --labels labels.jsonl --verbose
"""

import argparse
import json
import sys
from pathlib import Path

import cv2

ROOT = Path(__file__).resolve().parent
DEFAULT_OUT = ROOT.parent / "tools" / "alas2maa" / "out"
DEFAULT_CLASSIFY = DEFAULT_OUT / "pipeline" / "alas_nav_classify.json"
UNKNOWN = "page_unknown"


def load_chain(path):
    data = json.loads(Path(path).read_text(encoding="utf-8"))
    order = (data.get("PAGE_CLASSIFY") or {}).get("next") or []
    nodes = []
    for name in order:
        if name == "PAGE_UNKNOWN":
            continue
        node = data.get(name) or {}
        templates = node.get("template") or []
        if not templates:
            continue
        nodes.append({
            "name": name,
            "page": name[len("PAGE_"):],
            "templates": templates,
            "roi": node.get("roi"),
            "threshold": node.get("threshold", 0.85),
        })
    return nodes


_cache = {}


def template(path):
    if path not in _cache:
        image = cv2.imread(str(path), cv2.IMREAD_COLOR)
        _cache[path] = image
    return _cache[path]


def predict(nodes, image_root, image):
    for node in nodes:
        roi = node["roi"]
        if roi:
            x, y, w, h = roi
            x = max(0, x)
            y = max(0, y)
            crop = image[y:y + h, x:x + w]
        else:
            crop = image
        if crop.size == 0:
            continue
        best = -1.0
        for rel in node["templates"]:
            tpl = template(Path(image_root) / rel)
            if tpl is None or tpl.shape[0] > crop.shape[0] or tpl.shape[1] > crop.shape[1]:
                continue
            result = cv2.matchTemplate(crop, tpl, cv2.TM_CCOEFF_NORMED)
            score = float(result.max()) if result.size else -1.0
            if score > best:
                best = score
        if best >= node["threshold"]:
            return node["page"], best
    return UNKNOWN, 0.0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--labels", required=True, help="JSONL: {image, page}")
    parser.add_argument("--classify", default=str(DEFAULT_CLASSIFY))
    parser.add_argument("--image-root", default=str(DEFAULT_OUT / "image"))
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()

    nodes = load_chain(args.classify)
    if not nodes:
        raise SystemExit("分类链为空: %s" % args.classify)

    rows = []
    for lineno, raw in enumerate(Path(args.labels).read_text(encoding="utf-8").splitlines(), 1):
        raw = raw.strip()
        if not raw:
            continue
        try:
            row = json.loads(raw)
        except json.JSONDecodeError as exc:
            raise SystemExit("%s:%d 解析失败: %s" % (args.labels, lineno, exc))
        rows.append(row)

    ok = 0
    per_page = {}
    errors = []
    for row in rows:
        image_path = Path(row["image"])
        if not image_path.is_absolute():
            base = Path(args.labels).resolve().parent
            candidate = base / image_path
            if not candidate.is_file():
                candidate = ROOT / image_path
            image_path = candidate
        image = cv2.imread(str(image_path), cv2.IMREAD_COLOR)
        if image is None:
            errors.append((row, "<cannot read image>", 0.0))
            continue
        page, score = predict(nodes, args.image_root, image)
        expected = row["page"]
        hit = page == expected
        ok += hit
        stat = per_page.setdefault(expected, [0, 0])
        stat[0 if hit else 1] += 1
        if args.verbose or not hit:
            print("%-4s %-28s -> %-24s (%.3f)  %s"
                  % ("ok" if hit else "FAIL", expected, page, score, image_path.name))
        if not hit:
            errors.append((row, page, score))

    total = sum(a + b for a, b in per_page.values())
    print("accuracy %d/%d = %.1f%% (labels %d, skipped %d)"
          % (ok, total, (100.0 * ok / total) if total else 0.0, total, len(rows) - total))
    for page, (good, bad) in sorted(per_page.items()):
        if bad:
            print("  %-28s ok=%d fail=%d" % (page, good, bad))
    return 0 if not errors else 1


if __name__ == "__main__":
    sys.exit(main())
