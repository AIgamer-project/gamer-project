#!/usr/bin/env python3
"""ALAS page.py -> L1 图：静态解析页面定义与跳转声明，不执行 Python。"""

import argparse
import ast
import collections
import json
import sys
from pathlib import Path

import induct
import paths

ROOT = Path(__file__).resolve().parent
DEFAULT_PAGE_PY = ROOT.parent / "alas" / "module" / "ui" / "page.py"
DEFAULT_PIPELINE = ROOT.parent / "tools" / "alas2maa" / "out" / "pipeline"
DEFAULT_GRAPH = ROOT / "graph"
DEFAULT_EPISODES = paths.default_episode_roots()
SELF_OUTPUT = "alas_nav_edges.json"

UI_PREFIX = "ALAS_UI_"
UI_WHITE_PREFIX = "ALAS_UI_WHITE_"
DECLARED = "declared"
UNRESOLVED = "unresolved"

# 真机验证过的探测顺序。除此之外一律按 page.py 的声明顺序排：
# ALAS 自己就是按声明顺序 `Page.iter_pages()` 判页的，容器页声明在子页之前
# （page_shop 在 page_munitions / page_supply_pack 之前），抄它才不会把商店
# 主界面判成补给商店。旧实现从分类器 next 链继承顺序，而那条链本身是由
# pages.json 生成的，形成环：第一次的字母序被永久固化，越改越偏。
BOOTSTRAP_ORDER = [
    "page_main_white",
    "page_main",
    "page_fleet",
    "page_campaign_menu",
    "page_campaign",
    "page_exercise",
    "page_exercise_prepare",
]

# 共用同一个 check 的页：商店主界面、补给商店、优惠礼包在游戏里都保留
# “商店 SHOP”标题和左侧菜单，三个 check 会同时命中。ALAS 按声明顺序取
# 第一个，所以 page_shop 是唯一可判定的页；另外两个记为它的别名。
# 不这么做，`goto page_munitions` 会落到 page_shop 并被当成“指错”记负证据，
# 把一条本来正常的静态边永久禁掉。
PAGE_ALIASES = {
    "page_munitions": "page_shop",
    "page_supply_pack": "page_shop",
    # 当前客户端只有白 UI，旧 UI 的 page_main 已不存在；GOTO_MAIN 一律落
    # page_main_white。不设别名时，每次从子页回主界面都会被记成“指错”。
    "page_main": "page_main_white",
}

# 声明顺序解决不了的“通用 check 挡住具体 check”，在这里显式前移。
# page_dock 的 DOCK_CHECK 模板是“船坞”，而 page_shipyard 的标题是“开发船坞”，
# 会先命中通用项；SHIPYARD_CHECK（“初始属性”）更具体，必须先探测。
PRIORITY_OVERRIDES = {
    "page_shipyard": 338,  # 紧挨 page_dock（339）之前
}


class Nodes:
    """bundle 节点名索引，负责 变量名 -> MAA 节点名 的反查。"""

    def __init__(self, names):
        self.names = names
        self.missing = set()
        self.multi = {}

    def resolve(self, var, hint=None, page=None):
        if not var:
            return None
        # 显式 import 声明了来源模块时，先试该模块前缀，避免同名撞车
        if hint and (hint + var) in self.names:
            return hint + var
        # 白 UI 页面上的按钮优先取白 UI 模块的节点：main_white 的基建按钮在底部，
        # 旧 UI 的同一个变量 roi 在右侧，直接套旧模板会匹配不到
        if page and page.endswith("_white"):
            for candidate in (UI_WHITE_PREFIX + var + "_WHITE", UI_WHITE_PREFIX + var):
                if candidate in self.names:
                    return candidate
        # 当前客户端统一是白 UI，共享页（商店/委托/学院…）的“回主界面”也要用
        # ALAS_UI_WHITE_GOTO_MAIN_WHITE；旧的 ALAS_UI_GOTO_MAIN 在右上角位置不同，永远匹配不到
        if var == "GOTO_MAIN":
            candidate = UI_WHITE_PREFIX + "GOTO_MAIN_WHITE"
            if candidate in self.names:
                return candidate
        for prefix in (UI_PREFIX, UI_WHITE_PREFIX):
            candidate = prefix + var
            if candidate in self.names:
                return candidate
        hits = sorted(name for name in self.names if name.endswith("_" + var))
        if len(hits) == 1:
            return hits[0]
        if not hits:
            self.missing.add(var)
            return None
        self.multi[var] = hits
        return hits[0]


