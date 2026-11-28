#!/usr/bin/env python3
"""派发 agent 的统一封装（PowerShell 传参坑的绕法）。

背景：把长 prompt 直接作为 PowerShell 参数传给 codebuddy，含双引号时会被
PowerShell 拆成多个 argv，CLI 报 "unknown option '--task'"。所以这里：
  1) 读 prompt 文件（UTF-8，不转义、不改写）；
  2) 用 subprocess.Popen(argv 列表) 起进程 —— 完全绕过 shell 解析；
  3) stdout/stderr 落盘。

用法：
    python tools/dispatch_agent.py --prompt <file> --model hy4flash-free --log <file>
    python tools/dispatch_agent.py --prompt <file> --model hy3 --session cb-xxx
    python tools/dispatch_agent.py --prompt <file> --dry-run      # 只打印命令，不执行
"""

import argparse
import shutil
import subprocess
import sys
from pathlib import Path

CODEBUDDY = Path(
    r"C:\Users\frostnova\AppData\Local\npm-cache\_npx\d90a5fd6de7e89a0"
    r"\node_modules\@tencent-ai\codebuddy-code\bin\codebuddy"
)

DEFAULT_MODEL = "hy4flash-free"   # 免费档；收费的 hy4flash 一律不用
ALLOWED_MODELS = {
    "hy4flash-free", "hy3", "hy4std", "deepseek-v4.1-flash",
}


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--prompt", required=True, help="prompt 文件路径（UTF-8）")
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--session", default="", help="session id（空则由 CLI 生成）")
    ap.add_argument("--log", default="", help="stdout+stderr 落盘路径")
    ap.add_argument("--permission-mode", default="acceptEdits")
    ap.add_argument("--dry-run", action="store_true")
    ns = ap.parse_args()

    prompt_path = Path(ns.prompt)
    if not prompt_path.is_file():
        print("dispatch: prompt file not found: %s" % prompt_path, file=sys.stderr)
        return 2
    prompt = prompt_path.read_text(encoding="utf-8")

    if ns.model not in ALLOWED_MODELS:
        print("dispatch: model %r not in allowlist %s" % (ns.model, sorted(ALLOWED_MODELS)),
              file=sys.stderr)
        return 2

    argv = [shutil.which("node") or "node", str(CODEBUDDY),
            "-p", "--model", ns.model, "-y",
            "--permission-mode", ns.permission_mode]
    if ns.session:
        argv += ["--session-id", ns.session]
    argv.append(prompt)   # 单个 argv 元素：不做任何 shell 转义

    if ns.dry_run:
        print("argv[0..n-1]:", argv[:-1])
        print("prompt bytes:", len(prompt.encode("utf-8")))
        return 0

    print("dispatch: model=%s prompt=%s (%d chars) log=%s" % (
        ns.model, prompt_path.name, len(prompt), ns.log or "(stdout)"))
    if ns.log:
        log_path = Path(ns.log)
        log_path.parent.mkdir(parents=True, exist_ok=True)
        with log_path.open("w", encoding="utf-8", errors="replace") as f:
            proc = subprocess.Popen(argv, stdout=f, stderr=subprocess.STDOUT)
            return proc.wait()
    return subprocess.Popen(argv).wait()


if __name__ == "__main__":
    sys.exit(main())
