# -*- coding: utf-8 -*-
"""框架级热插拔断言：同一个 server 进程内 load/unload MaaFramework.dll。

用 mock DLL（maa-mcp/tests/mock），不需要模拟器。
断言点：未挂载时 maa_* 不可见 → attach 后出现 → detach 后消失 → pid 不变 → 坏路径不留残状态。
"""
import json
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "agent"))
from agent_loop import McpStdio  # noqa: E402

CORE = str(ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe")
MOCK = str(ROOT / "maa-mcp" / "tests" / "mock")
ALWAYS = {"maa_attach_framework", "maa_detach_framework",
          "maa_list_adb_devices", "maa_list_emulators", "maa_list_windows", "maa_status"}

FAILED = []
COUNT = [0]


def check(name, cond, detail=""):
    COUNT[0] += 1
    if cond:
        print("PASS  %s" % name)
    else:
        print("FAIL  %s  %s" % (name, detail))
        FAILED.append(name)


def names(client):
    return {t["name"] for t in client.tools()}


def call(client, name, args=None):
    return client.call("tools/call", {"name": name, "arguments": args or {}})


def main():
    # 不给 framework-dir：discovery 找不到 DLL，服务器应以"无框架"模式启动（不再退出）
    client = McpStdio([CORE, "--framework-dir", str(ROOT / "no-such-framework")])
    pid = client.proc.pid
    try:
        client.initialize()
        n0 = names(client)
        check("无框架启动（不退出）", client.proc.poll() is None)
        check("未挂载：只剩管理/设备类工具", n0 == ALWAYS, str(sorted(n0)))
        check("未挂载：maa_page 不可见", "maa_page" not in n0)

        r = call(client, "maa_attach_framework", {"framework_dir": MOCK})
        body = json.loads(r["content"][0]["text"])
        check("attach 成功", body.get("attached") is True, str(body))

        n1 = names(client)
        check("挂载后 maa_* 出现", "maa_page" in n1 and len(n1) > len(n0), str(len(n1)))
        check("挂载后工具数 >= 34", len(n1) >= 34, str(len(n1)))

        # 重复 attach（先卸后挂）应幂等，不崩
        call(client, "maa_attach_framework", {"framework_dir": MOCK})
        n2 = names(client)
        check("重复 attach 幂等", n2 == n1, "%d vs %d" % (len(n2), len(n1)))

        r = call(client, "maa_detach_framework")
        body = json.loads(r["content"][0]["text"])
        check("detach 成功", body.get("attached") is False, str(body))
        n3 = names(client)
        check("卸载后回到最小集", n3 == ALWAYS, str(sorted(n3)))

        # 坏路径：必须报错且保持未挂载（MCP 用 isError 表达业务错误，不是 JSON-RPC error）
        r = call(client, "maa_attach_framework", {"framework_dir": str(ROOT / "no-such-framework")})
        text = (r.get("content") or [{}])[0].get("text", "")
        check("坏路径 attach 报错", bool(r.get("isError")) and "attach failed" in text, text[:120])
        n4 = names(client)
        check("坏路径后仍未挂载", n4 == ALWAYS, str(sorted(n4)))

        # 再挂一次，证明可反复
        call(client, "maa_attach_framework", {"framework_dir": MOCK})
        n5 = names(client)
        check("可再次挂载", "maa_page" in n5)
        check("服务器进程 pid 不变（热插拔而非重启）", client.proc.pid == pid)
        check("服务器仍存活", client.proc.poll() is None)
    finally:
        client.close()

    print("framework_hotplug_test: %s  (%d checks)"
          % ("PASS" if not FAILED else "FAIL", COUNT[0]))
    return 0 if not FAILED else 1


if __name__ == "__main__":
    sys.exit(main())