def load_nodes(pipeline_dir):
    names = set()
    for path in sorted(pipeline_dir.glob("*.json")):
        if path.name == SELF_OUTPUT:
            continue
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            continue
        if isinstance(data, dict):
            names.update(data)
    return names


def parse_explicit_imports(tree):
    """显式 import 的名字 -> 该模块在 bundle 里的前缀，用于同名按钮消歧。"""
    explicit = {}
    for node in tree.body:
        if not isinstance(node, ast.ImportFrom) or not node.module:
            continue
        parts = node.module.split(".")
        if len(parts) < 2:
            continue
        prefix = "ALAS_" + parts[1].upper() + "_"
        for alias in node.names:
            if alias.name != "*":
                explicit[alias.name] = prefix
    return explicit


def parse_page_py(path):
    """返回 (pages, links, explicit)。pages: 名字 -> {check, line}；links: (from, button, dest, line)。"""
    tree = ast.parse(path.read_text(encoding="utf-8"), filename=str(path))
    pages = {}
    links = []

    for node in tree.body:
        if isinstance(node, ast.Assign) and isinstance(node.value, ast.Call):
            call = node.value
            func = call.func
            if not (isinstance(func, ast.Name) and func.id == "Page" and len(call.args) >= 1):
                continue
            if len(node.targets) != 1 or not isinstance(node.targets[0], ast.Name):
                continue
            arg = call.args[0]
            check = arg.id if isinstance(arg, ast.Name) else None
            pages[node.targets[0].id] = {"check": check, "line": node.lineno}
            continue

        if isinstance(node, ast.Expr) and isinstance(node.value, ast.Call):
            call = node.value
            func = call.func
            if not (isinstance(func, ast.Attribute) and func.attr == "link"):
                continue
            if not isinstance(func.value, ast.Name):
                continue
            kwargs = {}
            for item in call.keywords:
                if isinstance(item.value, ast.Name):
                    kwargs[item.arg] = item.value.id
            if "button" in kwargs and "destination" in kwargs:
                links.append((func.value.id, kwargs["button"], kwargs["destination"], node.lineno))
    return pages, links, parse_explicit_imports(tree)


def family_of(page):
    parts = page.split("_")
    return parts[1] if len(parts) > 1 else "misc"


def edge_key(frm, button, to):
    return (frm, button, tuple(sorted(to)))


def load_trace_graph(episode_dirs):
    """复用 induct 的归纳，得到 trace 能看到的边与页。

    page.py 只声明页面跳转，页内交互（如 演习页 -> 准备页）不在里面，
    这类边只能靠 trace 补。采集端启动时工作目录不同，episode 会散落在多个目录。
    """
    episodes = []
    seen = set()
    for directory in episode_dirs or []:
        if not directory.is_dir():
            continue
        for episode in induct.load_episodes(directory):
            if episode[0] not in seen:
                seen.add(episode[0])
                episodes.append(episode)
    if not episodes:
        return [], {}
    pages, edges, _, _ = induct.build(episodes)
    return induct.render_edges(edges), pages


def priority_of(name, line=None):
    """优先级：真机验证过的 7 页固定在前，其余按 page.py 声明顺序。"""
    if name == "page_unknown":
        return 9999
    if name in PRIORITY_OVERRIDES:
        return PRIORITY_OVERRIDES[name]
    if name in BOOTSTRAP_ORDER:
        return BOOTSTRAP_ORDER.index(name)
    if line is not None:
        return 100 + line
    return 3000


