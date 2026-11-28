#!/usr/bin/env python3
"""覆盖率 / 缺口报告（只读，不连设备）。

用法：
  python maa-alas/coverage.py                       # 人类可读
  python maa-alas/coverage.py --json                # 机器可读
  python maa-alas/coverage.py --markdown docs/coverage.md
  python maa-alas/coverage.py --check               # 有阻断缺口时退出码 1

检查口径：
  - 从 page_main_white 按单义边 BFS，区分可达/不可达；
  - 可达但没有任何 proposal 以 entry/expect 引用 -> missing_task，阻断；
  - 图中无路径（锁定/无入口）-> unreachable，不阻断；
  - 已编译任务 support < 3 -> 阻断。
"""
import argparse
import json
import re
import sys
from collections import deque
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parent
ROOT = MAA_ALAS.parent
PROMOTE_SUPPORT = 3
EPISODE_STAMP = re.compile(r"(\d{8}_\d{6})")
PAGE_PREFIX = "PAGE_"
PAGE_NAME_PREFIX = "PAGE_page_"
FORBIDDEN_TOKENS = ("purchase", "buy", "mail")
VALID_OUTCOMES = ("reached", "claimed", "empty")


def load_json(path, default=None):
    path = Path(path)
    if not path.exists():
        if default is not None:
            return default
        raise FileNotFoundError(str(path))
    return json.loads(path.read_text(encoding="utf-8"))


def load_proposals(proposals_dir):
    proposals = {}
    for path in sorted(Path(proposals_dir).glob("*.json")):
        try:
            proposals[path.stem] = load_json(path)
        except json.JSONDecodeError:
            continue
    return proposals


def load_labels(labels_path):
    """返回 {page: 条数}；文件缺失时为空。"""
    counts = {}
    path = Path(labels_path)
    if not path.exists():
        return counts
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        try:
            page = json.loads(line).get("page")
        except json.JSONDecodeError:
            continue
        if page:
            counts[page] = counts.get(page, 0) + 1
    return counts


def is_page(value):
    return isinstance(value, str) and value.startswith("page_")


def add_page(target, value):
    if is_page(value):
        target.add(value)


def task_pages(proposal):
    """收集 proposal 以 entry/expect 形式引用到的页面。"""
    pages = set()
    add_page(pages, proposal.get("entry"))
    for section in ("steps", "exit"):
        for step in proposal.get(section) or []:
            if not isinstance(step, dict):
                continue
            add_page(pages, step.get("expect"))
            add_page(pages, step.get("expect_page"))
            for name in step.get("expect_any") or []:
                add_page(pages, name)
    return pages


def proposal_texts(task_id, proposal):
    """扫描禁词用的结构字段（不改 proposal）。"""
    texts = [task_id, proposal.get("entry") or ""]
    for section in ("steps", "exit"):
        for step in proposal.get(section) or []:
            if not isinstance(step, dict):
                continue
            for key in ("node", "expect", "expect_node"):
                value = step.get(key)
                if isinstance(value, str):
                    texts.append(value)
            for value in step.get("expect_any") or []:
                if isinstance(value, str):
                    texts.append(value)
    for value in proposal.get("empty_check") or []:
        if isinstance(value, str):
            texts.append(value)
    return texts


def forbidden_hit(task_id, proposal):
    for text in proposal_texts(task_id, proposal):
        lowered = text.lower()
        if any(token in lowered for token in FORBIDDEN_TOKENS):
            return text
    return None


def episode_stamps(evidence):
    stamps = []
    for episode in evidence.get("episodes") or []:
        match = EPISODE_STAMP.search(str(episode))
        if match:
            stamps.append(match.group(1))
    return stamps


def reachable_pages(edges, start="page_main_white"):
    """从主入口按单义边做 BFS；歧义边/多落点边不算可机械到达。"""
    adjacency = {}
    for edge in edges:
        if not isinstance(edge, dict):
            continue
        to = edge.get("to") or []
        source = edge.get("from")
        # 只信任单义边：明确非歧义且只有一个落点。
        if edge.get("ambiguous") is False and len(to) == 1 and is_page(source) and is_page(to[0]):
            adjacency.setdefault(source, set()).add(to[0])
    seen = {start}
    queue = deque([start])
    while queue:
        page = queue.popleft()
        for nxt in adjacency.get(page, ()):
            if nxt not in seen:
                seen.add(nxt)
                queue.append(nxt)
    return seen


def gate_reasons(task_id, proposal, compiled):
    """未编译原因：闸门 + 禁词 + success_outcome。"""
    ev = proposal.get("evidence") or {}
    support = ev.get("support", 0)
    contradict = ev.get("contradict", 0)
    reasons = []
    if contradict > 0:
        reasons.append("contradict=%s > 0" % contradict)
    if support < PROMOTE_SUPPORT:
        reasons.append("support=%s < %s" % (support, PROMOTE_SUPPORT))
    outcome = proposal.get("success_outcome")
    if outcome not in VALID_OUTCOMES:
        reasons.append("success_outcome 缺失或非法: %r" % (outcome,))
    hit = forbidden_hit(task_id, proposal)
    if hit:
        reasons.append("禁词/邮件阻塞: %s" % hit)
    if not compiled and not reasons:
        reasons.append("未出现在 alas_nav_tasks.json")
    return reasons


