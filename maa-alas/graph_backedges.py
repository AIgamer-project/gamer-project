#!/usr/bin/env python3
"""给页面图补「返回边」——治 `go_home` 的结构性死路。

背景（2026-11-28 真机暴露）：
    pages.json 54 个页面、edges.json 127 条边**全是前进边**；
    `page_main_white` 有 13 条出边、**0 条入边**，反向可达主界面的页面数 = 1/54。
    于是 plan_runner 每步前的 go_home()（P2 锚定）在数据层永远无法成功。

做法：
    1. 每个页面的「父页」= 指向它的入边里 evidence.support 最高的那条的 from；
    2. 返回按钮从**同 family 的 pipeline 文件**里挑 BACK/QUIT/EXIT/RETURN/CLOSE 节点；
    3. 生成的边一律 status="declared"、evidence 全零（真机验证后再回填），
       source 标记 auto:backedge-v1，方便日后整体回溯/重算。

用法：
    python3 maa-alas/graph_backedges.py            # 只出报告（默认）
    python3 maa-alas/graph_backedges.py --write    # 真的写进 edges.json（先备份）
"""

import argparse
import collections
import json
import pathlib
import re
import shutil

ROOT = pathlib.Path(__file__).resolve().parent.parent
GRAPH = ROOT / "maa-alas" / "graph"
PIPELINE = ROOT / "tools" / "alas2maa" / "out" / "pipeline"
BACK_RE = re.compile(r"BACK|QUIT|EXIT|RETURN|CLOSE")
GENERIC_BACK = ("ALAS_UI_BACK_ARROW", "ALAS_UI_WHITE_BACK_ARROW_WHITE")
MARK = "auto:backedge-v1"


def load_module_nodes():
    """family -> {node_name: file_name}（只收 pipeline 里的节点）。"""
    modules = {}
    node_owner = {}
    for path in sorted(PIPELINE.glob("*.json")):
        data = json.loads(path.read_text(encoding="utf-8"))
        family = path.stem.replace("alas_", "")
        modules.setdefault(family, {})
        for name in data:
            modules[family][name] = path.name
            node_owner.setdefault(name, family)
    return modules, node_owner


def parent_of(page, edges):
    """父页 = 入边中 evidence.support 最高的 from；同分取先出现。"""
    ins = []
    for edge in edges:
        if page in edge.get("to", []):
            ins.append((edge.get("evidence", {}).get("support", 0), edge["from"]))
    if not ins:
        return None, 0
    ins.sort(key=lambda item: -item[0])
    return ins[0][1], len(ins)


# 只对**语义确实明确**的页面用专属返回节点；其余一律用 ALAS 的通用返回箭头。
# 教训：按 token 子串匹配会挑出 ALAS_EQUIPMENT_FLEET_2_BACKLINE_3（舰队槽位）
# 这种"名字里带 BACK 但根本不是返回键"的节点，宁可保守。
SPECIFIC_BACK = {
    "page_exercise_prepare": "ALAS_EXERCISE_BACK_TO_LIST",
    "page_island_transport": "ALAS_ISLAND_ISLAND_TRANSPORT_LIST_BACK",
    "page_game_room": "ALAS_MINIGAME_BACK",
    "page_raid": "ALAS_RAID_RPG_BACK",
    "page_shop": "ALAS_UI_SHOP_BACK_ARROW",
    "page_island_shop": "ALAS_UI_SHOP_BACK_ARROW",
}


def pick_back_node(page, family, all_nodes, pages):
    """挑返回按钮：白名单里的专属节点 > ALAS 通用返回箭头。

    pages.json 的 `family` 与 pipeline 文件名不是一套命名（family=academy 的页面
    节点在 campaign 模块里），所以不要按 family 查文件。
    """
    specific = SPECIFIC_BACK.get(page)
    if specific and specific in all_nodes:
        return specific, "白名单专属返回节点"
    for generic in GENERIC_BACK:
        if generic in all_nodes:
            return generic, "通用返回箭头"
    return None, "找不到任何返回节点"


def build(edges_doc, pages_doc):
    modules, node_owner = load_module_nodes()
    all_nodes = set(node_owner)
    pages = pages_doc["pages"]
    edges = edges_doc["edges"]
    have_back = {e["from"] for e in edges if BACK_RE.search(e.get("button", ""))}

    plan, skipped = [], []
    for page in sorted(pages):
        if page in ("page_main_white", "page_main"):
            # 两个主界面形态都是"根"，没有返回语义
            continue
        parent, in_count = parent_of(page, edges)
        if not parent:
            skipped.append((page, "无入边，推不出父页"))
            continue
        family = pages[page].get("family", "")
        button, why = pick_back_node(page, family, all_nodes, pages)
        if not button:
            skipped.append((page, why))
            continue
        plan.append({
            "from": page,
            "button": button,
            "to": [parent],
            "ambiguous": in_count > 1,
            "source": MARK,
            "evidence": {"support": 0, "contradict": 0, "dist": {}, "last_ok": None, "episodes": []},
            "status": "declared",
            "mech": {"runs": 0, "fails": 0, "since": None, "drift": None},
            "_why": why,
            "_already": page in have_back,
        })
    return plan, skipped


def reachability(edges, target="page_main_white"):
    """反向 BFS：有多少页面能（沿边）走到 target。"""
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
    parser = argparse.ArgumentParser(description="给页面图补返回边（默认只出报告）")
    parser.add_argument("--write", action="store_true", help="写回 edges.json（先备份）")
    parser.add_argument("--include-existing", action="store_true", help="也列出已有返回边的页面")
    args = parser.parse_args()

    edges_path = GRAPH / "edges.json"
    pages_path = GRAPH / "pages.json"
    edges_doc = json.loads(edges_path.read_text(encoding="utf-8"))
    pages_doc = json.loads(pages_path.read_text(encoding="utf-8"))

    before = reachability(edges_doc["edges"])
    plan, skipped = build(edges_doc, pages_doc)
    print("页面 %d 个；补边计划 %d 条；跳过 %d 个"
          % (len(pages_doc["pages"]), len(plan), len(skipped)))
    print("补前：能反向到达 page_main_white 的页面数 = %d/%d"
          % (len(before), len(pages_doc["pages"])))

    for item in plan:
        flag = "（已有返回边）" if item["_already"] else ""
        print("  %-28s --%-42s--> %-24s | %s%s"
              % (item["from"], item["button"], item["to"][0], item["_why"], flag))
    for page, why in skipped:
        print("  SKIP %-28s %s" % (page, why))

    if not args.write:
        print("\n（未写盘；加 --write 生效）")
        return 0

    shutil.copy2(edges_path, edges_path.with_suffix(".json.bak"))
    edges = edges_doc["edges"]
    added = 0
    for item in plan:
        if item["_already"]:
            continue
        clean = {k: v for k, v in item.items() if not k.startswith("_")}
        edges.append(clean)
        added += 1
    edges_path.write_text(json.dumps(edges_doc, ensure_ascii=False, indent=2) + "\n",
                          encoding="utf-8")

    after = reachability(edges_doc["edges"])
    print("\n已写入 %d 条（备份 %s）" % (added, edges_path.with_suffix(".json.bak").name))
    print("补后：能反向到达 page_main_white 的页面数 = %d/%d"
          % (len(after), len(pages_doc["pages"])))
    missing = sorted(set(pages_doc["pages"]) - after)
    if missing:
        print("仍不可达：%s" % ", ".join(missing))
    return 0 if not missing else 1


if __name__ == "__main__":
    raise SystemExit(main())