def build(page_py, pipeline_dir, graph_dir, episodes_dir=None):
    pages_raw, links_raw, explicit = parse_page_py(page_py)
    nodes = Nodes(load_nodes(pipeline_dir))

    pages = {}
    for name, info in sorted(pages_raw.items()):
        element = nodes.resolve(info["check"], explicit.get(info["check"]))
        pages[name] = {
            "check": [] if name == "page_unknown" else ["PAGE_" + name],
            "check_element": element,
            "family": family_of(name),
            "priority": priority_of(name, info["line"]),
            "source": "page.py:%d" % info["line"],
            "evidence": {"support": 0, "contradict": 0, "first_seen": None, "last_ok": None},
        }
        if name in PAGE_ALIASES:
            pages[name]["alias_of"] = PAGE_ALIASES[name]

    grouped = {}
    unresolved = []
    for frm, button, dest, line in links_raw:
        if frm not in pages_raw or dest not in pages_raw:
            unresolved.append((frm, button, dest, line, "端点未定义"))
            continue
        node = nodes.resolve(button, explicit.get(button), frm)
        if not node:
            unresolved.append((frm, button, dest, line, "按钮无对应节点"))
            continue
        grouped.setdefault((frm, node), {"to": set(), "lines": []})
        grouped[(frm, node)]["to"].add(dest)
        grouped[(frm, node)]["lines"].append(line)

    edges = []
    for (frm, node), info in sorted(grouped.items()):
        to = sorted(info["to"])
        edges.append({
            "from": frm,
            "button": node,
            "to": to,
            "ambiguous": len(to) > 1,
            "source": "page.py:%d" % info["lines"][0],
            "evidence": {"support": 0, "contradict": 0, "dist": {}, "last_ok": None, "episodes": []},
            "status": DECLARED,
            "mech": {"runs": 0, "fails": 0, "since": None, "drift": None},
        })

    trace_edges, trace_pages = load_trace_graph(episodes_dir)
    by_key = {(edge["from"], edge["button"], tuple(edge["to"])): edge for edge in edges}
    adopted = 0
    for trace_edge in trace_edges:
        # 只有失败点击的边 to 为空；它没有落点，不能补进 L1，否则会多出一条死边。
        if not trace_edge.get("to"):
            continue
        key = edge_key(trace_edge["from"], trace_edge["button"], trace_edge["to"])
        target = by_key.get(key)
        if target is not None:
            target["evidence"] = trace_edge["evidence"]
            target["mech"] = trace_edge["mech"]
            # trace 的 observed/confirmed 不在 goto 的可执行集合里，
            # 直接用它会让「有真机支持」的声明边反而走不通；证据照记，状态不降。
            if trace_edge["status"] == "mechanized":
                target["status"] = "mechanized"
            continue
        trace_edge["source"] = "trace"
        edges.append(trace_edge)
        by_key[key] = trace_edge
        adopted += 1

    for page, entry in trace_pages.items():
        if page in pages:
            continue
        pages[page] = {
            "check": ["PAGE_" + page],
            "check_element": entry["checks"][0] if entry["checks"] else None,
            "family": family_of(page),
            "priority": priority_of(page),
            "source": "trace",
            "evidence": {"support": entry["hits"], "contradict": 0,
                         "first_seen": entry["first"], "last_ok": entry["last"]},
        }

    edges.sort(key=lambda edge: (edge["from"], edge["button"]))
    return pages, edges, nodes, unresolved, adopted


