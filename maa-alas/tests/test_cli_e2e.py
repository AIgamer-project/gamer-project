#!/usr/bin/env python3
"""统一 CLI 的端到端测试：真实 subprocess 调用 maa-alas/cli.py（不连设备）。

固定 UTF-8 解码，避免 Windows 默认 GBK 在中文输出上崩溃。
"""
import os
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]  # maa-alas/tests -> 仓库根
CLI = ROOT / "maa-alas" / "cli.py"


def run_cli(*args, timeout=180):
    """在仓库根执行 cli.py；父/子进程都固定 UTF-8。"""
    env = dict(os.environ, PYTHONIOENCODING="utf-8")
    return subprocess.run(
        [sys.executable, str(CLI)] + list(args),
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=env,
        timeout=timeout,
    )


class CliE2ETest(unittest.TestCase):
    def test_status(self):
        """status 正常：退出 0，输出含 proposals / compiled / SHA256。"""
        proc = run_cli("status")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for token in ("proposals", "compiled", "SHA256"):
            self.assertIn(token, proc.stdout)
        self.assertNotIn("\ufffd", proc.stdout)

    def test_lint(self):
        """lint 正常：当前仓库退出 0（TASK_MAIL_CLAIM_ALL 为 BLOCKED expected）。"""
        proc = run_cli("lint")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_plan_check_daily_nav(self):
        """daily_nav 单计划：校验通过，退出 0。"""
        proc = run_cli("plan-check", "plans/daily_nav.json")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)

    def test_plan_check_weekly_claim_rejected(self):
        """pending 里的 weekly_claim：未过闸门，退出 1 且说明 support 不足。

        断言不写死具体 support 数字：证据会随真机领取累积（1 → 2 → 3），
        写死数字会让测试随证据变化而假红。这里只要求说明「未过闸门 + support」。
        """
        proc = run_cli("plan-check", "plans/pending/weekly_claim.json")
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        output = proc.stdout + proc.stderr
        self.assertIn("TASK_WEEKLY_CLAIM", output)
        self.assertIn("未过闸门", output)
        self.assertIn("support=", output)

    def test_compile_check(self):
        """compile --check：只校验不写盘，退出 0。"""
        proc = run_cli("compile-check")
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)
        self.assertIn("check only, not written", proc.stdout)

    def test_unknown_subcommand(self):
        """未知子命令：argparse 自身报错，退出 2。"""
        proc = run_cli("no-such-command")
        self.assertEqual(proc.returncode, 2)
        self.assertIn("invalid choice", proc.stderr)


if __name__ == "__main__":
    unittest.main(verbosity=2)