def collect(root=None):
    root = Path(root) if root else ROOT
    maa_alas = root / "maa-alas"
    pipeline = root / "tools" / "alas2maa" / "out" / "pipeline"

    classify = load_json(pipeline / "alas_nav_classify.json")
    pages_doc = load_json(maa_alas / "graph" / "pages.json").get("pages") or {}
    edges = load_json(maa_alas / "graph" / "edges.json").get("edges") or []
    proposals = load_proposals(maa_alas / "tasks" / "proposals")
    nav = load_json(pipeline / "alas_nav_tasks.json")
    label_counts = load_labels(maa_alas / "eval" / "labels_all.jsonl")

    # 边的端点统计：给页面覆盖表提供导航结构信息，不参与“证据”判定。
    edge_counts = {}
    for edge in edges:
        if not isinstance(edge, dict):
            continue
        endpoints = [edge.get("from")] + list(edge.get("to") or [])
        for page in endpoints:
            if is_page(page):
                edge_counts[page] = edge_counts.get(page, 0) + 1

    classify_pages = sorted(key[len(PAGE_PREFIX):] for key in classify
                            if key.startswith(PAGE_NAME_PREFIX))

    covered_pages = set()
    for proposal in proposals.values():
        covered_pages |= task_pages(proposal)

    evidence_pages = {page for page, count in label_counts.items() if count > 0}
    for page, body in pages_doc.items():
        support = ((body or {}).get("evidence") or {}).get("support", 0)
        if support > 0:
            evidence_pages.add(page)

    reachable = reachable_pages(edges)
    page_rows = []
    uncovered = []
    missing_task = []
    unreachable = []
    for page in classify_pages:
        covered = page in covered_pages
        evidence = label_counts.get(page, 0)
        known_evidence = page in evidence_pages
        can_reach = page in reachable
        page_rows.append({
            "page": page,
            "covered_by_task": covered,
            "labels": evidence,
            "has_evidence": known_evidence,
            "edges": edge_counts.get(page, 0),
            "reachable": can_reach,
        })
        if not covered:
            uncovered.append(page)
            # 可达但没任务 = 真实缺口；图里没路径 = 锁定/无入口，不计失败。
            if can_reach:
                missing_task.append(page)
            else:
                unreachable.append(page)

    uncompiled = []
    freshness = []
    for task_id in sorted(proposals):
        proposal = proposals[task_id]
        compiled = task_id in nav
        ev = proposal.get("evidence") or {}
        stamps = episode_stamps(ev)
        freshness.append({
            "id": task_id,
            "compiled": compiled,
            "support": ev.get("support", 0),
            "contradict": ev.get("contradict", 0),
            "last_episode": max(stamps) if stamps else None,
            "oldest_evidence": min(stamps) if stamps else None,
            "episodes": len(stamps),
        })
        if not compiled:
            uncompiled.append({
                "id": task_id,
                "support": ev.get("support", 0),
                "contradict": ev.get("contradict", 0),
                "reasons": gate_reasons(task_id, proposal, compiled),
            })

    compiled_gaps = []
    for task_id, body in nav.items():
        ev = ((body or {}).get("attach") or {}).get("evidence") or {}
        if ev.get("support", 0) < PROMOTE_SUPPORT:
            compiled_gaps.append({
                "id": task_id,
                "support": ev.get("support", 0),
                "contradict": ev.get("contradict", 0),
            })

    return {
        "pages": {
            "total": len(classify_pages),
            "covered": len(classify_pages) - len(uncovered),
            "uncovered": uncovered,
            "missing_task": missing_task,
            "unreachable": unreachable,
            "rows": page_rows,
        },
        "tasks": {
            "proposals": len(proposals),
            "compiled": len(nav),
            "uncompiled": sorted(uncompiled, key=lambda item: item["id"]),
            "compiled_gaps": sorted(compiled_gaps, key=lambda item: item["id"]),
        },
        "freshness": sorted(freshness, key=lambda item: item["id"]),
    }


def check(report):
    """返回阻断问题列表；unreachable 页不计失败。"""
    issues = []
    for page in report["pages"]["missing_task"]:
        issues.append("页面可达但无任务覆盖: %s" % page)
    for gap in report["tasks"]["compiled_gaps"]:
        issues.append("compiled 任务 support<%s: %s（support=%s）"
                      % (PROMOTE_SUPPORT, gap["id"], gap["support"]))
    return issues


