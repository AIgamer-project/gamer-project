#!/usr/bin/env python3
"""M29 离线计划模拟自测：纯临时目录 fixture，不连设备、不写真实仓库。

3 个用例：
  1. valid plan route：task/goto 逐步落点 + BFS 路线长度 + 回显字段 + CLI 退出码 0
  2. missing task：引用不存在的 proposal -> issues
  3. unreachable target：goto 目标在图里无路径 -> unreachable
"""
import contextlib
import io
import json
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))  # maa-alas/
import plan  # noqa: E402

GRAPH_REL = "graph"
TASKS_REL = "tasks/proposals"
OUT_REL = "out"


def write(root, rel, payload):
    path = root / rel
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n",
                    encoding="utf-8")


def proposal(task_id, entry, expect):
    """满足 compile.load_proposals 的最小合法提议（steps 非空、每步有 node）。"""
    return {
        "id": task_id,
        "entry": entry,
        "success_outcome": "reached",
        "steps": [{"node": "BTN", "expect": expect}],
        "evidence": {"support": 3, "contradict": 0},
        "status": "observed",
    }


def make_plan(steps, plan_id="PLAN_SIM", entry="page_main_white"):
    return {
        "id": plan_id,
        "title": "simulate test",
        "created": "2026-11-16",
        "entry": entry,
        "steps": steps,
    }


def base_edges():
    return [
        {"from": "page_main_white", "button": "A", "to": ["page_a"],
         "ambiguous": False},
        {"from": "page_main_white", "button": "B", "to": ["page_b"],
         "ambiguous": False},
        # 回主界面的边落在别名页 page_main，canonical 后等价 page_main_white。
        {"from": "page_a", "button": "MAIN", "to": ["page_main"],
         "ambiguous": False},
    ]


def fixture(root, edges=None, proposals=None, compiled=None):
    pages = {
        "page_main_white": {},
        "page_main": {"alias_of": "page_main_white"},
        "page_a": {},
        "page_b": {},
        "page_locked": {},
    }
    write(root, GRAPH_REL + "/pages.json", {"schema": 1, "pages": pages})
    write(root, GRAPH_REL + "/edges.json", {"schema": 1, "edges": edges or []})
    write(root, OUT_REL + "/pipeline/alas_nav_tasks.json", compiled or {})
    for task_id, body in (proposals or {}).items():
        write(root, TASKS_REL + "/" + task_id + ".json", body)


class SimulateTest(unittest.TestCase):
    def test_valid_plan_route(self):
        """合法计划：逐步预测落点，BFS 路线长度正确，回显字段不影响结果。"""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            proposals = {
                "TASK_GO_A": proposal("TASK_GO_A", "page_main_white", "page_a"),
                "TASK_GO_B": proposal("TASK_GO_B", "page_main_white", "page_b"),
            }
            fixture(root, edges=base_edges(), proposals=proposals,
                    compiled={"TASK_GO_A": {}, "TASK_GO_B": {}})
            plan_file = root / "plans" / "p.json"
            write(root, "plans/p.json", make_plan([
                {"kind": "task", "ref": "TASK_GO_A", "optional": True,
                 "on_fail": "skip", "once_per_day": True},
                {"kind": "goto", "ref": "page_main_white"},
                {"kind": "task", "ref": "TASK_GO_B"},
            ]))
            results, code = plan.simulate(plan_file, root / GRAPH_REL,
                                          root / TASKS_REL, root / OUT_REL)
            self.assertEqual(code, 0)
            self.assertEqual(len(results), 1)
            r = results[0]
            self.assertTrue(r["ok"])
            self.assertEqual(r["plan"], "PLAN_SIM")
            self.assertEqual(r["issues"], [])
            self.assertEqual(r["unreachable"], [])
            sims = r["simulated"]
            # step0 task：entry 等于当前页 -> 0 边，落在 page_a
            # step1 goto：page_a -> page_main_white 经别名边 1 跳
            # step2 task：从主界面进 TASK_GO_B -> 0 边，落在 page_b
            self.assertEqual(
                [(s["from"], s["to"], s["route_steps"]) for s in sims],
                [("page_main_white", "page_a", 0),
                 ("page_a", "page_main_white", 1),
                 ("page_main_white", "page_b", 0)])
            self.assertEqual(sims[0]["optional"], True)
            self.assertEqual(sims[0]["on_fail"], "skip")
            self.assertEqual(sims[0]["once_per_day"], True)
            self.assertEqual(sims[2]["optional"], False)
            self.assertEqual(sims[2]["on_fail"], "stop")
            self.assertEqual(sims[2]["once_per_day"], False)

            # CLI 分支：--simulate 打印单个 JSON 对象，退出码 0。
            buf = io.StringIO()
            argv = ["plan.py", "--plan", str(plan_file),
                    "--graph", str(root / GRAPH_REL),
                    "--tasks", str(root / TASKS_REL),
                    "--out", str(root / OUT_REL), "--simulate"]
            saved = sys.argv
            sys.argv = argv
            try:
                with contextlib.redirect_stdout(buf):
                    cli_code = plan.main()
            finally:
                sys.argv = saved
            self.assertEqual(cli_code, 0)
            self.assertTrue(json.loads(buf.getvalue())["ok"])

    def test_missing_task(self):
        """计划引用不存在的 proposal：记录 issue，退出码 1。"""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fixture(root, edges=base_edges(), compiled={"TASK_GO_A": {}})
            plan_file = root / "plans" / "missing.json"
            write(root, "plans/missing.json", make_plan([
                {"kind": "task", "ref": "TASK_NO_SUCH"},
            ]))
            results, code = plan.simulate(plan_file, root / GRAPH_REL,
                                          root / TASKS_REL, root / OUT_REL)
            self.assertEqual(code, 1)
            r = results[0]
            self.assertFalse(r["ok"])
            self.assertTrue(any("TASK_NO_SUCH" in issue for issue in r["issues"]))
            self.assertEqual(r["unreachable"], [])
            self.assertEqual(r["simulated"][0]["to"], None)

    def test_unreachable_target(self):
        """goto 目标在图里没有路径：记录 unreachable，退出码 1。"""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            fixture(root, edges=base_edges())
            plan_file = root / "plans" / "unreachable.json"
            write(root, "plans/unreachable.json", make_plan([
                {"kind": "goto", "ref": "page_locked"},
            ]))
            results, code = plan.simulate(plan_file, root / GRAPH_REL,
                                          root / TASKS_REL, root / OUT_REL)
            self.assertEqual(code, 1)
            r = results[0]
            self.assertFalse(r["ok"])
            self.assertEqual(r["issues"], [])
            self.assertEqual(len(r["unreachable"]), 1)
            self.assertEqual(r["unreachable"][0]["to"], "page_locked")
            self.assertEqual(r["simulated"][0]["route_steps"], -1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
