# -*- coding: utf-8 -*-
"""core_hub：一个长期存活的 MCP 服务器，管理 0..1 个"执行核心"，支持热插拔。

对 agent 来说它只有三个管理层工具 + 代理的 maa_* 工具：
  core_status   看当前挂了哪个核心、能力集、进程 pid
  core_attach   {provider: "maa-core"} 或 {exe, args} —— 挂上（会完成 MCP 握手）
  core_detach   卸载（关闭子进程，maa_* 工具随即从 tools/list 消失）

热插拔语义：hub 自己从不重启；核心进程随时可换、可无。
"""
import argparse
import json
import os
import subprocess
import sys
import threading

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "agent"))
from agent_loop import McpStdio  # noqa: E402

MGMT_TOOLS = [
    {"name": "core_status", "description": "查看当前挂载的执行核心（provider/pid/工具数）",
     "inputSchema": {"type": "object", "properties": {}}},
    {"name": "core_attach", "description": "挂载执行核心（热插拔）",
     "inputSchema": {"type": "object", "properties": {
         "provider": {"type": "string"},
         "exe": {"type": "string"}, "args": {"type": "array", "items": {"type": "string"}}}}},
    {"name": "core_detach", "description": "卸载执行核心（maa_* 工具随即消失）",
     "inputSchema": {"type": "object", "properties": {}}},
]


def load_providers():
    path = os.path.join(ROOT, "tools", "providers", "providers.json")
    with open(path, encoding="utf-8") as fp:
        return {p["id"]: p for p in json.load(fp)["providers"]}


class Hub:
    def __init__(self):
        self.core = None              # McpStdio
        self.core_id = None
        self.core_tools = []
        self.providers = load_providers()

    # ---- 热插拔 ----
    def attach(self, provider=None, exe=None, args=None):
        self.detach()
        if provider and provider in self.providers:
            p = self.providers[provider]
            exe = os.path.join(ROOT, p["exec"][0])
            args = list(p["exec"][1:]) + list(args or [])
            self.core_id = provider
        if not exe:
            return False, "必须给 provider 或 exe"
        if not os.path.isabs(exe):
            exe = os.path.join(ROOT, exe)
        argv = [exe] + list(args or [])
        try:
            self.core = McpStdio(argv)
            self.core.initialize()
            self.core_tools = self.core.tools()
        except Exception as exc:
            self.detach()
            return False, "attach 失败：%s" % exc
        return True, {"core": self.core_id, "pid": self.core.proc.pid,
                      "tools": len(self.core_tools)}

    def detach(self):
        if self.core is not None:
            try:
                self.core.close()
            except Exception:
                pass
            try:
                self.core.proc.wait(timeout=5)
            except Exception:
                pass
        self.core, self.core_tools, self.core_id = None, [], None
        return True, {"core": None, "tools": 0}

    def status(self):
        return {"core": self.core_id,
                "pid": getattr(self.core.proc, "pid", None) if self.core else None,
                "tools": len(self.core_tools),
                "tool_names": [t["name"] for t in self.core_tools][:6]}


def serve():
    hub = Hub()
    server = {"name": "core-hub", "version": "0.1.0"}

    def reply(obj):
        sys.stdout.write(json.dumps(obj, ensure_ascii=False) + "\n")
        sys.stdout.flush()

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except ValueError:
            continue
        rid, method, params = req.get("id"), req.get("method"), req.get("params") or {}
        if method == "initialize":
            reply({"jsonrpc": "2.0", "id": rid, "result": {
                "protocolVersion": params.get("protocolVersion", "2024-11-05"),
                "serverInfo": server, "capabilities": {"tools": {"listChanged": True}}}})
        elif method in ("notifications/initialized", "notifications/cancelled"):
            continue
        elif method == "tools/list":
            reply({"jsonrpc": "2.0", "id": rid, "result": {
                "tools": MGMT_TOOLS + (hub.core_tools or [])}})
        elif method == "tools/call":
            name = params.get("name")
            a = params.get("arguments") or {}
            if name == "core_status":
                res = hub.status()
            elif name == "core_attach":
                ok, res = hub.attach(a.get("provider"), a.get("exe"), a.get("args"))
                if not ok:
                    reply({"jsonrpc": "2.0", "id": rid, "error": {"code": -32000, "message": res}})
                    continue
            elif name == "core_detach":
                ok, res = hub.detach()
            else:
                if hub.core is None:
                    reply({"jsonrpc": "2.0", "id": rid,
                           "error": {"code": -32000, "message": "核心未挂载：先 core_attach"}})
                    continue
                try:
                    res = hub.core.call("tools/call", {"name": name, "arguments": a})
                except Exception as exc:
                    reply({"jsonrpc": "2.0", "id": rid, "error": {"code": -32000, "message": str(exc)}})
                    continue
            reply({"jsonrpc": "2.0", "id": rid, "result": {
                "content": [{"type": "text", "text": json.dumps(res, ensure_ascii=False)}]}})
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--serve", action="store_true", help="以 MCP stdio 服务器运行（默认）")
    ap.add_argument("--attach", action="store_true", help="命令行：挂载核心并打印结果")
    ap.add_argument("--provider", default="maa-core")
    ap.add_argument("--detach", action="store_true")
    ns = ap.parse_args()
    hub = Hub()
    if ns.attach:
        ok, res = hub.attach(provider=ns.provider)
        print(json.dumps({"ok": ok, "result": res}, ensure_ascii=False, indent=2))
        hub.detach()
        return 0 if ok else 1
    if ns.detach:
        print(json.dumps(hub.detach()[1], ensure_ascii=False))
        return 0
    return serve()


if __name__ == "__main__":
    sys.exit(main())
