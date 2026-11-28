#!/usr/bin/env python3
"""PORT-B 一致性校验：maa_report --compare 必须与 Python 生成器结果相等。

跑法（仓库根）：
  python maa-mcp/tests/port_parity_report.py

退出码：
  0  coverage/usage 两边都 match=true
  1  至少一边 match=false（算法漂移，stdout 有差异明细）
  2  maa_report.exe 不存在（先按任务给定的 g++ 命令编译）
"""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]          # tests/ -> maa-mcp/ -> repo root
EXE = ROOT / "maa-mcp" / "build" / "maa_report.exe"
SUBCOMMANDS = ("coverage", "usage")


def run(subcommand):
    """跑一条 --compare，原样回显输出，返回 (returncode, stdout)。"""
    cmd = [str(EXE), subcommand, "--compare"]
    print("$", " ".join(cmd))
    result = subprocess.run(
        cmd,
        cwd=str(ROOT),
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    text = result.stdout or ""
    print(text.rstrip())
    print("-" * 60)
    return result.returncode, text


def main():
    if not EXE.exists():
        print("maa_report.exe 缺失：%s" % EXE, file=sys.stderr)
        print("先编译： g++ -std=c++20 -O2 -I maa-mcp/include "
              "maa-mcp/src/report_cli.cpp -o maa-mcp/build/maa_report.exe",
              file=sys.stderr)
        return 2

    all_ok = True
    for subcommand in SUBCOMMANDS:
        code, output = run(subcommand)
        matched = code == 0 and "match=true" in output
        print("%s: %s (exit=%d)" % (subcommand, "PASS" if matched else "FAIL", code))
        if not matched:
            all_ok = False
    return 0 if all_ok else 1


if __name__ == "__main__":
    sys.exit(main())
