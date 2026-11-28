#!/usr/bin/env python3
"""M21-T2：验证 maa-alas/plan.py 与 C++ plan_schema 校验器判定一致。

对 maa-alas/tests/fixtures/plans/ 下每个 fixture 分别执行：
  python maa-alas/plan.py --plan <file> --check
  maa-mcp/build/plan_schema_test.exe --validate <file>
断言两者“接受/拒绝”一致；拒绝时两边都必须给出非空原因。

直接运行：python maa-alas/tests/test_plan_parity.py
也可被 pytest 收集。
"""

import os
import subprocess
import sys
from pathlib import Path

# 仓库根 = maa-alas/tests/ 往上两级。
ROOT = Path(__file__).resolve().parents[2]
FIXTURES = ROOT / "maa-alas" / "tests" / "fixtures" / "plans"
PLAN_PY = ROOT / "maa-alas" / "plan.py"
CPP_EXE = ROOT / "maa-mcp" / "build" / "plan_schema_test.exe"

# 每个 fixture 的预期判定，避免“两边都错成接受”也蒙混过关。
EXPECTED = {
    "plan_valid_v1.json": True,
    "plan_valid_v2.json": True,
    "plan_forbidden_token.json": False,
    "plan_unknown_key.json": False,
    "plan_uncompiled_task.json": False,
    "plan_bad_outcome.json": False,
}

# 统一子进程编码，避免 Windows 控制台代码页把中文原因解码成乱码。
_ENV = dict(os.environ, PYTHONIOENCODING="utf-8", PYTHONUTF8="1")


def _run(cmd):
    return subprocess.run(
        cmd,
        cwd=str(ROOT),
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        env=_ENV,
    )


def _cpp_reason(stdout):
    """从 C++ 输出中提取 rejected: 之后的原因。"""
    for line in stdout.splitlines():
        text = line.strip()
        if text.startswith("rejected:"):
            return text[len("rejected:"):].strip()
    return ""


def _plan_py_reason(stdout):
    """从 plan.py 输出中提取拒绝原因（形如 '拒绝 <name> <reason>' 或 '拒绝: <reason>'）。"""
    for line in stdout.splitlines():
        text = line.strip()
        if text.startswith("拒绝:"):
            return text[len("拒绝:"):].strip()
        if text.startswith("拒绝"):
            return text[len("拒绝"):].strip()
    return ""


def _verdict(result, label):
    """退出码 0=接受，1=拒绝；其他退出码视为工具错误。"""
    if result.returncode == 0:
        return True, ""
    if result.returncode == 1:
        return False, ""
    raise AssertionError(
        "%s 退出码异常 %d（stderr: %s）" % (label, result.returncode, result.stderr.strip())
    )


def check_fixture(path):
    """校验单个 fixture，返回人类可读的判定结果；不一致时抛 AssertionError。"""
    if not CPP_EXE.is_file():
        raise AssertionError(
            "缺少 C++ 校验器: %s（请先运行 maa-mcp/scripts/build.ps1）" % CPP_EXE
        )

    py_result = _run([sys.executable, str(PLAN_PY), "--plan", str(path), "--check"])
    cpp_result = _run([str(CPP_EXE), "--validate", str(path)])

    py_ok, _ = _verdict(py_result, "plan.py")
    cpp_ok, _ = _verdict(cpp_result, "plan_schema_test")

    # 核心断言：两边接受/拒绝判定必须一致。
    if py_ok != cpp_ok:
        raise AssertionError(
            "判定不一致：plan.py=%s cpp=%s（plan.py: %s | cpp: %s）"
            % (
                "accepted" if py_ok else "rejected",
                "accepted" if cpp_ok else "rejected",
                py_result.stdout.strip() or py_result.stderr.strip(),
                cpp_result.stdout.strip() or cpp_result.stderr.strip(),
            )
        )

    expected = EXPECTED.get(path.name)
    if expected is not None and py_ok != expected:
        raise AssertionError(
            "判定与预期不符：期望 %s，实际 %s"
            % ("accepted" if expected else "rejected", "accepted" if py_ok else "rejected")
        )

    if not py_ok:
        py_reason = _plan_py_reason(py_result.stdout)
        cpp_reason = _cpp_reason(cpp_result.stdout)
        # 拒绝时两边都必须有非空原因，防止空成功/空失败。
        if not py_reason:
            raise AssertionError("plan.py 拒绝但未给出原因: %r" % py_result.stdout)
        if not cpp_reason:
            raise AssertionError("C++ 拒绝但未给出原因: %r" % cpp_result.stdout)
        return "rejected | plan.py: %s | cpp: %s" % (py_reason, cpp_reason)

    return "accepted"


def _fixture_files():
    if not FIXTURES.is_dir():
        raise AssertionError("fixture 目录不存在: %s" % FIXTURES)
    files = sorted(FIXTURES.glob("*.json"))
    if not files:
        raise AssertionError("fixture 目录为空: %s" % FIXTURES)
    return files


def test_plan_parity():
    """pytest 入口：逐个 fixture 校验判定一致性。"""
    for path in _fixture_files():
        check_fixture(path)


def main():
    try:
        files = _fixture_files()
    except AssertionError as exc:
        print("FAIL: %s" % exc)
        return 2

    failures = 0
    for path in files:
        try:
            verdict = check_fixture(path)
        except AssertionError as exc:
            failures += 1
            print("FAIL %s: %s" % (path.name, exc))
        else:
            print("PASS %s: %s" % (path.name, verdict))

    print("plan parity: %d passed, %d failed" % (len(files) - failures, failures))
    return 0 if failures == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