def apply_negatives(edges, graph_dir):
    """把 goto 记下的落点错误并入 L1 证据；有负证据的边不再机械执行。"""
    path = graph_dir / "negatives.jsonl"
    if not path.is_file():
        return 0
    counts = collections.Counter()
    for raw in path.read_text(encoding="utf-8").splitlines():
        raw = raw.strip()
        if not raw:
            continue
        try:
            row = json.loads(raw)
        except json.JSONDecodeError:
            continue
        if row.get("from") and row.get("button"):
            counts[(row["from"], row["button"])] += 1
    if not counts:
        return 0

    hit = 0
    for edge in edges:
        count = counts.get((edge["from"], edge["button"]))
        if not count:
            continue
        edge["evidence"]["contradict"] += count
        edge["evidence"]["negatives"] = count
        edge["mech"]["fails"] += count
        # 单次落点异常可能是弹窗/过场；与降级阈值一致，2 次才判定该边指错
        if count >= 2:
            edge["status"] = "suspect"
            hit += 1
    return hit


def main():
    parser = argparse.ArgumentParser(description="ALAS page.py -> L1 图")
    parser.add_argument("--page-py", default=str(DEFAULT_PAGE_PY))
    parser.add_argument("--pipeline", default=str(DEFAULT_PIPELINE))
    parser.add_argument("--graph", default=str(DEFAULT_GRAPH))
    parser.add_argument("--episodes", action="append", default=None,
                        help="trace 目录，可多次传；默认读 paths.EPISODE_ROOTS（仓库根/maa-alas/maa-mcp 的 episodes）")
    parser.add_argument("--no-trace", action="store_true", help="只转 page.py，不读 trace")
    parser.add_argument("--check", action="store_true", help="只诊断不写文件")
    args = parser.parse_args()

    page_py = Path(args.page_py)
    pipeline_dir = Path(args.pipeline)
    graph_dir = Path(args.graph)
    if args.no_trace:
        episode_dirs = []
    elif args.episodes:
        episode_dirs = [Path(p) for p in args.episodes]
    else:
        episode_dirs = list(DEFAULT_EPISODES)
    if not page_py.is_file():
        raise SystemExit("找不到 %s" % page_py)
    if not pipeline_dir.is_dir():
        raise SystemExit("找不到 %s" % pipeline_dir)

    pages, edges, nodes, unresolved, adopted = build(page_py, pipeline_dir, graph_dir, episode_dirs)
    negative_hits = apply_negatives(edges, graph_dir)

    ambiguous = [e for e in edges if e["ambiguous"]]
    upgraded = [e for e in edges if e["status"] != DECLARED]
    declared = sum(1 for e in edges if e["source"].startswith("page.py"))

    print("episode 目录 %d 个 / pages %d / edges %d (page.py %d + trace 补充 %d) / 歧义 %d / 有真机证据 %d / 负证据降级 %d"
          % (len(episode_dirs), len(pages), len(edges), declared, adopted,
             len(ambiguous), len(upgraded), negative_hits))
    if nodes.missing:
        print("  按钮变量无对应节点 %d: %s" % (len(nodes.missing), ", ".join(sorted(nodes.missing))))
    if nodes.multi:
        for var, hits in sorted(nodes.multi.items()):
            print("  按钮名有 %d 个候选，取 %s (候选 %s)" % (len(hits), hits[0], ", ".join(hits)))
    if unresolved:
        print("  未生成 %d 条:" % len(unresolved))
        for frm, button, dest, line, why in unresolved[:20]:
            print("    page.py:%d %s --%s--> %s (%s)" % (line, frm, button, dest, why))
    for edge in ambiguous:
        print("  歧义 %-24s %-46s -> %s" % (edge["from"], edge["button"], ",".join(edge["to"])))

    if args.check:
        print("check only, not written")
        return 0

    graph_dir.mkdir(parents=True, exist_ok=True)
    pages_payload = {"schema": 1, "server": "cn", "pages": pages}
    edges_payload = {"schema": 1, "server": "cn", "edges": edges}
    (graph_dir / "pages.json").write_text(
        json.dumps(pages_payload, ensure_ascii=False, indent=4) + "\n", encoding="utf-8")
    (graph_dir / "edges.json").write_text(
        json.dumps(edges_payload, ensure_ascii=False, indent=4) + "\n", encoding="utf-8")
    print("written: %s" % graph_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
