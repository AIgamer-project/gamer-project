#!/usr/bin/env python3
"""PORT-A 语义对齐：python safety.py list --json 与 maa_safety list --json 条目集合比对。

PASS 判据是"条目集合一致"：按 (kind, value, disabled, why) 排序后逐条比较；
不做字节比对（两边 JSON 格式、字段顺序允许不同）。
"""
import json
import os
import subprocess
import sys
from pathlib import Path

MAA_MCP = Path(__file__).resolve().parent.parent
ROOT = MAA_MCP.parent
PY_SAFETY = ROOT / "maa-alas" / "safety.py"
CPP_EXE = MAA_MCP / "build" / "maa_safety.exe"


def normalise(raw: str):
    """JSON 文本 -> 排序后的 (kind, value, disabled, why) 元组列表。"""
    entries = json.loads(raw)
    rows = [
        (
            str(item.get("kind", "")),
            str(item.get("value", "")),
            bool(item.get("disabled")),
            str(item.get("why") or ""),
        )
        for item in entries
    ]
    rows.sort()
    return rows


def run_python():
    env = dict(os.environ, PYTHONIOENCODING="utf-8")
    return subprocess.run(
        [sys.executable, str(PY_SAFETY), "list", "--json"],
        cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8", env=env,
    )


def run_cpp():
    return subprocess.run(
        [str(CPP_EXE), "list", "--json"],
        cwd=str(ROOT), capture_output=True, text=True, encoding="utf-8",
    )


def main():
    if not CPP_EXE.exists():
        print("FAIL: 缺少 %s（请先编译 maa_safety.exe）" % CPP_EXE)
        return 1

    py = run_python()
    if py.returncode != 0:
        print("FAIL: python safety.py list --json 失败（code=%d）: %s"
              % (py.returncode, py.stderr))
        return 1

    cpp = run_cpp()
    if cpp.returncode != 0:
        print("FAIL: maa_safety list --json 失败（code=%d）: %s"
              % (cpp.returncode, cpp.stderr))
        return 1

    try:
        expected, actual = normalise(py.stdout), normalise(cpp.stdout)
    except (ValueError, TypeError) as exc:
        print("FAIL: JSON 解析失败: %s" % exc)
        return 1

    if expected != actual:
        print("FAIL: 条目集合不一致")
        print("  python only: %s" % [row for row in expected if row not in actual])
        print("  cpp    only: %s" % [row for row in actual if row not in expected])
        return 1

    print("PASS: %d 条安全清单条目语义一致（kind/value/disabled/why）" % len(expected))
    return 0


if __name__ == "__main__":
    sys.exit(main())
