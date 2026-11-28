#!/usr/bin/env python3
"""task_lint 单测：4 个坏用例 + 1 个好用例 + blocked 白名单。"""
import contextlib
import io
import json
import sys
import tempfile
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(MAA_ALAS))

import task_lint  # noqa: E402


def write_json(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")


def make_fixture(root):
    graph = root / "graph"
    pipeline = root / "pipeline"
    local = root / "local" / "nodes.json"
    proposals = root / "proposals"
    write_json(graph / "pages.json", {"schema": 1, "pages": {
        "page_a": {"check": [], "priority": 1},
        "page_b": {"check": [], "priority": 2},
    }})
    write_json(graph / "edges.json", {"schema": 1, "edges": [
        {"from": "page_a", "button": "NODE_B", "to": ["page_b"], "ambiguous": False},
    ]})
    write_json(pipeline / "alas_fixture.json", {
        "NODE_A": {"roi": [0, 0, 10, 10], "target": [0, 0, 5, 5]},
        "NODE_B": {"roi": [0, 0, 10, 10], "target": [0, 0, 5, 5]},
    })
    write_json(local, {"LOCAL_NODE": {"threshold": 0.9}})

    good = {"id": "TASK_GOOD", "entry": "page_a", "success_outcome": "reached",
            "steps": [{"node": "NODE_A"}, {"node": "NODE_B", "expect": "page_b"}]}
    bad_node = {"id": "TASK_BAD_NODE", "entry": "page_a", "success_outcome": "reached",
                "steps": [{"node": "NODE_NO_SUCH"}]}
    bad_expect = {"id": "TASK_BAD_EXPECT", "entry": "page_a", "success_outcome": "reached",
                  "steps": [{"node": "NODE_A", "expect": "page_no_such"}]}
    bad_word = {"id": "TASK_FAKE_MAIL", "entry": "page_a", "success_outcome": "reached",
                "steps": [{"node": "NODE_A"}]}
    bad_outcome = {"id": "TASK_BAD_OUTCOME", "entry": "page_a", "success_outcome": "done",
                   "steps": [{"node": "NODE_A"}]}
    bad_chain = {"id": "TASK_BAD_CHAIN", "entry": "page_a", "success_outcome": "reached",
                 "steps": [{"node": "NODE_B", "expect": "page_b"}, {"node": "NODE_B"}]}
    for name, data in (("TASK_GOOD", good), ("TASK_BAD_NODE", bad_node),
                       ("TASK_BAD_EXPECT", bad_expect), ("TASK_FAKE_MAIL", bad_word),
                       ("TASK_BAD_OUTCOME", bad_outcome), ("TASK_BAD_CHAIN", bad_chain)):
        write_json(proposals / (name + ".json"), data)
    return proposals, pipeline, graph, local


def main():
    out = []
    with tempfile.TemporaryDirectory() as d:
        root = Path(d)
        proposals, pipeline, graph, local = make_fixture(root)
        results = task_lint.lint_all(proposals, pipeline, graph, local)
        by_id = {item["id"]: item for item in results}

        good = by_id["TASK_GOOD"]
        out.append(("good proposal clean", not good["errors"], "errors=%s" % good["errors"]))
        out.append(("chain skip counted", good["chain_checked"] == 0 and good["chain_skipped"] == 1,
                    "checked=%d skipped=%d" % (good["chain_checked"], good["chain_skipped"])))

        def hit(task, needle):
            errs = by_id[task]["errors"]
            return any(needle in e for e in errs), errs

        ok, errs = hit("TASK_BAD_NODE", "未知节点")
        out.append(("unknown node rejected", ok, "errors=%s" % errs))
        ok, errs = hit("TASK_BAD_EXPECT", "未知期望页")
        out.append(("unknown expect rejected", ok, "errors=%s" % errs))
        ok, errs = hit("TASK_FAKE_MAIL", "禁止")
        out.append(("forbidden word rejected", ok, "errors=%s" % errs))
        ok, errs = hit("TASK_BAD_OUTCOME", "success_outcome 非法")
        out.append(("bad outcome rejected", ok, "errors=%s" % errs))
        ok, errs = hit("TASK_BAD_CHAIN", "链路不连续")
        out.append(("broken chain rejected", ok, "errors=%s" % errs))

        fake = by_id["TASK_FAKE_MAIL"]
        out.append(("fake mail not blocked", not fake["blocked"] and bool(fake["errors"]),
                    "blocked=%s errors=%s" % (fake["blocked"], fake["errors"])))

    # blocked 白名单：真实仓库里 TASK_MAIL_CLAIM_ALL 存在时 --check 应退出 0
    buffer = io.StringIO()
    with contextlib.redirect_stdout(buffer):
        rc = task_lint.main(["--check"])
    text = buffer.getvalue()
    out.append(("real repo --check exit 0", rc == 0, "rc=%d" % rc))
    out.append(("blocked banner printed",
                "BLOCKED (expected) TASK_MAIL_CLAIM_ALL" in text,
                "has_banner=%s" % ("BLOCKED (expected) TASK_MAIL_CLAIM_ALL" in text)))

    real = task_lint.lint_all()
    blocked_items = [item for item in real if item["blocked"]]
    other_errors = [item["id"] for item in real if item["errors"] and not item["blocked"]]
    out.append(("blocked keeps reasons",
                bool(blocked_items) and bool(blocked_items[0]["errors"]),
                "blocked=%d reasons=%d" % (len(blocked_items),
                                           len(blocked_items[0]["errors"]) if blocked_items else 0)))
    out.append(("no other real errors", not other_errors, "other_errors=%s" % other_errors))

    failed = 0
    for name, passed, info in out:
        print("[%s] %-26s %s" % ("PASS" if passed else "FAIL", name, info))
        if not passed:
            failed += 1
    print("failed %d/%d" % (failed, len(out)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
