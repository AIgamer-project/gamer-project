#!/usr/bin/env python3
"""规整 edges.json，让 compile.py 的两条硬约束同时成立：

  1. ambiguous=true 的边必须有 >=2 个 target；
  2. 同一 (from,to) 只能有一条边（compile 用 NAV_STEP_<from>_to_<to> 当节点名）。

做法：同一 (from,to) 的多条边只保留证据最强的一条（support 高者优先，其次按钮名最短），
其余写进 edges.dropped.json 备查；单词目标的边一律 ambiguous=false。

用法：python3 maa-alas/normalize_edges.py [--write]
"""

import argparse
import json
import pathlib
import shutil

GRAPH = pathlib.Path(__file__).resolve().parent / "graph"
EDGES = GRAPH / "edges.json"
DROPPED = GRAPH / "edges.dropped.json"


def support(edge):
    return edge.get("evidence", {}).get("support", 0)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--write", action="store_true")
    args = ap.parse_args()

    doc = json.loads(EDGES.read_text(encoding="utf-8"))
    edges = doc["edges"]

    groups = {}
    for edge in edges:
        for target in edge.get("to", []):
            groups.setdefault((edge["from"], target), []).append(edge)

    keep, dropped = [], []
    for (frm, to), group in groups.items():
        if len(group) == 1:
            keep.append((group[0], to))
            continue
        best = sorted(group, key=lambda e: (-support(e), len(e.get("button", "")), e.get("button", "")))[0]
        keep.append((best, to))
        for edge in group:
            if edge is not best:
                dropped.append({"from": frm, "to": to, "button": edge.get("button"),
                                "support": support(edge), "kept": best.get("button")})

    # 重建：一条边可能覆盖多个 target，按 from 聚合回单条边
    rebuilt, index = [], {}
    for edge, to in keep:
        key = id(edge)
        if key in index:
            row = index[key]
            if to not in row["to"]:
                row["to"].append(to)
        else:
            row = {k: v for k, v in edge.items()}
            row["to"] = [to]
            index[key] = row
            rebuilt.append(row)

    changed_ambiguous = 0
    for row in rebuilt:
        want = len(row["to"]) > 1
        if bool(row.get("ambiguous")) != want:
            row["ambiguous"] = want
            changed_ambiguous += 1

    print("边数 %d -> %d；丢弃重复边 %d 条；修正 ambiguous %d 条"
          % (len(edges), len(rebuilt), len(dropped), changed_ambiguous))
    for item in dropped[:12]:
        print("  丢弃 %s --%s--> %s（保留 %s）"
              % (item["from"], item["button"], item["to"], item["kept"]))

    if not args.write:
        print("（未写盘；加 --write 生效）")
        return 0

    shutil.copy2(EDGES, EDGES.with_suffix(".json.bak"))
    DROPPED.write_text(json.dumps(dropped, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    doc["edges"] = rebuilt
    EDGES.write_text(json.dumps(doc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print("已写入 %s（备份 edges.json.bak，丢弃清单 edges.dropped.json）" % EDGES)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
