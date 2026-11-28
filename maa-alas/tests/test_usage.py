#!/usr/bin/env python3
"""usage.py 的纯逻辑单测（临时 fixture，无设备）。

覆盖：
  - 频次统计正确（3 个 episode，含重复 task / click 干扰 / 缺失 action.task 行）
  - 排序 (count 降序, id 升序) 与 --top 截断
  - share 求和 ≈ 1
  - 确定性：两次 build 字节相同
  - blocked 判定：邮件任务 blocked=true 且 call 被替换；正常任务 blocked=false
  - --check：产物最新 -> 0；改一个字节 -> 1
  - 文件头必需字段齐全

可直接运行：python maa-alas/tests/test_usage.py
也可被 pytest / unittest 收集。
"""
import json
import sys
import tempfile
import unittest
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(MAA_ALAS))
import usage  # noqa: E402


def _line(obj):
    return json.dumps(obj, ensure_ascii=False)


class UsageTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        root = Path(self.tmp.name)
        self.episodes = root / "episodes"
        self.proposals = root / "proposals"
        self.plans_dir = root / "plans"
        self.compiled = root / "compiled.json"
        self.out = root / "usage" / "frequent-tasks.json"

        # episode 1：TASK_A 两条 + 一条 click 干扰 + 两条缺 action.task 的行。
        self._write_trace("ep_20261113_000001", [
            {"action": {"op": "task", "task": "TASK_A"}, "t": "2026-11-13T00:00:01"},
            {"action": {"op": "task", "task": "TASK_A"}, "t": "2026-11-13T00:00:02"},
            {"action": {"op": "click", "node": "BTN"}, "t": "2026-11-13T00:00:03"},
            {"action": {"op": "task"}, "t": "2026-11-13T00:00:04"},
            {"action": {"op": "task", "task": None}, "t": "2026-11-13T00:00:05"},
        ])
        # episode 2：TASK_B + 邮件任务（应被标 blocked）。
        self._write_trace("ep_20261114_000002", [
            {"action": {"op": "task", "task": "TASK_B"}, "t": "2026-11-14T00:00:01"},
            {"action": {"op": "task", "task": "TASK_MAIL_CLAIM_ALL"}, "t": "2026-11-14T00:00:02"},
        ])
        # episode 3：TASK_B 再来一次 + TASK_C（与邮件同为 count=1，验证 id 升序）。
        self._write_trace("ep_20261115_000003", [
            {"action": {"op": "task", "task": "TASK_B"}, "t": "2026-11-15T00:00:01"},
            {"action": {"op": "task", "task": "TASK_C"}, "t": "2026-11-15T00:00:02"},
        ])

        # 只给 TASK_A 一份 proposal；其余走「（无 proposal）」兜底。
        self.proposals.mkdir(parents=True, exist_ok=True)
        (self.proposals / "TASK_A.json").write_text(json.dumps({
            "id": "TASK_A",
            "success_outcome": "reached",
            "steps": [{"node": "BTN", "intent": "做任务 A", "goal": True}],
        }, ensure_ascii=False), encoding="utf-8")

        # compiled 集合里只有 TASK_A。
        self.compiled.write_text(json.dumps({"TASK_A": {"recognition": "DirectHit"}}),
                                 encoding="utf-8")

        # plans/ 下一份计划。
        self.plans_dir.mkdir(parents=True, exist_ok=True)
        (self.plans_dir / "one.json").write_text(json.dumps({
            "id": "PLAN_X", "title": "测试计划", "created": "2026-11-14",
            "entry": "page_main_white",
            "steps": [{"kind": "task", "ref": "TASK_A"}],
        }, ensure_ascii=False), encoding="utf-8")

    def _write_trace(self, ep_name, rows):
        d = self.episodes / ep_name
        d.mkdir(parents=True, exist_ok=True)
        (d / "trace.jsonl").write_text("\n".join(_line(r) for r in rows) + "\n",
                                       encoding="utf-8")

    def run_usage(self, *args):
        argv = list(args) + [
            "--episodes", str(self.episodes),
            "--proposals", str(self.proposals),
            "--plans", str(self.plans_dir),
            "--compiled", str(self.compiled),
            "--out", str(self.out),
        ]
        return usage.main(argv)

    def product(self):
        return json.loads(self.out.read_text(encoding="utf-8"))

    # 1. 频次统计 ----------------------------------------------------------
    def test_frequency_counting(self):
        counts, _dates, episodes = usage.scan_episodes(self.episodes)
        self.assertEqual(counts, {
            "TASK_A": 2, "TASK_B": 2, "TASK_C": 1, "TASK_MAIL_CLAIM_ALL": 1,
        })
        self.assertEqual(episodes, 3)
        self.assertEqual(sum(counts.values()), 6)

        self.assertEqual(self.run_usage(), 0)
        p = self.product()
        self.assertEqual(p["source"]["task_calls"], 6)
        self.assertEqual(p["source"]["distinct_tasks"], 4)
        self.assertEqual(p["source"]["episodes"], 3)

    # 2. 排序 + --top 截断 -------------------------------------------------
    def test_sort_and_top(self):
        self.assertEqual(self.run_usage(), 0)
        ids = [e["id"] for e in self.product()["entries"]]
        # count 降序 / id 升序：A(2) B(2) C(1) MAIL(1)
        self.assertEqual(ids, ["TASK_A", "TASK_B", "TASK_C", "TASK_MAIL_CLAIM_ALL"])
        counts = [e["count"] for e in self.product()["entries"]]
        self.assertEqual(counts, [2, 2, 1, 1])

        self.assertEqual(self.run_usage("build", "--top", "2"), 0)
        p = self.product()
        self.assertEqual([e["id"] for e in p["entries"]], ["TASK_A", "TASK_B"])
        self.assertEqual([e["rank"] for e in p["entries"]], [1, 2])
        self.assertEqual(p["source"]["top"], 2)
        self.assertEqual(p["source"]["distinct_tasks"], 4)  # source 统计不受 top 影响

    # 3. share 求和 ≈ 1 ---------------------------------------------------
    def test_share_sum_approx_one(self):
        self.assertEqual(self.run_usage(), 0)  # top=20，4 个 distinct 全收录
        total = sum(e["share"] for e in self.product()["entries"])
        self.assertAlmostEqual(total, 1.0, delta=0.01)
        for e in self.product()["entries"]:
            self.assertEqual(e["share"], round(e["count"] / 6, 4))

    # 4. 确定性 -----------------------------------------------------------
    def test_determinism(self):
        self.assertEqual(self.run_usage(), 0)
        first = self.out.read_bytes()
        self.assertEqual(self.run_usage(), 0)
        second = self.out.read_bytes()
        self.assertEqual(first, second)
        # 不带任何时间戳字段
        self.assertNotIn("generated_at", self.product())
        self.assertNotIn("timestamp", self.product())

    # 5. blocked 判定 -----------------------------------------------------
    def test_blocked(self):
        self.assertEqual(self.run_usage(), 0)
        by_id = {e["id"]: e for e in self.product()["entries"]}

        mail = by_id["TASK_MAIL_CLAIM_ALL"]
        self.assertTrue(mail["blocked"])
        self.assertEqual(mail["call"], usage.BLOCKED_CALL)
        # M31：blocked_reason 现在是安全清单里该条的 why，不再是硬编码文案。
        self.assertEqual(mail["blocked_reason"],
                         usage._SAFETY.reason_of("tasks", "TASK_MAIL_CLAIM_ALL"))
        self.assertIn("邮件", mail["blocked_reason"])

        normal = by_id["TASK_A"]
        self.assertFalse(normal["blocked"])
        self.assertEqual(normal["call"], 'maa_task {"id": "TASK_A"}')
        self.assertIsNone(normal["blocked_reason"])

    # 6. --check ----------------------------------------------------------
    def test_check(self):
        self.assertEqual(self.run_usage(), 0)          # 先 build 出产物
        self.assertEqual(self.run_usage("--check"), 0)  # 最新 -> 0
        data = bytearray(self.out.read_bytes())
        data[0] ^= 0x01                                  # 改一个字节
        self.out.write_bytes(bytes(data))
        self.assertEqual(self.run_usage("--check"), 1)  # 变脏 -> 1

    # 7. 文件头必需字段 ---------------------------------------------------
    def test_header_fields(self):
        self.assertEqual(self.run_usage(), 0)
        p = self.product()
        for key in ("file_purpose", "how_to_call", "counting_rule", "safety", "source"):
            self.assertIn(key, p)
        self.assertEqual(p["schema"], 1)
        self.assertEqual(p["generated_by"], "python maa-alas/usage.py build")
        src = p["source"]
        for key in ("episodes", "task_calls", "distinct_tasks", "first_seen", "last_seen", "top"):
            self.assertIn(key, src)

    # 附加：purpose / compiled / plans 自解释 ------------------------------
    def test_purpose_compiled_and_plans(self):
        self.assertEqual(self.run_usage(), 0)
        p = self.product()
        by_id = {e["id"]: e for e in p["entries"]}
        self.assertTrue(by_id["TASK_A"]["compiled"])
        self.assertIn("做任务 A", by_id["TASK_A"]["purpose"])
        self.assertFalse(by_id["TASK_B"]["compiled"])
        self.assertEqual(by_id["TASK_B"]["purpose"], usage.NO_PROPOSAL)
        self.assertEqual(p["plans"]["note"], usage.PLANS_NOTE)
        self.assertEqual(len(p["plans"]["items"]), 1)
        self.assertEqual(p["plans"]["items"][0]["call"], 'maa_plan {"plan_id": "PLAN_X"}')
        self.assertEqual(p["plans"]["items"][0]["steps"], 1)


if __name__ == "__main__":
    unittest.main()
