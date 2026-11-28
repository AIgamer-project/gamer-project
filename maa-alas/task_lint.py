#!/usr/bin/env python3
"""proposal 静态检查器：节点 / 期望页 / 链路连续性 / 禁词 / success_outcome。

只读：不修改任何文件，不连设备。
用法：python maa-alas/task_lint.py [--check]
退出码：0 = 全部通过；1 = 至少一个错误。
"""
import argparse
import json
import sys
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parent
REPO = MAA_ALAS.parent
if str(MAA_ALAS) not in sys.path:
    sys.path.insert(0, str(MAA_ALAS))
# M31：禁止项从 config/safety.json 读，与 plan / compile / usage 同源。
from safety import load as load_safety  # noqa: E402

_SAFETY = load_safety()

DEFAULT_PROPOSALS = MAA_ALAS / "tasks" / "proposals"
DEFAULT_PIPELINE = REPO / "tools" / "alas2maa" / "out" / "pipeline"
DEFAULT_GRAPH = MAA_ALAS / "graph"
DEFAULT_LOCAL_NODES = MAA_ALAS / "local" / "nodes.json"

# 禁止项见 config/safety.json（M31），不再是本文件的硬编码常量。
ALLOWED_OUTCOMES = ("claimed", "reached", "empty")


def load_json(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def has_forbidden(text):
    """命中安全清单的禁用 token 则返回 (kind, value, why)，否则 None。"""
    return _SAFETY.hit(text, kinds=("tokens",))


def load_pipeline_nodes(pipeline_dir):
    """pipeline 根键即节点名；只收带识别/点击定义的条目。"""
    nodes = set()
    for path in sorted(Path(pipeline_dir).glob("*.json")):
        data = load_json(path)
        if not isinstance(data, dict):
            continue
        for name, body in data.items():
            if isinstance(body, dict) and ("roi" in body or "target" in body or "template" in body):
                nodes.add(name)
    return nodes


def load_pages(graph_dir):
    return set(load_json(Path(graph_dir) / "pages.json").get("pages", {}))


def load_button_from(graph_dir):
    """button 节点 -> 可能的来源页集合（edges 推导）。"""
    mapping = {}
    for edge in load_json(Path(graph_dir) / "edges.json").get("edges", []):
        button = edge.get("button")
        source = edge.get("from")
        if button and source:
            mapping.setdefault(button, set()).add(source)
    return mapping


def load_local_nodes(path):
    path = Path(path)
    if not path.exists():
        return set()
    data = load_json(path)
    return set(data) if isinstance(data, dict) else set()


def lint_proposal(path, nodes, pages, button_from):
    """返回 (errors, chain_checked, chain_skipped)。"""
    errors = []
    try:
        data = load_json(path)
    except Exception as exc:  # 坏 JSON 本身就是错误
        return ["JSON 解析失败: %s" % exc], 0, 0

    if not isinstance(data, dict):
        return ["proposal 根节点不是对象"], 0, 0

    task_id = data.get("id")
    if task_id != path.stem:  # id 必须与文件名一致
        errors.append("id 与文件名不一致: id=%r file=%s" % (task_id, path.stem))
    task_hit = _SAFETY.hit(task_id, kinds=("tasks", "tokens"))
    if task_hit:
        errors.append("禁止的任务 id: %s（原因：%s）" % (task_id, task_hit[2]))

    entry = data.get("entry")
    if entry not in pages:
        errors.append("entry 不是已知页: %s" % entry)
    entry_hit = has_forbidden(entry)
    if entry_hit:
        errors.append("entry 含禁止词 %s（原因：%s）" % (entry_hit[1], entry_hit[2]))

    outcome = data.get("success_outcome")
    if outcome not in ALLOWED_OUTCOMES:
        errors.append("success_outcome 非法: %r（允许 %s）" % (outcome, "/".join(ALLOWED_OUTCOMES)))

    steps = data.get("steps")
    if not isinstance(steps, list) or not steps:
        errors.append("steps 为空或不是数组")
        return errors, 0, 0

    chain_checked = 0
    chain_skipped = 0
    for index, step in enumerate(steps, 1):
        if not isinstance(step, dict):
            errors.append("steps[%d] 不是对象" % index)
            continue
        node = step.get("node")
        is_key_step = step.get("mode") == "key" and node is None  # key 步骤没有节点
        if not is_key_step:
            if node not in nodes:
                errors.append("steps[%d] 未知节点: %s" % (index, node))
            node_hit = has_forbidden(node)
            if node_hit:
                errors.append("steps[%d] 节点含禁止词 %s（原因：%s）"
                              % (index, node_hit[1], node_hit[2]))

        expect = step.get("expect")
        if expect is not None:
            if expect not in pages:
                errors.append("steps[%d] 未知期望页: %s" % (index, expect))
            expect_hit = has_forbidden(expect)
            if expect_hit:
                errors.append("steps[%d] 期望页含禁止词 %s（原因：%s）"
                              % (index, expect_hit[1], expect_hit[2]))

        expect_node = step.get("expect_node")
        if expect_node is not None and expect_node not in nodes:
            errors.append("steps[%d] 未知期望节点: %s" % (index, expect_node))
        expect_node_hit = has_forbidden(expect_node)
        if expect_node_hit:
            errors.append("steps[%d] 期望节点含禁止词 %s（原因：%s）"
                          % (index, expect_node_hit[1], expect_node_hit[2]))

    # 相邻步骤链路：第 N 步 expect(page) 应等于第 N+1 步 node 的来源页之一。
    for index in range(len(steps) - 1):
        expect = steps[index].get("expect") if isinstance(steps[index], dict) else None
        next_node = steps[index + 1].get("node") if isinstance(steps[index + 1], dict) else None
        if expect not in pages or next_node not in button_from:
            chain_skipped += 1  # 推不出来就跳过并计数
            continue
        chain_checked += 1
        if expect not in button_from[next_node]:
            errors.append("链路不连续: 步骤%d expect=%s，但 %s 来自 %s"
                          % (index + 1, expect, next_node, sorted(button_from[next_node])))
    return errors, chain_checked, chain_skipped


def lint_all(proposals_dir=DEFAULT_PROPOSALS, pipeline_dir=DEFAULT_PIPELINE,
             graph_dir=DEFAULT_GRAPH, local_nodes=DEFAULT_LOCAL_NODES):
    nodes = load_pipeline_nodes(pipeline_dir) | load_local_nodes(local_nodes)
    pages = load_pages(graph_dir)
    button_from = load_button_from(graph_dir)
    results = []
    for path in sorted(Path(proposals_dir).glob("*.json")):
        errors, checked, skipped = lint_proposal(path, nodes, pages, button_from)
        results.append({
            "id": path.stem,
            "path": path,
            # TASK_MAIL_CLAIM_ALL 是故意留档的阻塞证据，标记后不计入错误数
            "blocked": path.stem in _SAFETY.tasks,
            "errors": errors,
            "chain_checked": checked,
            "chain_skipped": skipped,
        })
    return results


def main(argv=None):
    parser = argparse.ArgumentParser(description="proposal 静态检查（只读）")
    parser.add_argument("--check", action="store_true", help="只报告，不修改文件")
    args = parser.parse_args(argv)

    results = lint_all()
    bad = 0
    blocked = 0
    for item in results:
        if item["blocked"]:
            blocked += 1
            reason = _SAFETY.reason_of("tasks", item["id"])
            print("BLOCKED (expected) %s（原因：%s）" % (item["id"], reason))
            for err in item["errors"]:  # 仍列出每条命中原因，便于核对
                print("  - %s" % err)
        elif item["errors"]:
            bad += 1
            print("FAIL %s" % item["id"])
            for err in item["errors"]:
                print("  - %s" % err)
        else:
            print("OK   %s（steps 链路检查 %d 条，跳过 %d 条）"
                  % (item["id"], item["chain_checked"], item["chain_skipped"]))
    print("proposals %d / 通过 %d / 失败 %d / blocked %d%s"
          % (len(results), len(results) - bad - blocked, bad, blocked,
             "（check only）" if args.check else ""))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
