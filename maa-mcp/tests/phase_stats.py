#!/usr/bin/env python3
"""P1：四段计时的分位数统计（t_capture / t_classify / t_probe / t_click）。

背景：`cost_ms` 只给总数，导致"53 页匹配占多少"出现 20.35 ms 与 705 ms 两种结论（差 35 倍）。
`Progressive::run_proposal_step` 现在把四段写进 trace（`capture_ms` / `classify_ms` /
`probe_ms` / `click_ms`），本脚本只做统计，不改任何数据。

重要限制：分段字段是**本次改造后**才有的。仓库里 1024 条历史步只有 `cost_ms`，
所以本脚本会把「有分段样本 / 只有总数」分开统计，并对样本不足的情况直接说明，
不会用 0 冒充。

用法：
    python maa-mcp/tests/phase_stats.py                  # 人读
    python maa-mcp/tests/phase_stats.py --json           # 机器读
    python maa-mcp/tests/phase_stats.py --roots episodes maa-alas/episodes
"""

import argparse
import glob
import json
import os
import statistics
import sys

DEFAULT_ROOTS = ["episodes", "maa-alas/episodes"]
PHASES = ["capture_ms", "classify_ms", "probe_ms", "click_ms"]


def percentile(values, pct):
    if not values:
        return None
    ordered = sorted(values)
    idx = int(round((pct / 100.0) * (len(ordered) - 1)))
    return ordered[idx]


def collect(roots):
    steps = []
    for root in roots:
        for path in glob.glob(os.path.join(root, "ep_*", "trace.jsonl")):
            for line in open(path, encoding="utf-8", errors="replace"):
                line = line.strip()
                if not line:
                    continue
                try:
                    row = json.loads(line)
                except json.JSONDecodeError:
                    continue
                action = row.get("action") or {}
                if action.get("summary"):
                    continue  # 任务级汇总行不计入单步样本
                cost = row.get("cost_ms")
                if not isinstance(cost, (int, float)) or cost <= 0:
                    continue
                steps.append(row)
    return steps


def summarise(steps):
    cost = [int(s["cost_ms"]) for s in steps]
    result = {
        "steps_total": len(steps),
        "cost_ms": {
            "n": len(cost),
            "p50": percentile(cost, 50),
            "p90": percentile(cost, 90),
            "mean": round(sum(cost) / len(cost), 1) if cost else None,
        },
        "phases": {},
        "steps_with_phases": 0,
    }
    with_phases = [s for s in steps if all(isinstance(s.get(k), (int, float)) for k in PHASES)]
    result["steps_with_phases"] = len(with_phases)
    for key in PHASES:
        values = [int(s[key]) for s in with_phases]
        result["phases"][key] = {
            "n": len(values),
            "p50": percentile(values, 50),
            "p90": percentile(values, 90),
            "mean": round(sum(values) / len(values), 1) if values else None,
        }
    if with_phases:
        sums = {k: sum(int(s[k]) for s in with_phases) for k in PHASES}
        total = sum(sums.values())
        result["share_of_four_phases"] = {
            k: (round(v * 100.0 / total, 1) if total else None) for k, v in sums.items()
        }
        result["four_phases_total_ms"] = total
        result["cost_ms_on_same_steps"] = sum(int(s["cost_ms"]) for s in with_phases)
    return result


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--roots", nargs="*", default=DEFAULT_ROOTS)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    steps = collect(args.roots)
    if not steps:
        print("phase_stats: 没有找到含 cost_ms 的步（roots=%s）" % args.roots, file=sys.stderr)
        return 2
    summary = summarise(steps)
    summary["roots"] = args.roots

    if args.json:
        print(json.dumps(summary, ensure_ascii=False, indent=2))
        return 0

    print("=== 单步耗时（roots: %s）===" % ", ".join(args.roots))
    print("步数 = %d" % summary["steps_total"])
    c = summary["cost_ms"]
    print("cost_ms      n=%d  p50=%s  p90=%s  mean=%s" % (c["n"], c["p50"], c["p90"], c["mean"]))
    print()
    print("=== 四段计时（改造后新增字段）===")
    print("含四段字段的步 = %d / %d" % (summary["steps_with_phases"], summary["steps_total"]))
    for key in PHASES:
        p = summary["phases"][key]
        print("%-12s n=%d  p50=%s  p90=%s  mean=%s" % (key, p["n"], p["p50"], p["p90"], p["mean"]))
    if not summary["steps_with_phases"]:
        print()
        print("结论：历史 trace 里没有分段字段（改造前只有 cost_ms），")
        print("      四段 p50/p90 必须用新采集的样本（跑一次 maa_task 即可产出）。")
        print("      不要用估算值填这张表。")
        return 0

    share = summary.get("share_of_four_phases") or {}
    print()
    print("四段合计 = %d ms，同批步的 cost_ms 合计 = %d ms" % (
        summary["four_phases_total_ms"], summary["cost_ms_on_same_steps"]))
    for key in PHASES:
        print("  %-12s 占比 %s%%" % (key, share.get(key)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
