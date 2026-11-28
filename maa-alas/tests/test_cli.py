#!/usr/bin/env python3
"""cli.py 单测：正常转发 / lint 失败传播 / 未知子命令。

可直接运行：python maa-alas/tests/test_cli.py
也可被 pytest 收集。
"""
import os
import subprocess
import sys
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
MAA_ALAS = HERE.parent
sys.path.insert(0, str(MAA_ALAS))  # 直接运行本文件时也能 import cli

import cli  # noqa: E402

CLI = MAA_ALAS / "cli.py"


class CliTest(unittest.TestCase):
    def test_status_ok_with_output(self):
        """status 正常转发：退出码 0 且有状态输出。"""
        # Windows 默认用 GBK 解码管道；显式固定 UTF-8，避免中文输出触发 UnicodeDecodeError。
        env = dict(os.environ, PYTHONIOENCODING="utf-8")
        proc = subprocess.run([sys.executable, str(CLI), "status"],
                              capture_output=True, text=True,
                              encoding="utf-8", errors="replace", env=env)
        self.assertEqual(proc.returncode, 0)
        self.assertTrue(proc.stdout.strip())

    def test_lint_failure_propagates(self):
        """子进程返回 1 时，main 返回 1（mock，不触碰真实 proposals）。"""
        with mock.patch.object(cli.subprocess, "run") as fake_run:
            fake_run.return_value = mock.Mock(returncode=1)  # 模拟 lint 失败
            self.assertEqual(cli.main(["lint"]), 1)

    def test_unknown_subcommand_exits_2(self):
        """未知子命令由 argparse 以退出码 2 结束。"""
        with self.assertRaises(SystemExit) as ctx:
            cli.main(["no-such-command"])
        self.assertEqual(ctx.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
