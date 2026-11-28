#!/usr/bin/env python3
"""project_status 单测：正常 / compiled 缺口 / proposal 断链。"""
import json
import sys
import tempfile
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(MAA_ALAS))

import project_status  # noqa: E402


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")


def step(node, expect=None):
    data = {"node": node}
    if expect:
        data["expect"] = expect
    return data


def make_fixture(root, nav_tasks, proposal_steps, proposals=None):
    graph = root / "graph"
    pipeline = root / "pipeline"
    write_json(graph / "pages.json", {"pages": {"page_a": {}, "page_b": {}}})
    write_json(graph / "edges.json", {"edges": [
        {"from": "page_a", "button": "NODE_B", "to": ["page_b"]},
        {"from": "page_b", "button": "NODE_C", "to": ["page_a"]},
    ]})
    write_json(pipeline / "alas_fixture.json", {
        "NODE_A": {"roi": [0, 0, 9, 9]},
        "NODE_B": {"roi": [0, 0, 9, 9]},
        "NODE_C": {"roi": [0, 0, 9, 9]},
    })
    nav = {}
    for task_id, support in nav_tasks.items():
        nav[task_id] = {"attach": {
            "entry": "page_a",
            "steps": [],
            "evidence": {"support": support, "contradict": 0,
                         "outcomes": {"reached": support}},
        }}
    nav_path = pipeline / "alas_nav_tasks.json"
    write_json(nav_path, nav)

    proposals_dir = root / "proposals"
    for task_id, support in (proposals or {}).items():
        write_json(proposals_dir / (task_id + ".json"), {
            "id": task_id,
            "entry": "page_a",
            "success_outcome": "reached",
            "steps": proposal_steps.get(task_id, []),
            "evidence": {"support": support, "contradict": 0,
                         "since": "2026-11-14T00:00:00"},
        })
    labels = root / "labels_all.jsonl"
    labels.write_text(json.dumps({"image": "../graph/x_20261114_120000_A.png"}) + "\n",
                      encoding="utf-8")
    return proposals_dir, nav_path, graph, labels


def run_case(root, nav_tasks, proposal_steps, proposals):
    args = make_fixture(root, nav_tasks, proposal_steps, proposals)
    status = project_status.collect(*args)
    return status, project_status.check(status)


def main():
    out = []
    with tempfile.TemporaryDirectory() as d:
        status, issues = run_case(Path(d) / "ok",
                                  {"TASK_OK": 3},
                                  {"TASK_OK": [step("NODE_A")]},
                                  {"TASK_OK": 3})
        out.append(("normal clean", not issues and status["compiled"] == 1,
                    "issues=%s compiled=%d" % (issues, status["compiled"])))
        out.append(("latest episode parsed", status["latest_episode"] == "20261114_120000",
                    "episode=%s labels=%d" % (status["latest_episode"], status["labels"])))
        out.append(("sha256 present", len(status["sha256"]) == 64, status["sha256"][:12]))

    with tempfile.TemporaryDirectory() as d:
        status, issues = run_case(Path(d) / "gap",
                                  {"TASK_GAP": 2},
                                  {"TASK_GAP": [step("NODE_A")]},
                                  {"TASK_GAP": 2})
        hit = any("compiled 任务未达标" in item for item in issues)
        out.append(("compiled gap -> exit 1", hit and len(issues) == 1, "issues=%s" % issues))

    with tempfile.TemporaryDirectory() as d:
        status, issues = run_case(Path(d) / "broken",
                                  {"TASK_BROKEN": 3},
                                  {"TASK_BROKEN": [step("NODE_A", "page_b"), step("NODE_B")]},
                                  {"TASK_BROKEN": 3})
        hit = any("链路不连续" in item for item in issues)
        out.append(("broken chain -> exit 1", hit, "issues=%s" % issues))

    failed = 0
    for name, passed, info in out:
        print("[%s] %-26s %s" % ("PASS" if passed else "FAIL", name, info))
        if not passed:
            failed += 1
    print("failed %d/%d" % (failed, len(out)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
