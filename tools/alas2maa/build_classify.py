#!/usr/bin/env python3
"""Build PAGE_CLASSIFY from the L1 page list.

Every page's check element already exists in the bundle as a converted ALAS
template, so the classifier is pure data assembly: no new images, no sampling.
trace-only 页（check_element 以 PAGE_ 开头）的模板/roi/threshold 记在
maa-alas/local/nodes.json，不再复用上一版分类器 —— convert.py --clean 之后
只靠 pages.json + bundle + local/ 就能重建出完整分类器。
Order comes from pages.json `priority` (classification chain order first, then
declaration order), because a more specific marker must be probed before a
generic one.

Usage:
    python build_classify.py
    python build_classify.py --pages ../../maa-alas/graph/pages.json --out out
"""

import argparse
import json
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
PROJECT = ROOT.parent.parent
DEFAULT_PAGES = PROJECT / "maa-alas" / "graph" / "pages.json"
DEFAULT_LOCAL = PROJECT / "maa-alas" / "local" / "nodes.json"
DEFAULT_OUT = ROOT / "out"

CLASSIFY_ENTRY = "PAGE_CLASSIFY"
UNKNOWN_NODE = "PAGE_UNKNOWN"
CLASSIFY_NAME = "alas_nav_classify.json"
# ALAS 的 appear / ui_get_current_page 默认 offset=(30,30)。转换时丢了 offset，
# 精确 roi 会把“只偏 3~5 px”的正常页面判成 None，这里把余量补回去。
ROI_MARGIN = 30

# 个别模板与当前客户端有固定的渲染差（字体/缩放），复测分数稳定在阈值下方。
# 只对确认唯一的标题类 check 放宽，不放宽动作按钮。
THRESHOLD_OVERRIDES = {
    "page_mail": 0.70,  # MAIL_CHECK 实测 0.747；标题“邮箱”只在邮件页出现
    # 商店主界面与补给商店/优惠礼包共用检查，标题分数会在 0.847~0.878 间波动；
    # page_shop 是代表页，放宽到 0.80 才不会偶发落到别名页。
    "page_shop": 0.80,
}

# 学到的页面 check。ALAS 的 check 模板过期/不匹配当前 UI 时，用 local/ 里
# 从真机截图裁的标题模板替换，页面名不变。
CHECK_OVERRIDES = {
    "page_private_quarters": {
        "template": "local/private_quarters.png",
        "roi": [80, 0, 280, 70],
        "threshold": 0.80,
    },
    "page_battle_pass": {
        # 原 check 是底部“奖励”图标，页面变暗/过渡时分数归零；
        # 顶部“世界巡游”标题不随期号变化，更稳。
        "template": "local/battle_pass.png",
        "roi": [90, 0, 180, 70],
        "threshold": 0.80,
    },
}


def load_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def load_nodes(root):
    nodes = {}
    for path in sorted((root / "pipeline").glob("*.json")):
        if path.name.startswith("alas_nav"):
            continue
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            print("  skip %s: %s" % (path.name, exc), file=sys.stderr)
            continue
        if isinstance(data, dict):
            nodes.update(data)
    return nodes


def load_local(path):
    """local/nodes.json 覆盖层：trace 页的 PAGE_* check 从这里显式解析。"""
    if not path.is_file():
        return {}
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except json.JSONDecodeError as exc:
        print("  local 覆盖层解析失败 %s: %s" % (path, exc), file=sys.stderr)
        return {}
    return data if isinstance(data, dict) else {}


def collect(pages, nodes, local_nodes):
    """pages.json -> [(priority, page, source_node)]，按探测顺序排好。

    不依赖任何已有分类器：静态页的 check_element 是 bundle 节点名，trace 页的
    check_element 是 PAGE_* 分类节点名，后者由 local/nodes.json 提供模板/roi。
    """
    specs = []
    missing = []
    for page, info in pages.items():
        element = info.get("check_element")
        if not element:
            if page == UNKNOWN_NODE.lower():
                continue
            missing.append((page, "无 check 元素"))
            continue
        trace_page = element.startswith("PAGE_")
        source = local_nodes.get(element) if trace_page else nodes.get(element)
        if not source or not source.get("template"):
            missing.append((page, element))
            continue
        specs.append((info.get("priority", 9999), page, source, trace_page))
    specs.sort(key=lambda item: (item[0], item[1]))
    return specs, missing


