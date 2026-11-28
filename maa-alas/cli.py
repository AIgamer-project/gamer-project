#!/usr/bin/env python3
"""maa-alas 统一 CLI：只做参数转发，不重复实现校验逻辑（只读，不连设备）。

用法：
  python maa-alas/cli.py status [--json|--check|...]
  python maa-alas/cli.py lint [额外参数]
  python maa-alas/cli.py plan-check PATH [--plan-set]
  python maa-alas/cli.py compile-check [额外参数]
  python maa-alas/cli.py usage [--check|--top N|--json]   # 转发 usage.py（高频用法速查）
  python maa-alas/cli.py watch-note

退出码：子进程成功 0 / 子进程失败 1 / 自身参数错误 2。
"""
import argparse
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]  # 仓库根，子进程固定在此目录执行
MAA_ALAS = ROOT / "maa-alas"

WATCH_NOTE = """maa_watch 简短用法（MCP 工具，本 CLI 不执行，仅提示）：
  op=start   启动后台看守：plan=<计划 id> 或 task=<任务 id>（二选一）
  op=status  查看当前/指定 watch 的进度与下一次尝试时间
  op=stop    停止 watch（后台线程会 join）
  op=list    列出所有 watch
  可选参数：
    interval_ms  重试间隔，默认 300000（5 分钟），下限 100
    deadline_ms  最长等待，默认 21600000（6 小时）
    stop_on      claimed / reached / empty / any_success（默认 any_success）
    dry_run      true 时只做一次空尝试后停止，不碰设备
  命中 stop_on 或到达 deadline 自动停止；同一时刻只允许一个 watch。
"""


def _forward(script, args):
    """用当前解释器执行目标脚本，透传 stdout/stderr，并归一退出码。"""
    cmd = [sys.executable, str(script)] + list(args)  # 用 sys.executable 保证与当前解释器一致
    completed = subprocess.run(cmd, cwd=str(ROOT))  # cwd 固定仓库根；输出直接继承，原样打印
    return 0 if completed.returncode == 0 else 1  # 子进程非 0 统一映射为 1


def _print_watch_note():
    """watch-note：不执行脚本，只打印 maa_watch 用法。"""
    print(WATCH_NOTE.rstrip())
    return 0


def _plan_check(ns, extra):
    """plan-check：转发 plan.py --plan PATH --check，按需追加 --plan-set。"""
    args = ["--plan", ns.path, "--check"]
    if ns.plan_set:  # 带 --plan-set 时原样追加
        args.append("--plan-set")
    args.extend(extra)  # 其余参数继续透传
    return _forward(MAA_ALAS / "plan.py", args)


def _usage(ns, extra):
    """usage：转发 usage.py；显式透传 --check，其余参数（--top/--json/build）走 extra。"""
    args = list(extra)
    if ns.check:  # --check 透传给 usage.py（退出码表示产物是否最新）
        args.append("--check")
    return _forward(MAA_ALAS / "usage.py", args)


def build_parser():
    parser = argparse.ArgumentParser(prog="cli.py", description="maa-alas 统一入口（只读校验转发）")
    sub = parser.add_subparsers(dest="command", required=True, metavar="<subcommand>")

    status = sub.add_parser("status", help="转发 project_status.py（参数原样透传）")
    status.set_defaults(handler=lambda ns, extra: _forward(MAA_ALAS / "project_status.py", extra))

    lint = sub.add_parser("lint", help="转发 task_lint.py --check")
    lint.set_defaults(handler=lambda ns, extra: _forward(
        MAA_ALAS / "task_lint.py", ["--check"] + list(extra)))

    plan_check = sub.add_parser("plan-check", help="转发 plan.py --plan PATH --check")
    plan_check.add_argument("path", help="plan 文件或目录")
    plan_check.add_argument("--plan-set", action="store_true", dest="plan_set",
                            help="按 {\"plans\": [...]} 多计划容器解析")
    plan_check.set_defaults(handler=_plan_check)

    compile_check = sub.add_parser("compile-check", help="转发 compile.py --check")
    compile_check.set_defaults(handler=lambda ns, extra: _forward(
        MAA_ALAS / "compile.py", ["--check"] + list(extra)))

    usage_cmd = sub.add_parser("usage", help="转发 usage.py（高频用法速查数据文件）")
    usage_cmd.add_argument("--check", action="store_true",
                           help="只校验不写盘（透传 usage.py --check）")
    usage_cmd.set_defaults(handler=_usage)

    watch = sub.add_parser("watch-note", help="打印 maa_watch 简短用法")
    watch.set_defaults(handler=lambda ns, extra: _print_watch_note())
    return parser


def main(argv=None):
    parser = build_parser()
    # parse_known_args：本 CLI 未声明的参数交给被转发的脚本自行解析
    ns, extra = parser.parse_known_args(argv)
    return ns.handler(ns, extra)


if __name__ == "__main__":
    sys.exit(main())
