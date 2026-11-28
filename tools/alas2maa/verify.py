#!/usr/bin/env python3
"""Sanity-check the pipeline JSON produced by convert.py."""
from __future__ import annotations

import json
import sys
from collections import Counter
from pathlib import Path

W, H = 1280, 720


def check(root: Path) -> int:
    image_root = root / "image"
    pipeline_files = sorted((root / "pipeline").glob("*.json"))
    if not pipeline_files:
        print("no pipeline files", file=sys.stderr)
        return 2

    names = Counter()
    kinds = Counter()
    missing_template = []
    out_of_screen = []
    bad_threshold = []
    node_total = 0

    for path in pipeline_files:
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            print(f"INVALID JSON {path.name}: {exc}", file=sys.stderr)
            return 1
        if not isinstance(data, dict) or not data:
            print(f"EMPTY {path.name}", file=sys.stderr)
            return 1
        for name, node in data.items():
            node_total += 1
            names[name] += 1
            kinds[node.get("recognition", "?")] += 1

            for rel in node.get("template", []):
                if not (image_root / rel).is_file():
                    missing_template.append((path.name, name, rel))

            roi = node.get("roi")
            if roi:
                x, y, w, h = roi
                if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > W or y + h > H:
                    out_of_screen.append((path.name, name, "roi", roi))
            target = node.get("target")
            if isinstance(target, list) and len(target) == 4:
                x, y, w, h = target
                if x < 0 or y < 0 or w <= 0 or h <= 0 or x + w > W or y + h > H:
                    out_of_screen.append((path.name, name, "target", target))

            threshold = node.get("threshold")
            if threshold is not None and not (0.0 < float(threshold) <= 1.0):
                bad_threshold.append((path.name, name, threshold))

    dupes = {n: c for n, c in names.items() if c > 1}
    print(f"files        : {len(pipeline_files)}")
    print(f"nodes        : {node_total}")
    print(f"recognition  : {dict(kinds)}")
    print(f"missing img  : {len(missing_template)}")
    print(f"out of screen: {len(out_of_screen)}")
    print(f"bad threshold: {len(bad_threshold)}")
    print(f"dupe names   : {len(dupes)}")

    for label, rows in (("missing", missing_template), ("oob", out_of_screen)):
        for row in rows[:5]:
            print(f"  {label}: {row}")

    return 0 if not (missing_template or out_of_screen or bad_threshold or dupes) else 1


if __name__ == "__main__":
    raise SystemExit(check(Path(sys.argv[1] if len(sys.argv) > 1 else "out").resolve()))