def build(specs):
    pipeline = {}
    order = []
    for _, page, source, reused in specs:
        candidate = {
            "recognition": "TemplateMatch",
            "template": source.get("template", []),
            "threshold": THRESHOLD_OVERRIDES.get(page, source.get("threshold", 0.85)),
            "action": "DoNothing",
            "next": [],
            # 分类是纯查询：不要 Maa 默认的 200+200 ms 前后延迟。
            # 稳定性由调用方的 settle_ms / 轮询负责。
            "pre_delay": 0,
            "post_delay": 0,
            "pre_wait_freezes": 0,
            "post_wait_freezes": 0,
        }
        if "roi" in source:
            if reused:
                # local/nodes.json 里记的是该页最终 roi（已含 30 px 余量），不再外扩
                candidate["roi"] = source["roi"]
            else:
                rx, ry, rw, rh = source["roi"]
                candidate["roi"] = [
                    max(0, rx - ROI_MARGIN),
                    max(0, ry - ROI_MARGIN),
                    rw + ROI_MARGIN * 2,
                    rh + ROI_MARGIN * 2,
                ]
        override = CHECK_OVERRIDES.get(page)
        if override:
            if override.get("template"):
                candidate["template"] = [override["template"]]
            if override.get("roi"):
                candidate["roi"] = list(override["roi"])
            if override.get("threshold"):
                candidate["threshold"] = override["threshold"]
        pipeline["PAGE_" + page] = candidate
        order.append("PAGE_" + page)

    order.append(UNKNOWN_NODE)
    quiet = {
        "pre_delay": 0,
        "post_delay": 0,
        "pre_wait_freezes": 0,
        "post_wait_freezes": 0,
    }
    entry = {"recognition": "DirectHit", "next": order}
    entry.update(quiet)
    result = {CLASSIFY_ENTRY: entry}
    result.update(pipeline)
    unknown = {"recognition": "DirectHit", "action": "DoNothing", "next": []}
    unknown.update(quiet)
    result[UNKNOWN_NODE] = unknown
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--pages", default=str(DEFAULT_PAGES), help="L1 pages.json")
    parser.add_argument("--out", default=str(DEFAULT_OUT), help="resource bundle root")
    parser.add_argument("--local", default=str(DEFAULT_LOCAL),
                        help="local/nodes.json，trace 页的 check 来源")
    parser.add_argument("--name", default=CLASSIFY_NAME)
    args = parser.parse_args()

    root = Path(args.out)
    if not (root / "pipeline").is_dir():
        print("no pipeline dir under %s" % root, file=sys.stderr)
        return 1

    pages_path = Path(args.pages)
    if not pages_path.is_file():
        print("找不到 %s，先跑 maa-alas/import_pages.py" % pages_path, file=sys.stderr)
        return 1
    pages = load_json(pages_path).get("pages") or {}

    target = root / "pipeline" / args.name
    nodes = load_nodes(root)
    local_nodes = load_local(Path(args.local))
    specs, missing = collect(pages, nodes, local_nodes)

    # 缺页时绝不覆盖磁盘上可用的分类器：先 collect 成功，再写临时文件原子替换。
    if missing:
        for page, element in missing:
            print("  MISSING %-26s %s" % (page, element), file=sys.stderr)
        print("缺页，未写入 %s" % target, file=sys.stderr)
        return 1

    pipeline = build(specs)
    text = json.dumps(pipeline, ensure_ascii=False, indent=4)
    tmp = target.with_name(target.name + ".tmp")
    tmp.write_text(text, encoding="utf-8")
    os.replace(tmp, target)

    print("bundle nodes    : %d" % len(nodes))
    print("local overrides : %d" % len(local_nodes))
    print("pages classified: %d" % (len(pipeline) - 2))
    print("written         : %s" % target)
    return 0


if __name__ == "__main__":
    sys.exit(main())
