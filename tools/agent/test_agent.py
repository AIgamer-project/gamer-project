# -*- coding: utf-8 -*-
"""智能体 ↔ 核心 的 device-free 断言。

1) 核心在线（mock MaaFramework.dll）：initialize + tools/list 能拿到 34 个工具；
2) 核心不在线：agent 必须降级（degraded/core_offline），不能崩、不能瞎点。
"""
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
AGENT = ROOT / "tools" / "agent" / "agent_loop.py"
MOCK = "maa-mcp/tests/mock"

FAILED = []
COUNT = [0]


def check(name, cond, detail=""):
    COUNT[0] += 1
    if cond:
        print("PASS  %s" % name)
    else:
        print("FAIL  %s  %s" % (name, detail))
        FAILED.append(name)


def run(*args):
    proc = subprocess.run([sys.executable, str(AGENT)] + list(args), cwd=str(ROOT),
                          capture_output=True, text=True, encoding="utf-8",
                          errors="replace", timeout=120)
    line = next((l for l in proc.stdout.splitlines() if l.startswith("RESULT ")), "")
    return proc.returncode, (json.loads(line[7:]) if line else None), proc.stdout + proc.stderr


def main():
    rc, out, log = run("--framework-dir", MOCK)
    check("核心在线：握手成功", rc == 0 and out and out["ok"], log[-300:])
    check("核心在线：34 个工具", out and out.get("tools") == 34, str(out)[:200])
    check("核心在线：有 serverInfo", out and (out.get("server") or {}).get("name") == "maa-mcp-server",
          str(out)[:200])

    rc, out, log = run("--framework-dir", "definitely-not-here")
    check("核心离线：降级不崩", out is not None and out.get("degraded") is True, log[-300:])
    check("核心离线：退出码=3", rc == 3, str(rc))
    check("核心离线：给出原因", bool(out and out.get("core_stderr")), str(out)[:200])

    print("agent_test: %s  (%d checks)" % ("PASS" if not FAILED else "FAIL", COUNT[0]))
    return 0 if not FAILED else 1


if __name__ == "__main__":
    sys.exit(main())
