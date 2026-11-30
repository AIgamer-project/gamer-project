# -*- coding: utf-8 -*-
"""独立智能体模块：只通过 MCP 与 C++ 核心说话，不链接、不 import 核心代码。

当前形态是最小可验证骨架：
  1) 起核心（stdio MCP）→ initialize → tools/list，拿到能力清单；
  2) `--observe` 走一次只读工具（maa_page），证明"观察"这一步闭环；
策略/规划留给 LangGraph（依赖已在 .venv-orchestrator 里：langgraph 1.2 / mcp 1.30）。
"""
import argparse
import json
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


class McpStdio:
    """极简 MCP stdio 客户端：一行一个 JSON-RPC 帧（content-length 头也兼容）。"""

    def __init__(self, argv):
        self.proc = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                     stderr=subprocess.PIPE, bufsize=0)
        self._id = 0
        self.server_info = None

    def _write(self, obj):
        data = json.dumps(obj, ensure_ascii=False).encode("utf-8")
        self.proc.stdin.write(data + b"\n")
        self.proc.stdin.flush()

    def _read(self):
        line = self.proc.stdout.readline()
        if not line:
            return None
        try:
            return json.loads(line.decode("utf-8", "replace"))
        except ValueError:
            return None

    def call(self, method, params=None, timeout=None):
        self._id += 1
        rid = self._id
        self._write({"jsonrpc": "2.0", "id": rid, "method": method, "params": params or {}})
        msg = self._read()
        if msg is None:
            raise RuntimeError("core 无响应：%s" % method)
        if msg.get("error"):
            raise RuntimeError("core 报错：%s" % json.dumps(msg["error"], ensure_ascii=False))
        return msg.get("result") or {}

    def initialize(self):
        res = self.call("initialize", {"protocolVersion": "2024-11-05",
                                       "clientInfo": {"name": "maa-agent", "version": "0.1.0"},
                                       "capabilities": {}})
        self.server_info = res.get("serverInfo")
        self._write({"jsonrpc": "2.0", "method": "notifications/initialized", "params": {}})
        return res

    def tools(self):
        out = []
        cursor = None
        while True:
            res = self.call("tools/list", {"cursor": cursor} if cursor else {})
            out.extend(res.get("tools") or [])
            cursor = res.get("nextCursor")
            if not cursor:
                return out

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        try:
            self.proc.terminate()
        except Exception:
            pass


def core_argv(args):
    exe = os.path.join(ROOT, "maa-mcp", "build", "maa_mcp_server.exe")
    argv = [exe]
    if args.framework_dir:
        argv += ["--framework-dir", args.framework_dir]
    if args.resource:
        argv += ["--resource", args.resource]
    return argv


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--framework-dir", default=r"runtime\bin")
    ap.add_argument("--resource", default="")
    ap.add_argument("--observe", action="store_true", help="调用一次只读 maa_page")
    ns = ap.parse_args()

    client = McpStdio(core_argv(ns))
    try:
        init = client.initialize()
        info = init.get("serverInfo") or {}
        tools = client.tools()
        print("RESULT " + json.dumps({
            "ok": True, "server": info, "tools": len(tools),
            "tool_names": sorted(t["name"] for t in tools)[:8],
        }, ensure_ascii=False))
        if ns.observe:
            res = client.call("tools/call", {"name": "maa_page", "arguments": {}})
            print("OBSERVE " + json.dumps(res, ensure_ascii=False)[:400])
    except Exception as exc:
        # 核心是可拆的：不在线就降级，而不是崩掉
        msg = str(exc)
        stderr = b""
        try:
            stderr = client.proc.stderr.read() if client.proc.stderr else b""
        except Exception:
            pass
        first = (stderr.decode("utf-8", "replace").strip().splitlines() or [""])[0]
        print("RESULT " + json.dumps({
            "ok": False, "degraded": True, "core_offline": True,
            "error": msg, "core_stderr": first[:200],
        }, ensure_ascii=False))
        return 3
    finally:
        client.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
