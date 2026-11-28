#!/usr/bin/env python3
"""JIT 常驻内存曲线测量：逐个工具调用采样 server 进程 RSS（不连设备）。

用途：回答「把全局 JSON 加载进内存后的内存消耗曲线」——按调用顺序记录
每次 tools/call 前后 server 进程的 RSS，标出哪一步把哪张表读进内存。

用法：
    python maa-mcp/tests/jit_mem_curve.py
    python maa-mcp/tests/jit_mem_curve.py --json

退出码：0 全部成功；1 某步失败；2 缺 exe / psutil。
约束：只用 mock MaaFramework（无设备），只读文件，不写仓库。
"""

import argparse
import json
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
MOCK = ROOT / "maa-mcp" / "tests" / "mock"

try:
    import psutil
except ImportError:  # pragma: no cover
    print("jit_mem_curve: SKIP - psutil not installed", file=sys.stderr)
    raise SystemExit(2)


class Server:
    """最小 stdio MCP 客户端；记录子进程句柄以便采样 RSS。"""

    def __init__(self):
        args = [str(EXE), "--framework-dir", str(MOCK), "--transport", "stdio"]
        self.proc = subprocess.Popen(
            args, cwd=str(ROOT),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace", bufsize=1,
        )
        self.ps = psutil.Process(self.proc.pid)
        self.seq = 0
        self._request("initialize", {
            "protocolVersion": "2024-11-05",
            "capabilities": {},
            "clientInfo": {"name": "jit_mem_curve", "version": "1"},
        })
        self._notify("notifications/initialized")

    def _notify(self, method):
        self.proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method}) + "\n")
        self.proc.stdin.flush()

    def _request(self, method, params):
        self.seq += 1
        msg = {"jsonrpc": "2.0", "id": self.seq, "method": method, "params": params}
        self.proc.stdin.write(json.dumps(msg) + "\n")
        self.proc.stdin.flush()
        while True:
            line = self.proc.stdout.readline()
            if not line:
                raise SystemExit("server closed")
            line = line.strip()
            if not line:
                continue
            try:
                reply = json.loads(line)
            except json.JSONDecodeError:
                continue
            if reply.get("id") != self.seq:
                continue
            if "error" in reply:
                raise SystemExit("rpc error: %s" % reply["error"])
            return reply.get("result", {})

    def tool(self, name, arguments):
        result = self._request("tools/call", {"name": name, "arguments": arguments})
        for part in result.get("content", []):
            if part.get("type") == "text":
                try:
                    return json.loads(part["text"])
                except json.JSONDecodeError:
                    return {"raw": part["text"]}
        return {}

    def rss_mb(self):
        return self.ps.memory_info().rss / (1024.0 * 1024.0)

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        try:
            self.proc.wait(timeout=20)
        except Exception:
            self.proc.kill()


def steps():
    """按「会把哪张表读进内存」排序的调用序列。"""
    return [
        ("baseline", None, None),
        ("maa_cache_stats#0", "maa_cache", {"op": "stats"}),
        ("task_dry_run#1", "maa_task", {"id": "TASK_DOCK_OPEN", "dry_run": True}),
        ("task_dry_run#2", "maa_task", {"id": "TASK_DOCK_OPEN", "dry_run": True}),
        ("usage#1", "maa_usage", {"top": 5}),
        ("usage#2", "maa_usage", {"top": 5}),
        ("route#1", "maa_route", {"from": "page_main_white", "to": "page_mission"}),
        ("route#2", "maa_route", {"from": "page_main_white", "to": "page_mission"}),
        ("cache_stats#1", "maa_cache", {"op": "stats"}),
        ("cache_clear", "maa_cache", {"op": "clear"}),
        ("cache_stats#2", "maa_cache", {"op": "stats"}),
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", action="store_true", help="只输出 JSON")
    ns = ap.parse_args()

    if not EXE.exists():
        print("jit_mem_curve: 缺 %s（先跑 scripts/build.ps1）" % EXE, file=sys.stderr)
        return 2

    server = Server()
    rows = []
    try:
        for label, tool, args in steps():
            before = server.rss_mb()
            loaded = None
            if tool:
                out = server.tool(tool, args)
                if tool == "maa_cache" and args.get("op") == "stats":
                    loaded = [p.get("path", "").split("\\")[-1] for p in out.get("loaded", [])]
                elif tool == "maa_usage":
                    loaded = ["frequent-tasks.json(jit7)"]
            after = server.rss_mb()
            rows.append({
                "step": label,
                "rss_before_mb": round(before, 2),
                "rss_after_mb": round(after, 2),
                "delta_mb": round(after - before, 2),
                "loaded": loaded,
            })
    finally:
        server.close()

    if ns.json:
        print(json.dumps({"steps": rows}, ensure_ascii=False, indent=2))
        return 0

    base = rows[0]["rss_after_mb"]
    print("%-20s %10s %10s %9s  %s" % ("step", "rss_before", "rss_after", "delta", "loaded"))
    print("-" * 78)
    for row in rows:
        print("%-20s %10.2f %10.2f %+9.2f  %s" % (
            row["step"], row["rss_before_mb"], row["rss_after_mb"], row["delta_mb"],
            ",".join(row["loaded"]) if row["loaded"] else ""))
    print("-" * 78)
    peak = max(r["rss_after_mb"] for r in rows)
    print("baseline=%.2f MB  peak=%.2f MB  growth=%.2f MB (%.1f%%)" % (
        base, peak, peak - base, (peak - base) / base * 100.0 if base else 0.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
