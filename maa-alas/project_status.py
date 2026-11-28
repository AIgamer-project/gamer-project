#!/usr/bin/env python3
"""项目状态面板：proposals / 编译产物 / 闸门缺口 / 证据矩阵（只读）。

用法：
  python maa-alas/project_status.py            # 人类可读
  python maa-alas/project_status.py --json     # 机器可读
  python maa-alas/project_status.py --check    # 有 compiled 缺口或链断裂时退出码 1
"""
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parent
sys.path.insert(0, str(MAA_ALAS))

import task_lint  # noqa: E402

DEFAULT_PROPOSALS = MAA_ALAS / "tasks" / "proposals"
DEFAULT_PIPELINE = MAA_ALAS.parent / "tools" / "alas2maa" / "out" / "pipeline"
DEFAULT_NAV = DEFAULT_PIPELINE / "alas_nav_tasks.json"
DEFAULT_GRAPH = MAA_ALAS / "graph"
DEFAULT_LABELS = MAA_ALAS / "eval" / "labels_all.jsonl"
PROMOTE_SUPPORT = 3
STAMP = re.compile(r"(\d{8}_\d{6})")


def load_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def sha256_file(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def latest_episode(labels_path):
    """labels 文件名里的时间戳是当前唯一的 episode 时间来源。"""
    latest = None
    total = 0
    path = Path(labels_path)
    if not path.exists():
        return None, 0
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line.strip():
            continue
        total += 1
        try:
            image = json.loads(line).get("image", "")
        except json.JSONDecodeError:
            continue
        match = STAMP.search(image)
        if match and (latest is None or match.group(1) > latest):
            latest = match.group(1)
    return latest, total


def collect(proposals_dir=DEFAULT_PROPOSALS, nav_path=DEFAULT_NAV,
            graph_dir=DEFAULT_GRAPH, labels_path=DEFAULT_LABELS):
    proposals = {}
    for path in sorted(Path(proposals_dir).glob("*.json")):
        try:
            data = load_json(path)
        except json.JSONDecodeError:
            continue
        proposals[path.stem] = data

    nav = load_json(nav_path)
    nodes = task_lint.load_pipeline_nodes(Path(nav_path).parent) | task_lint.load_local_nodes(
        MAA_ALAS / "local" / "nodes.json")
    pages = task_lint.load_pages(graph_dir)
    button_from = task_lint.load_button_from(graph_dir)

    unqualified = []
    chain_broken = []
    for task_id, data in proposals.items():
        ev = data.get("evidence") or {}
        if ev.get("support", 0) < PROMOTE_SUPPORT or ev.get("contradict", 0) > 0:
            unqualified.append({
                "id": task_id,
                "support": ev.get("support", 0),
                "contradict": ev.get("contradict", 0),
                "since": ev.get("since"),
            })
        errors, _, _ = task_lint.lint_proposal(Path(proposals_dir) / (task_id + ".json"),
                                               nodes, pages, button_from)
        broken = [err for err in errors if "链路不连续" in err]
        if broken:
            chain_broken.append({"id": task_id, "errors": broken})

    gaps = []
    matrix = []
    for task_id, body in nav.items():
        ev = (body.get("attach") or {}).get("evidence") or {}
        matrix.append({
            "id": task_id,
            "support": ev.get("support", 0),
            "contradict": ev.get("contradict", 0),
            "reached": (ev.get("outcomes") or {}).get("reached", 0),
            "claimed": (ev.get("outcomes") or {}).get("claimed", 0),
            "empty": (ev.get("outcomes") or {}).get("empty", 0),
            "last_ok": ev.get("last_ok"),
        })
        if ev.get("support", 0) < PROMOTE_SUPPORT or ev.get("contradict", 0) > 0:
            gaps.append({"id": task_id, "support": ev.get("support", 0),
                         "contradict": ev.get("contradict", 0),
                         "since": ev.get("since")})

    episode, labels = latest_episode(labels_path)
    return {
        "proposals": len(proposals),
        "compiled": len(nav),
        "unqualified": sorted(unqualified, key=lambda item: item["id"]),
        "compiled_gaps": sorted(gaps, key=lambda item: item["id"]),
        "chain_broken": sorted(chain_broken, key=lambda item: item["id"]),
        "matrix": sorted(matrix, key=lambda item: item["id"]),
        "sha256": sha256_file(nav_path),
        "latest_episode": episode,
        "labels": labels,
    }


def check(status):
    """返回问题列表；空列表代表通过。"""
    issues = []
    for gap in status["compiled_gaps"]:
        issues.append("compiled 任务未达标: %s（support=%s contradict=%s）"
                      % (gap["id"], gap["support"], gap["contradict"]))
    for item in status["chain_broken"]:
        issues.append("proposal 链断裂: %s（%s）" % (item["id"], "; ".join(item["errors"])))
    return issues


def format_human(status):
    lines = []
    lines.append("proposals %d / compiled %d / labels %d"
                 % (status["proposals"], status["compiled"], status["labels"]))
    lines.append("SHA256 %s" % status["sha256"])
    lines.append("最近 episode %s" % (status["latest_episode"] or "无"))
    lines.append("未达标 proposals %d:" % len(status["unqualified"]))
    for item in status["unqualified"]:
        lines.append("  - %-28s support=%-2s contradict=%s since=%s"
                     % (item["id"], item["support"], item["contradict"], item["since"]))
    lines.append("compiled 缺口 %d:" % len(status["compiled_gaps"]))
    for item in status["compiled_gaps"]:
        lines.append("  - %-28s support=%-2s contradict=%s"
                     % (item["id"], item["support"], item["contradict"]))
    lines.append("chain 断裂 %d:" % len(status["chain_broken"]))
    for item in status["chain_broken"]:
        lines.append("  - %s: %s" % (item["id"], "; ".join(item["errors"])))
    lines.append("support 矩阵（compiled）:")
    lines.append("  %-30s %7s %10s %7s %6s %6s %-10s"
                 % ("task", "support", "contradict", "reached", "claimed", "empty", "last_ok"))
    for row in status["matrix"]:
        lines.append("  %-30s %7s %10s %7s %6s %6s %-10s"
                     % (row["id"], row["support"], row["contradict"], row["reached"],
                        row["claimed"], row["empty"], row["last_ok"]))
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description="项目状态（只读）")
    parser.add_argument("--json", action="store_true", help="输出机器可读 JSON")
    parser.add_argument("--check", action="store_true", help="有缺口/断链时退出码 1")
    parser.add_argument("--proposals", default=str(DEFAULT_PROPOSALS))
    parser.add_argument("--nav", default=str(DEFAULT_NAV))
    parser.add_argument("--graph", default=str(DEFAULT_GRAPH))
    parser.add_argument("--labels", default=str(DEFAULT_LABELS))
    args = parser.parse_args(argv)

    status = collect(args.proposals, args.nav, args.graph, args.labels)
    if args.json:
        print(json.dumps(status, ensure_ascii=False, indent=2))
    else:
        print(format_human(status))
    if args.check:
        issues = check(status)
        for issue in issues:
            print("ISSUE %s" % issue)
        return 1 if issues else 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