def format_human(report):
    pages = report["pages"]
    tasks = report["tasks"]
    lines = []
    lines.append("页面覆盖 %d/%d，未覆盖 %d = missing_task %d + unreachable %d"
                 % (pages["covered"], pages["total"], len(pages["uncovered"]),
                    len(pages["missing_task"]), len(pages["unreachable"])))
    if pages["missing_task"]:
        lines.append("  missing_task（可达但无任务）: %s" % ", ".join(pages["missing_task"]))
    if pages["unreachable"]:
        lines.append("  unreachable（图中无路径，不计失败）: %s" % ", ".join(pages["unreachable"]))
    lines.append("任务证据 proposals %d / compiled %d / 未编译 %d / compiled 缺口 %d"
                 % (tasks["proposals"], tasks["compiled"],
                    len(tasks["uncompiled"]), len(tasks["compiled_gaps"])))
    for item in tasks["uncompiled"]:
        lines.append("  - %-28s support=%-2s contradict=%s | %s"
                     % (item["id"], item["support"], item["contradict"],
                        "; ".join(item["reasons"])))
    for item in tasks["compiled_gaps"]:
        lines.append("  - %-28s compiled 但 support=%s contradict=%s"
                     % (item["id"], item["support"], item["contradict"]))
    lines.append("证据新鲜度:")
    for row in report["freshness"]:
        lines.append("  %-28s compiled=%-5s support=%-2s last=%-15s oldest=%s"
                     % (row["id"], row["compiled"], row["support"],
                        row["last_episode"] or "-", row["oldest_evidence"] or "-"))
    return "\n".join(lines)


def format_markdown(report):
    pages = report["pages"]
    tasks = report["tasks"]
    issues = check(report)
    lines = [
        "# 覆盖率 / 缺口报告",
        "",
        "> 由 `python maa-alas/coverage.py --markdown docs/coverage.md` 生成，只读统计，不连设备。",
        "",
        "## 总览",
        "",
        "| 指标 | 值 |",
        "| --- | --- |",
        "| 分类页覆盖 | %d / %d |" % (pages["covered"], pages["total"]),
        "| 未覆盖页 | %d |" % len(pages["uncovered"]),
        "| missing_task（可达但无任务） | %d |" % len(pages["missing_task"]),
        "| unreachable（图中无路径，不计失败） | %d |" % len(pages["unreachable"]),
        "| proposals | %d |" % tasks["proposals"],
        "| compiled | %d |" % tasks["compiled"],
        "| 未编译 | %d |" % len(tasks["uncompiled"]),
        "| compiled 但 support<%s | %d |" % (PROMOTE_SUPPORT, len(tasks["compiled_gaps"])),
        "| 阻断问题 | %d |" % len(issues),
        "",
        "## 未编译任务",
        "",
    ]
    if tasks["uncompiled"]:
        lines += ["| 任务 | support | contradict | 原因 |", "| --- | --- | --- | --- |"]
        for item in tasks["uncompiled"]:
            lines.append("| `%s` | %s | %s | %s |"
                         % (item["id"], item["support"], item["contradict"],
                            "; ".join(item["reasons"])))
    else:
        lines.append("无。")
    lines += ["", "## compiled 缺口", ""]
    if tasks["compiled_gaps"]:
        lines += ["| 任务 | support | contradict |", "| --- | --- | --- |"]
        for item in tasks["compiled_gaps"]:
            lines.append("| `%s` | %s | %s |"
                         % (item["id"], item["support"], item["contradict"]))
    else:
        lines.append("无。")
    lines += ["", "## 页面覆盖明细", "",
              "| 页面 | 状态 | labels | edges | 证据 |",
              "| --- | --- | --- | --- | --- |"]
    for row in pages["rows"]:
        if row["covered_by_task"]:
            status = "covered"
        elif row["reachable"]:
            status = "missing_task"
        else:
            status = "unreachable"
        lines.append("| `%s` | %s | %d | %d | %s |"
                     % (row["page"], status, row["labels"], row["edges"],
                        "yes" if row["has_evidence"] else "no"))
    lines += ["", "## 证据新鲜度", "",
              "| 任务 | compiled | support | 最近 episode | 最老证据 |",
              "| --- | --- | --- | --- | --- |"]
    for row in report["freshness"]:
        lines.append("| `%s` | %s | %s | %s | %s |"
                     % (row["id"], "yes" if row["compiled"] else "no", row["support"],
                        row["last_episode"] or "-", row["oldest_evidence"] or "-"))
    lines += ["", "## 阻断问题", ""]
    if issues:
        lines += ["- %s" % issue for issue in issues]
    else:
        lines.append("无。")
    return "\n".join(lines) + "\n"


def main(argv=None, root=None):
    parser = argparse.ArgumentParser(description="覆盖率 / 缺口报告（只读）")
    parser.add_argument("--json", action="store_true", help="输出机器可读 JSON")
    parser.add_argument("--markdown", metavar="PATH", help="写入 Markdown 报告")
    parser.add_argument("--check", action="store_true", help="有阻断缺口时退出码 1")
    args = parser.parse_args(argv)

    try:
        report = collect(root)
    except (OSError, json.JSONDecodeError) as exc:
        print("ERROR: 读取输入失败: %s" % exc, file=sys.stderr)
        return 2

    issues = check(report)
    report["check"] = {"ok": not issues, "issues": issues}

    if args.markdown:
        target = Path(args.markdown)
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(format_markdown(report), encoding="utf-8")
    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        print(format_human(report))
        for issue in issues:
            print("ISSUE %s" % issue)
    if args.check:
        return 1 if issues else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
