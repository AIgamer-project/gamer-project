#!/usr/bin/env python3
"""P0-1：热/冷分类表生成器（离线，确定性）。

输入：`maa-alas/usage/frequent-tasks.json`（JIT-6 产物，按 L0 trace 真实调用次数排序）
输出：`maa-alas/usage/hot-cold.json`

分类规则（写死，不随实现改）：
    hot   count >= 50 且 blocked=false        —— 每天都在跑
    warm  count >= 10 且 blocked=false        —— 周期性
    cold  其余                                —— 低频 / 一次性
    blocked 命中安全清单（邮件/购买）          —— 只统计，不参与调度

落盘字段显式标注数据来源与样本量，便于以后复核「这张表凭什么这么分」。

用法：
    python maa-alas/hotcold.py            # 写盘
    python maa-alas/hotcold.py --check     # 只校验产物是否最新（0=最新，1=过期）
    python maa-alas/hotcold.py --json      # 摘要打到 stdout，不写盘
"""

import argparse
import hashlib
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
USAGE_DIR = ROOT / "usage"
SOURCE = USAGE_DIR / "frequent-tasks.json"
TARGET = USAGE_DIR / "hot-cold.json"

HOT_MIN = 50
WARM_MIN = 10
SCHEMA = 1


def load_source():
    if not SOURCE.is_file():
        raise SystemExit("缺少 %s，先跑 python maa-alas/usage.py" % SOURCE)
    raw = SOURCE.read_bytes()
    return json.loads(raw.decode("utf-8")), hashlib.sha256(raw).hexdigest()


def classify(entry):
    if entry.get("blocked"):
        return "blocked"
    count = int(entry.get("count") or 0)
    if count >= HOT_MIN:
        return "hot"
    if count >= WARM_MIN:
        return "warm"
    return "cold"


def build(doc, source_sha):
    source = doc.get("source") or {}
    entries = doc.get("entries") or []
    buckets = {"hot": [], "warm": [], "cold": [], "blocked": []}
    for entry in entries:
        kind = classify(entry)
        buckets[kind].append({
            "id": entry.get("id"),
            "count": entry.get("count"),
            "share": entry.get("share"),
            "call": entry.get("call"),
            "why": entry.get("blocked_reason"),
        })
    order = {"hot": 0, "warm": 1, "cold": 2, "blocked": 3}
    for kind in buckets:
        buckets[kind].sort(key=lambda item: (-int(item["count"] or 0), item["id"] or ""))

    return {
        "schema": SCHEMA,
        "file_purpose": "热/冷分类表（P0）：把真实调用频次切成 hot/warm/cold/blocked，供调度与优化优先级使用；由 python maa-alas/hotcold.py 生成，勿手改",
        "generated_by": "python maa-alas/hotcold.py",
        "rule": {
            "hot": "count >= %d 且 blocked=false" % HOT_MIN,
            "warm": "count >= %d 且 blocked=false" % WARM_MIN,
            "cold": "其余（含 count=0）",
            "blocked": "命中 maa-alas/config/safety.json（邮件/购买等），只统计不调度",
        },
        "provenance": {
            "source_file": "maa-alas/usage/frequent-tasks.json",
            "source_sha256": source_sha,
            "episodes": source.get("episodes"),
            "task_calls": source.get("task_calls"),
            "distinct_tasks": source.get("distinct_tasks"),
            "first_seen": source.get("first_seen"),
            "last_seen": source.get("last_seen"),
            "source_top": source.get("top"),
            "counting_rule": doc.get("counting_rule"),
        },
        "counts": {kind: len(items) for kind, items in buckets.items()},
        "hot": buckets["hot"],
        "warm": buckets["warm"],
        "cold": buckets["cold"],
        "blocked": buckets["blocked"],
    }


def serialise(doc):
    return json.dumps(doc, ensure_ascii=False, indent=4) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    source_doc, source_sha = load_source()
    doc = build(source_doc, source_sha)
    text = serialise(doc)

    if args.check:
        if not TARGET.is_file():
            print("missing: %s" % TARGET)
            return 1
        same = TARGET.read_text(encoding="utf-8") == text
        print(("fresh: %s" if same else "stale: %s") % TARGET)
        return 0 if same else 1

    if args.json:
        print(json.dumps(doc["counts"], ensure_ascii=False))
        print("provenance: episodes=%s task_calls=%s distinct=%s" % (
            doc["provenance"]["episodes"], doc["provenance"]["task_calls"],
            doc["provenance"]["distinct_tasks"]))
        return 0

    USAGE_DIR.mkdir(parents=True, exist_ok=True)
    if TARGET.is_file() and TARGET.read_text(encoding="utf-8") == text:
        print("unchanged: %s" % TARGET)
    else:
        TARGET.write_text(text, encoding="utf-8")
        print("written: %s" % TARGET)
    print("hot=%d warm=%d cold=%d blocked=%d  (episodes=%s / task_calls=%s)" % (
        doc["counts"]["hot"], doc["counts"]["warm"], doc["counts"]["cold"],
        doc["counts"]["blocked"], doc["provenance"]["episodes"],
        doc["provenance"]["task_calls"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
