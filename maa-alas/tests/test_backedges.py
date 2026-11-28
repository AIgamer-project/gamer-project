#!/usr/bin/env python3
"""页面图返回边回归测试（device-free）。

锁两件事：
  1. 每个页面都能沿边（反向）走回 page_main_white —— 否则 plan_runner 的
     go_home / P2 锚定在数据层就是死路（2026-11-28 真机事故）。
  2. 没有把"名字里带 BACK 但不是返回键"的节点当返回按钮写进图
     （典型：ALAS_EQUIPMENT_FLEET_2_BACKLINE_3 是舰队槽位）。

纯 stdlib：python3 maa-alas/tests/test_backedges.py
"""

import collections
import json
import pathlib
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
GRAPH = ROOT / "maa-alas" / "graph"
BAD_BUTTON_HINTS = ("BACKLINE", "BACKGROUND")


def reachable_to(target, edges):
    parents = collections.defaultdict(list)
    for edge in edges:
        for nxt in edge.get("to", []):
            parents[nxt].append(edge["from"])
    seen, queue = {target}, [target]
    while queue:
        cur = queue.pop()
        for prev in parents[cur]:
            if prev not in seen:
                seen.add(prev)
                queue.append(prev)
    return seen


def main():
    edges = json.loads((GRAPH / "edges.json").read_text(encoding="utf-8"))["edges"]
    pages = json.loads((GRAPH / "pages.json").read_text(encoding="utf-8"))["pages"]
    ok = True

    seen = reachable_to("page_main_white", edges)
    missing = sorted(set(pages) - seen)
    print("可达 page_main_white：%d/%d" % (len(seen), len(pages)))
    if missing:
        print("FAIL 仍不可达：%s" % ", ".join(missing))
        ok = False

    bad = [e for e in edges if any(h in e.get("button", "") for h in BAD_BUTTON_HINTS)]
    if bad:
        for edge in bad:
            print("FAIL 误把非返回节点当返回键：%s --%s-->" % (edge["from"], edge["button"]))
        ok = False

    auto = [e for e in edges if str(e.get("source", "")).startswith("auto:backedge")]
    print("自动补的返回边：%d 条（status=declared，真机验证后再回填 evidence）" % len(auto))

    if ok:
        print("PASSED")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main())
