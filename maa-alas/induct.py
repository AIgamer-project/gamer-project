#!/usr/bin/env python3
"""L0 episode -> L1 页面图：只做确定性统计，不猜规则。"""

import argparse
import collections
import json
import sys
from pathlib import Path

import paths

ROOT = Path(__file__).resolve().parent
DEFAULT_EPISODES = paths.default_episode_roots()
DEFAULT_GRAPH = ROOT / "graph"
CLASSIFY_JSON = ROOT.parent / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_classify.json"

PROMOTE_CONFIRMED = 3
PROMOTE_MECHANIZED = 5
UNKNOWN_PRIORITY = 9999


def load_episodes(directory):
    """读 episodes 目录，返回 [(id, meta, steps)]，按目录名排序。"""
    episodes = []
    for path in sorted(p for p in directory.iterdir() if p.is_dir()):
        trace = path / "trace.jsonl"
        if not trace.exists():
            continue
        meta_path = path / "meta.json"
        meta = json.loads(meta_path.read_text(encoding="utf-8")) if meta_path.exists() else {}
        steps = []
        for lineno, raw in enumerate(trace.read_text(encoding="utf-8").splitlines(), 1):
            raw = raw.strip()
            if not raw:
                continue
            try:
                steps.append(json.loads(raw))
            except json.JSONDecodeError as exc:
                raise SystemExit("%s:%d 解析失败: %s" % (trace, lineno, exc))
        episodes.append((path.name, meta, steps))
    return episodes


def classify_order():
    """读分类器 next 链，作为页面全局探测顺序。"""
    if not CLASSIFY_JSON.exists():
        return {}
    data = json.loads(CLASSIFY_JSON.read_text(encoding="utf-8"))
    chain = (data.get("PAGE_CLASSIFY") or {}).get("next") or []
    order = {}
    for index, node in enumerate(chain):
        page = node[len("PAGE_"):] if node.startswith("PAGE_") else node
        order.setdefault(page, index * 10)
    return order


def family_of(page):
    parts = page.split("_")
    return parts[1] if len(parts) > 1 else "unknown"


def pick_server(episodes):
    names = {meta.get("server") for _, meta, _ in episodes if meta.get("server")}
    if len(names) > 1:
        raise SystemExit("episodes 混了多个服 %s，需按服分目录" % sorted(names))
    return names.pop() if names else "cn"


