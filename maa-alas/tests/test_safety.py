#!/usr/bin/env python3
"""M31 安全清单单测（unittest，纯文件 / 子进程，无设备）。

覆盖：
  - load() 只返回 disabled=true 的项（enabled 项仍在 all_entries 里）
  - fail-closed：文件缺失 / schema=2 / 坏 JSON / 条目缺 value → SafetyError（错误信息带路径）
  - disable 新条目后 load() 立即生效；重复 disable 不新增重复项、只更新 why
  - enable 后 load() 不再返回该项，但条目仍保留（disabled=false）并记录 why
  - 写盘确定性：同状态两次写字节相同
  - 手工加的 _note 注释字段在 disable / enable 后仍在
  - 真实清单每条 disabled 都有非空 why
  - 端到端：plan.py --check 仍因未过闸门退出 1；task_lint.py 仍报 blocked 1

可直接运行：python maa-alas/tests/test_safety.py
"""

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parents[1]
REPO = MAA_ALAS.parent
if str(MAA_ALAS) not in sys.path:
    sys.path.insert(0, str(MAA_ALAS))

import safety  # noqa: E402


def _base_data():
    """一份最小但结构完整的清单（含一条 disabled=false 的条目）。"""
    return {
        "schema": 1,
        "_README": "测试清单",
        "_semantics": "disabled=true 即禁用",
        "_how_to_change": "safety.py disable/enable",
        "tokens": [
            {"value": "purchase", "disabled": True, "why": "购买会消耗货币",
             "source": "user", "since": "2026-11-13"},
        ],
        "pages": [
            {"value": "page_mail", "disabled": True, "why": "邮件是禁区落点",
             "source": "user", "since": "2026-11-13"},
        ],
        "tasks": [
            {"value": "TASK_MAIL_CLAIM_ALL", "disabled": True, "why": "邮件不要碰",
             "source": "user", "since": "2026-11-13"},
            {"value": "TASK_OK", "disabled": False, "why": "允许（保留以便日后恢复）",
             "source": "user", "since": "2026-11-14"},
        ],
    }


def _write(path, data):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def _run(*args, cwd):
    env = dict(os.environ, PYTHONIOENCODING="utf-8")
    return subprocess.run(
        [sys.executable] + [str(a) for a in args],
        cwd=str(cwd), capture_output=True, text=True,
        encoding="utf-8", errors="replace", env=env)


class SafetyTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)

    def path(self, name):
        return self.dir / name

    # 1. load 只返回 disabled=true ---------------------------------------
    def test_load_only_disabled(self):
        p = self.path("mix.json")
        _write(p, _base_data())
        s = safety.load(p)
        self.assertEqual(s.tokens, frozenset({"purchase"}))
        self.assertEqual(s.pages, frozenset({"page_mail"}))
        self.assertEqual(s.tasks, frozenset({"TASK_MAIL_CLAIM_ALL"}))
        # enabled 项不进集合，但仍在 all_entries
        self.assertNotIn("TASK_OK", s.tasks)
        self.assertIn(("tasks", "TASK_OK", False),
                      [(e["kind"], e["value"], e.get("disabled")) for e in s.all_entries()])

    # 2. fail-closed 四类 --------------------------------------------------
    def test_fail_closed_missing_file(self):
        p = self.path("missing.json")
        with self.assertRaises(safety.SafetyError) as ctx:
            safety.load(p)
        self.assertIn(str(p), str(ctx.exception))

    def test_fail_closed_schema(self):
        p = self.path("schema2.json")
        data = _base_data()
        data["schema"] = 2
        _write(p, data)
        with self.assertRaises(safety.SafetyError) as ctx:
            safety.load(p)
        self.assertIn(str(p), str(ctx.exception))
        self.assertIn("schema", str(ctx.exception))

    def test_fail_closed_bad_json(self):
        p = self.path("bad.json")
        p.write_text("{not json", encoding="utf-8")
        with self.assertRaises(safety.SafetyError) as ctx:
            safety.load(p)
        self.assertIn(str(p), str(ctx.exception))

    def test_fail_closed_entry_without_value(self):
        p = self.path("novalue.json")
        data = _base_data()
        data["tasks"].append({"disabled": True, "why": "缺 value"})
        _write(p, data)
        with self.assertRaises(safety.SafetyError) as ctx:
            safety.load(p)
        self.assertIn(str(p), str(ctx.exception))
        self.assertIn("value", str(ctx.exception))

    # 3. disable 生效 + 幂等 ----------------------------------------------
    def test_disable_new_then_update(self):
        p = self.path("edit.json")
        _write(p, _base_data())
        safety.set_entry(p, "tasks", "TASK_NEW", True, "新理由")
        s = safety.load(p)
        self.assertIn("TASK_NEW", s.tasks)
        self.assertEqual(s.reason_of("tasks", "TASK_NEW"), "新理由")

        safety.set_entry(p, "tasks", "TASK_NEW", True, "改过的理由")
        s2 = safety.load(p)
        self.assertEqual(s2.reason_of("tasks", "TASK_NEW"), "改过的理由")
        dup = [e for e in s2.all_entries()
               if e["kind"] == "tasks" and e["value"] == "TASK_NEW"]
        self.assertEqual(len(dup), 1)

    # 4. enable 保留条目但不再拦截 ----------------------------------------
    def test_enable_keeps_entry(self):
        p = self.path("enable.json")
        _write(p, _base_data())
        safety.set_entry(p, "tasks", "TASK_MAIL_CLAIM_ALL", False, "用户改口允许")
        s = safety.load(p)
        self.assertNotIn("TASK_MAIL_CLAIM_ALL", s.tasks)
        self.assertIsNone(s.reason_of("tasks", "TASK_MAIL_CLAIM_ALL"))
        entries = [e for e in s.all_entries()
                   if e["kind"] == "tasks" and e["value"] == "TASK_MAIL_CLAIM_ALL"]
        self.assertEqual(len(entries), 1)
        self.assertFalse(entries[0]["disabled"])
        self.assertEqual(entries[0]["why"], "用户改口允许")

    # 5. 写盘确定性 -------------------------------------------------------
    def test_deterministic_write(self):
        p1, p2 = self.path("det1.json"), self.path("det2.json")
        _write(p1, _base_data())
        _write(p2, _base_data())
        safety.set_entry(p1, "tokens", "sell", True, "会流失资源")
        safety.set_entry(p2, "tokens", "sell", True, "会流失资源")
        self.assertEqual(p1.read_bytes(), p2.read_bytes())
        # 同状态再写一次仍字节一致
        first = p1.read_bytes()
        safety.set_entry(p1, "tokens", "sell", True, "会流失资源")
        self.assertEqual(p1.read_bytes(), first)

    # 6. 注释字段保留 -----------------------------------------------------
    def test_manual_note_preserved(self):
        p = self.path("note.json")
        data = _base_data()
        data["tasks"][0]["_note"] = "手工加的注释别丢"
        data["tokens"][0]["_note"] = "token 注释"
        _write(p, data)
        safety.set_entry(p, "tokens", "sell", True, "新增禁用")
        safety.set_entry(p, "tasks", "TASK_MAIL_CLAIM_ALL", False, "放开")
        loaded = safety.load(p)
        notes = {e["value"]: e.get("_note") for e in loaded.all_entries()}
        self.assertEqual(notes.get("TASK_MAIL_CLAIM_ALL"), "手工加的注释别丢")
        self.assertEqual(notes.get("purchase"), "token 注释")

    # 7. 真实清单：每条 disabled 都有非空 why ------------------------------
    def test_real_config_why_nonempty(self):
        s = safety.load()
        self.assertEqual(s.tokens, frozenset({"purchase", "buy", "mail"}))
        self.assertEqual(s.pages, frozenset({"page_mail"}))
        self.assertEqual(s.tasks, frozenset({"TASK_MAIL_CLAIM_ALL"}))
        disabled = [e for e in s.all_entries() if e.get("disabled") is True]
        self.assertTrue(disabled)
        for entry in disabled:
            self.assertIsInstance(entry.get("why"), str, entry)
            self.assertTrue(entry["why"].strip(), entry)

    # 8. 端到端：判定结果与改动前一致 -------------------------------------
    def test_e2e_plan_check_still_gate_rejection(self):
        proc = _run(MAA_ALAS / "plan.py", "--plan",
                    "plans/pending/weekly_claim.json", "--check", cwd=REPO)
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 1, out)
        self.assertIn("未过闸门", out)
        self.assertIn("support=", out)
        # 退出原因是闸门，不是安全拦截（该计划不含 mail/purchase 等禁用词）
        self.assertNotIn("禁止词", out)

    def test_e2e_task_lint_blocked_one(self):
        proc = _run(MAA_ALAS / "task_lint.py", cwd=REPO)
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 0, out)
        self.assertIn("proposals 37 / 通过 36 / 失败 0 / blocked 1", out)


if __name__ == "__main__":
    unittest.main(verbosity=2)
