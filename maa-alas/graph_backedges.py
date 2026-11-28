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
    """family -> {node_name: file}; 同时返回 node -> 定义（用来判"能不能点"）。"""
    modules = {}
    node_owner = {}
    node_defs = {}
    for path in sorted(PIPELINE.glob("*.json")):
        data = json.loads(path.read_text(encoding="utf-8"))
        family = path.stem.replace("alas_", "")
        modules.setdefault(family, {})
        for name, body in data.items():
            modules[family][name] = path.name
            node_owner.setdefault(name, family)
            node_defs.setdefault(name, body)
    return modules, node_owner, node_defs


def clickable(node_defs, name):
    """节点必须真的存在、有 roi、有 target，click_node 才点得到。"""
    body = node_defs.get(name)
    if not isinstance(body, dict) or not body:
        return False
    return bool(body.get("roi")) and bool(body.get("target"))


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
    # 注意：ALAS_EXERCISE_BACK_TO_LIST 在当前 pipeline 里**不存在**（曾经误加过，
    # 真机报 "node has no clickable box"）。凡是白名单里的节点，写盘前都会用
    # node_defs 校验"存在 + 有 roi + 有 target"，不满足就退回通用返回箭头。
    "page_island_transport": "ALAS_ISLAND_ISLAND_TRANSPORT_LIST_BACK",
    "page_game_room": "ALAS_MINIGAME_BACK",
    "page_raid": "ALAS_RAID_RPG_BACK",
    "page_shop": "ALAS_UI_SHOP_BACK_ARROW",
    "page_island_shop": "ALAS_UI_SHOP_BACK_ARROW",
}


def page_skin(page, pages, node_defs):
    """判断该页面属于白色 UI 还是黑色 UI —— 决定用哪根返回箭头。

    依据（都是数据，不猜）：
      1. pages.json 的 check_element 指向的 pipeline 节点，其 template 路径含 ui_white；
      2. 页名自带 white；
      3. 都没有 -> 黑 UI。
    """
    if "white" in page:
        return "white"
    check = pages.get(page, {}).get("check_element") or ""
    body = node_defs.get(check)
    if isinstance(body, dict):
        for tpl in body.get("template") or []:
            if "ui_white" in str(tpl):
                return "white"
    return "dark"


def pick_back_node(page, family, all_nodes, pages, node_defs):
    """挑返回按钮：白名单里的专属节点 > ALAS 通用返回箭头。

    pages.json 的 `family` 与 pipeline 文件名不是一套命名（family=academy 的页面
    节点在 campaign 模块里），所以不要按 family 查文件。
    """
    specific = SPECIFIC_BACK.get(page)
    if specific and clickable(node_defs, specific):
        return specific, "白名单专属返回节点"
    # 白 UI 页面用白色返回箭头，黑 UI 用黑色 —— 选错的话模板匹配不上，
    # goto_page 会报 "node has no clickable box" 或点了没反应。
    skin = page_skin(page, pages, node_defs)
    order = (("ALAS_UI_WHITE_BACK_ARROW_WHITE", "ALAS_UI_BACK_ARROW") if skin == "white"
             else ("ALAS_UI_BACK_ARROW", "ALAS_UI_WHITE_BACK_ARROW_WHITE"))
    for generic in order:
        if clickable(node_defs, generic):
            return generic, "通用返回箭头（%s UI）" % skin
    return None, "没有可点击的返回节点"


def build(edges_doc, pages_doc):
    modules, node_owner, node_defs = load_module_nodes()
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
        button, why = pick_back_node(page, family, all_nodes, pages, node_defs)
        if not button:
            skipped.append((page, why))
            continue
        # compile.py 用 NAV_STEP_<from>_to_<to> 做节点名：同一 (from,to) 只能有一条边，
        # 已经有了就不要再补（否则 "节点名冲突"）。
        if any(e["from"] == page and parent in e.get("to", []) for e in edges):
            skipped.append((page, "已有到父页 %s 的边，无需补" % parent))
            continue
        plan.append({
            "from": page,
            "button": button,
            "to": [parent],
            # compile.py 要求 ambiguous ⇒ to 有多项；我们的返回边 target 只有一个父页，
            # 父页不唯一也不代表"这个按钮去向不明"，所以恒为 False。
            "ambiguous": False,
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
    # 先剔除上一轮自动/手工补的返回边，再重算 —— 否则 build 会把它们当"已有"跳过，
    # 过滤后又不补，净效果归零（上一版就踩了这个顺序）。
    edges_doc["edges"] = [
        e for e in edges_doc["edges"]
        if not (str(e.get("source", "")).startswith("auto:backedge")
                or str(e.get("source", "")).startswith("manual:2026-11-28"))
    ]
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
