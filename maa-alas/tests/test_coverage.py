#!/usr/bin/env python3
"""coverage.py 的纯逻辑测试（假数据，不连设备）。

覆盖 M23 三类页面状态与 compiled 缺口：
  - covered：任务以 entry/expect 引用；
  - missing_task：从 page_main_white 可达但没有任务覆盖（--check 退出 1）；
  - unreachable：图中没有路径（--check 退出 0）。
"""
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import coverage  # noqa: E402

CLASSIFY = "tools/alas2maa/out/pipeline/alas_nav_classify.json"
PAGES = "maa-alas/graph/pages.json"
EDGES = "maa-alas/graph/edges.json"
NAV = "tools/alas2maa/out/pipeline/alas_nav_tasks.json"
PROPOSALS = "maa-alas/tasks/proposals"
LABELS = "maa-alas/eval/labels_all.jsonl"


def write(root, rel, payload):
    path = root / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, ensure_ascii=False), encoding="utf-8")


def read(root, rel):
    return json.loads((root / rel).read_text(encoding="utf-8"))


def proposal(task_id, entry, expect=None, support=3, contradict=0,
             episodes=None, outcome="reached"):
    steps = [{"node": "BTN", "expect": expect}] if expect else []
    return {
        "id": task_id,
        "entry": entry,
        "success_outcome": outcome,
        "steps": steps,
        "evidence": {
            "support": support,
            "contradict": contradict,
            "episodes": episodes or [],
        },
    }


def base_tree(root):
    pages = ("page_main_white", "page_a", "page_b")
    classify = {"PAGE_CLASSIFY": {}}
    for page in pages:
        classify["PAGE_" + page] = {}
    write(root, CLASSIFY, classify)
    write(root, PAGES, {"pages": {page: {"evidence": {"support": 0}} for page in pages}})
    write(root, EDGES, {"edges": [
        {"from": "page_main_white", "button": "A", "to": ["page_a"], "ambiguous": False},
        {"from": "page_a", "button": "B", "to": ["page_b"], "ambiguous": False},
    ]})
    write(root, NAV, {
        "TASK_MAIN": {"attach": {"evidence": {"support": 3, "contradict": 0}}},
        "TASK_A": {"attach": {"evidence": {"support": 3, "contradict": 0}}},
        "TASK_B": {"attach": {"evidence": {"support": 3, "contradict": 0}}},
    })
    write(root, PROPOSALS + "/TASK_MAIN.json",
          proposal("TASK_MAIN", "page_main_white", "page_a",
                   episodes=["ep_20261114_120000"]))
    write(root, PROPOSALS + "/TASK_A.json",
          proposal("TASK_A", "page_a", "page_b", episodes=["ep_20261114_100000"]))
    write(root, PROPOSALS + "/TASK_B.json",
          proposal("TASK_B", "page_b", episodes=["ep_20261113_090000"]))
    labels = [{"image": "x", "page": page} for page in pages]
    path = root / LABELS
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(json.dumps(item) for item in labels) + "\n",
                    encoding="utf-8")


def add_page(root, page, source=None):
    """往假图里加一个分类页；source 非空时补一条可达的单义边。"""
    classify = read(root, CLASSIFY)
    classify["PAGE_" + page] = {}
    write(root, CLASSIFY, classify)
    pages = read(root, PAGES)
    pages["pages"][page] = {"evidence": {"support": 0}}
    write(root, PAGES, pages)
    if source:
        edges = read(root, EDGES)
        edges["edges"].append({"from": source, "button": "X", "to": [page],
                               "ambiguous": False})
        write(root, EDGES, edges)


class CoverageTest(unittest.TestCase):
    def test_missing_task_blocks(self):
        """全部覆盖时通过；新增可达无任务页后 missing_task 阻断。"""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            base_tree(root)

            # 基线：三页都有任务覆盖，--check 退出 0。
            baseline = coverage.collect(root)
            self.assertEqual(baseline["pages"]["missing_task"], [])
            self.assertEqual(baseline["pages"]["unreachable"], [])
            self.assertEqual(coverage.main(["--check"], root=root), 0)

            # page_c 从 page_a 可达，但没有 proposal 引用它。
            add_page(root, "page_c", source="page_a")
            report = coverage.collect(root)
            self.assertIn("page_c", report["pages"]["missing_task"])
            self.assertEqual(report["pages"]["unreachable"], [])
            self.assertTrue(any("page_c" in issue for issue in coverage.check(report)))
            # CLI 退出码：可达但无任务 -> 1
            self.assertEqual(coverage.main(["--check"], root=root), 1)

    def test_unreachable_page_ignored(self):
        """无入边的锁定页归 unreachable，不阻断。"""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            base_tree(root)
            add_page(root, "page_locked")  # 不补边 -> 图中无路径

            report = coverage.collect(root)
            self.assertIn("page_locked", report["pages"]["unreachable"])
            self.assertEqual(report["pages"]["missing_task"], [])
            self.assertEqual(coverage.check(report), [])
            # CLI 退出码：只有不可达页时 -> 0
            self.assertEqual(coverage.main(["--check"], root=root), 0)

    def test_compiled_support_gap_blocks(self):
        """compiled 但 support<3 仍然阻断。"""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            base_tree(root)
            write(root, NAV, {
                "TASK_MAIN": {"attach": {"evidence": {"support": 3, "contradict": 0}}},
                "TASK_A": {"attach": {"evidence": {"support": 2, "contradict": 0}}},
                "TASK_B": {"attach": {"evidence": {"support": 3, "contradict": 0}}},
            })

            report = coverage.collect(root)
            gaps = [item["id"] for item in report["tasks"]["compiled_gaps"]]
            self.assertEqual(gaps, ["TASK_A"])
            self.assertEqual(report["tasks"]["uncompiled"], [])
            self.assertTrue(any("TASK_A" in issue for issue in coverage.check(report)))
            # CLI 退出码：compiled 但 support<3 -> 1
            self.assertEqual(coverage.main(["--check"], root=root), 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
