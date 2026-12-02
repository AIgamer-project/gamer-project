# -*- coding: utf-8 -*-
"""热插拔断言：hub 不重启，核心可以挂上/卸下/再挂上。

用 mock MaaFramework.dll（maa-mcp/tests/mock），不需要模拟器。
"""
import json
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "agent"))
from agent_loop import McpStdio  # noqa: E402

HUB = ROOT / "tools" / "agent" / "core_hub.py"
CORE = str(ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe")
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


def tool_names(client):
    return [t["name"] for t in client.tools()]


def main():
    hub = McpStdio([sys.executable, str(HUB), "--serve"])
    hub_pid = hub.proc.pid
    try:
        hub.initialize()
        names = tool_names(hub)
        check("初始无核心：只有 3 个管理工具",
              names == ["core_status", "core_attach", "core_detach"], str(names))

        res = hub.call("tools/call", {"name": "core_attach",
                                      "arguments": {"exe": CORE, "args": ["--framework-dir", MOCK]}})
        body = json.loads(res["content"][0]["text"])
        check("挂载成功", body.get("tools") == 34, str(body))

        names = tool_names(hub)
        check("挂载后 maa_* 出现", len(names) == 37 and "maa_page" in names, str(len(names)))

        res = hub.call("tools/call", {"name": "core_status", "arguments": {}})
        status = json.loads(res["content"][0]["text"])
        check("status 报核心", status.get("core") is not None or status.get("pid"), str(status))

        hub.call("tools/call", {"name": "core_detach", "arguments": {}})
        names = tool_names(hub)
        check("卸载后 maa_* 消失", names == ["core_status", "core_attach", "core_detach"], str(len(names)))

        # 卸载状态下调 maa_* 必须被拒
        try:
            hub.call("tools/call", {"name": "maa_page", "arguments": {}})
            refused = False
        except RuntimeError as exc:
            refused = "核心未挂载" in str(exc)
        check("卸载后调用被拒", refused)

        # 再挂一次：hub 进程 pid 不变 == 热插拔而非重启
        res = hub.call("tools/call", {"name": "core_attach",
                                      "arguments": {"exe": CORE, "args": ["--framework-dir", MOCK]}})
        body = json.loads(res["content"][0]["text"])
        check("重新挂载成功", body.get("tools") == 34, str(body))
        check("hub 进程未重启", hub.proc.pid == hub_pid, "pid=%s" % hub.proc.pid)
        check("hub 仍存活", hub.proc.poll() is None)
    finally:
        hub.close()

    print("hotplug_test: %s  (%d checks)" % ("PASS" if not FAILED else "FAIL", COUNT[0]))
    return 0 if not FAILED else 1


if __name__ == "__main__":
    sys.exit(main())