def build(episodes):
    pages = {}
    edges = {}
    skipped = collections.Counter()
    unresolved = []

    for ep_id, _, steps in episodes:
        for step in steps:
            action = step.get("action") or {}
            before = step.get("before") or {}
            after = step.get("after") or {}

            for side in (before, after):
                page = side.get("page")
                if not page:
                    continue
                entry = pages.setdefault(page, {"checks": [], "hits": 0, "first": step.get("t"), "last": step.get("t")})
                entry["hits"] += 1
                entry["last"] = step.get("t") or entry["last"]
                node = side.get("node")
                if node and node not in entry["checks"]:
                    entry["checks"].append(node)

            node = action.get("node")
            if action.get("op") != "click" or not node:
                skipped["非节点点击"] += 1
                continue
            if not before.get("page") or not after.get("page"):
                skipped["页面未识别"] += 1
                unresolved.append((ep_id, step.get("step"), node, before.get("page"), after.get("page"), step.get("ok")))
                continue

            key = (before["page"], node)
            edge = edges.setdefault(key, {"to": {}, "fails": set(), "centers": [], "runs": 0,
                                          "fails_steps": 0, "first": step.get("t"), "last_ok": None})
            edge["runs"] += 1
            box = action.get("box")
            if isinstance(box, list) and len(box) == 4 and box[2] > 0 and box[3] > 0:
                edge["centers"].append((box[0] + box[2] // 2, box[1] + box[3] // 2))
            if step.get("ok"):
                edge["to"].setdefault(after["page"], set()).add(ep_id)
                edge["last_ok"] = step.get("t") or edge["last_ok"]
            else:
                edge["fails_steps"] += 1
                # 点了页面没动是没点动，不是指错；只有落到别的页才算这条边的反证
                if after.get("page") != before.get("page"):
                    edge["fails"].add(ep_id)

    return pages, edges, skipped, unresolved


def render_pages(pages, order):
    items = {}
    for page, entry in pages.items():
        items[page] = {
            "check": entry["checks"],
            "family": family_of(page),
            "priority": order.get(page, UNKNOWN_PRIORITY - 1),
            "evidence": {"support": entry["hits"], "contradict": 0,
                         "first_seen": entry["first"], "last_ok": entry["last"]},
        }
    items["page_unknown"] = {"check": [], "family": "unknown", "priority": UNKNOWN_PRIORITY,
                             "evidence": {"support": 0, "contradict": 0, "first_seen": None, "last_ok": None}}
    return dict(sorted(items.items(), key=lambda kv: (kv[1]["priority"], kv[0])))


def render_edges(edges):
    out = []
    for (frm, button), edge in sorted(edges.items()):
        dist = {to: len(eps) for to, eps in sorted(edge["to"].items())}
        episodes = set().union(*edge["to"].values()) if edge["to"] else set()
        support = len(episodes)
        contradict = len(edge["fails"] - episodes)
        status = "observed"
        if contradict == 0 and support >= PROMOTE_MECHANIZED:
            status = "mechanized"
        elif contradict == 0 and support >= PROMOTE_CONFIRMED:
            status = "confirmed"

        drift = None
        if edge["centers"]:
            xs = [c[0] for c in edge["centers"]]
            ys = [c[1] for c in edge["centers"]]
            mx, my = sum(xs) / len(xs), sum(ys) / len(ys)
            drift = {"dx": round(max(abs(v - mx) for v in xs), 1),
                     "dy": round(max(abs(v - my) for v in ys), 1), "n": len(xs)}

        out.append({
            "from": frm,
            "button": button,
            "to": sorted(dist),
            "ambiguous": len(dist) > 1,
            "evidence": {"support": support, "contradict": contradict, "dist": dist,
                         "last_ok": edge["last_ok"], "episodes": sorted(episodes)},
            "status": status,
            "mech": {"runs": edge["runs"], "fails": edge["fails_steps"],
                     "since": edge["first"], "drift": drift},
        })
    return out


def write_json(path, payload):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description="L0 episode -> L1 页面图")
    parser.add_argument("--episodes", action="append", default=None,
                        help="trace 目录，可多次传；默认读 paths.EPISODE_ROOTS 三处")
    parser.add_argument("--out", default=str(DEFAULT_GRAPH))
    parser.add_argument("--dry-run", action="store_true", help="只打印统计，不写文件")
    args = parser.parse_args()

    roots = [Path(p) for p in args.episodes] if args.episodes else DEFAULT_EPISODES
    episodes = []
    seen = set()
    for root in roots:
        if not root.is_dir():
            continue
        for entry in load_episodes(root):
            if entry[0] not in seen:
                seen.add(entry[0])
                episodes.append(entry)
    if not episodes:
        raise SystemExit("episodes 目录为空: %s" % ", ".join(str(p) for p in roots))

    server = pick_server(episodes)
    pages, edges, skipped, unresolved = build(episodes)
    pages_json = {"schema": 1, "server": server, "pages": render_pages(pages, classify_order())}
    edges_json = {"schema": 1, "server": server, "edges": render_edges(edges)}

    total_steps = sum(len(steps) for _, _, steps in episodes)
    ok_steps = sum(1 for _, _, steps in episodes for s in steps if s.get("ok"))
    print("episodes %d / steps %d / ok %d" % (len(episodes), total_steps, ok_steps))
    print("pages %d / edges %d / ambiguous %d"
          % (len(pages_json["pages"]) - 1, len(edges_json["edges"]),
             sum(1 for e in edges_json["edges"] if e["ambiguous"])))
    if skipped:
        print("跳过: " + ", ".join("%s=%d" % kv for kv in sorted(skipped.items())))
    for ep_id, index, node, before, after, ok in unresolved:
        print("  未识别 %s#%s %s %s->%s ok=%s" % (ep_id, index, node, before, after, ok))
    for edge in edges_json["edges"]:
        drift = edge["mech"]["drift"]
        spread = "" if not drift else " spread=%.1f/%.1f(n=%d)" % (drift["dx"], drift["dy"], drift["n"])
        print("  %-22s --%-42s--> %-38s %s support=%d contradict=%d%s"
              % (edge["from"], edge["button"], ",".join(edge["to"]), edge["status"],
                 edge["evidence"]["support"], edge["evidence"]["contradict"], spread))

    if edges_json["edges"] and all(e["evidence"]["support"] == len(episodes) for e in edges_json["edges"]):
        print("提示: 所有边都由同一批 episode 支撑（路径无分化），这是重复而非多样化证据")

    if args.dry_run:
        return
    out_dir = Path(args.out)
    write_json(out_dir / "pages.json", pages_json)
    write_json(out_dir / "edges.json", edges_json)
    print("written: %s" % out_dir)
    return 0


if __name__ == "__main__":
    sys.exit(main())
