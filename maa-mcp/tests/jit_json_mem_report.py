#!/usr/bin/env python3
"""JIT 常驻内存曲线：按「加载哪张 JSON 表」分段采样 server RSS（不连设备）。

回答的问题：把全局 JSON（graph 表、pipeline 节点集合、任务索引、usage 速查表）
加载进内存后，内存曲线长什么样——每一步涨多少、峰值在哪、clear 后能否退回。

与 jit_mem_curve.py 的区别：本脚本按「表」而非「调用顺序」组织，并且会额外
测两种边界：pipeline 目录文件数对内存的影响、TTL 卸载后的回落。

用法：
    python maa-mcp/tests/jit_json_mem_report.py
    python maa-mcp/tests/jit_json_mem_report.py --json

退出码：0 成功；2 缺 exe / psutil。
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
except ImportError:
    print("jit_json_mem_report: SKIP - psutil not installed", file=sys.stderr)
    raise SystemExit(2)

# 已知会被读进内存的 JSON 表（路径 -> 用途），用于换算「每 KB 磁盘 / 内存比」
TABLES = [
    ("graph/edges.json", ROOT / "maa-alas/graph/edges.json", "导航边（ensure_graph）"),
    ("graph/pages.json", ROOT / "maa-alas/graph/pages.json", "页面表（ensure_graph）"),
    ("local/nodes.json", ROOT / "maa-alas/local/nodes.json", "本地节点覆盖（ensure_graph）"),
    ("pipeline/*.json (48)", ROOT / "tools/alas2maa/out/pipeline", "节点定义（MaaFramework 加载）"),
    ("out/alas_nav_tasks_index.json", ROOT / "tools/alas2maa/out/alas_nav_tasks_index.json", "JIT-1 任务索引"),
    ("usage/frequent-tasks.json", ROOT / "maa-alas/usage/frequent-tasks.json", "JIT-6 速查表（JIT-7 常驻）"),
]


def table_sizes():
    rows = []
    for name, path, purpose in TABLES:
        if path.is_dir():
            files = sorted(p for p in path.glob("*.json"))
            size = sum(p.stat().st_size for p in files)
            rows.append({"table": name, "files": len(files), "bytes": size, "purpose": purpose})
        elif path.exists():
            rows.append({"table": name, "files": 1, "bytes": path.stat().st_size, "purpose": purpose})
        else:
            rows.append({"table": name, "files": 0, "bytes": 0, "purpose": purpose})
    return rows


class Server:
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
            "protocolVersion": "2024-11-05", "capabilities": {},
            "clientInfo": {"name": "jit_json_mem_report", "version": "1"},
        })
        self._notify("notifications/initialized")

    def _notify(self, method):
        self.proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method}) + "\n")
        self.proc.stdin.flush()

    def _request(self, method, params):
        self.seq += 1
        self.proc.stdin.write(json.dumps(
            {"jsonrpc": "2.0", "id": self.seq, "method": method, "params": params}) + "\n")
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

    def tool(self, name, args):
        result = self._request("tools/call", {"name": name, "arguments": args})
        for part in result.get("content", []):
            if part.get("type") == "text":
                try:
                    return json.loads(part["text"])
                except json.JSONDecodeError:
                    return {"raw": part["text"]}
        return {}

    def rss_kb(self):
        return self.ps.memory_info().rss / 1024.0

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        try:
            self.proc.wait(timeout=20)
        except Exception:
            self.proc.kill()


def segments(server):
    """每个 segment 对应「把哪张表读进内存」，返回 (label, loader)。"""
    return [
        ("S0 空进程（只有框架初始化）", None),
        ("S1 graph 表（edges+pages+local）", lambda: server.tool("maa_route", {"from": "page_main_white", "to": "page_mission"})),
        ("S2 pipeline 节点集合（48 JSON scan）", lambda: server.tool("maa_task", {"id": "TASK_DOCK_OPEN", "dry_run": True})),
        ("S3 + 任务索引（JIT-1，JSON 表缓存）", lambda: server.tool("maa_task", {"id": "TASK_DOCK_OPEN", "dry_run": True})),
        ("S4 + usage 速查表（JIT-7 常驻）", lambda: server.tool("maa_usage", {"top": 20})),
        ("S5 再来一轮（应全部命中、几乎不涨）", lambda: (
            server.tool("maa_route", {"from": "page_main_white", "to": "page_dormmenu"}),
            server.tool("maa_task", {"id": "TASK_ISLAND_PHONE", "dry_run": True}),
            server.tool("maa_usage", {"top": 20}),
            server.tool("maa_cache", {"op": "stats"}),
        )[-1]),
        ("S6 maa_cache clear（全量卸载）", lambda: server.tool("maa_cache", {"op": "clear"})),
        ("S7 clear 后再用一次（重新加载）", lambda: server.tool("maa_usage", {"top": 5})),
    ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", action="store_true")
    ns = ap.parse_args()
    if not EXE.exists():
        print("jit_json_mem_report: 缺 %s（先跑 scripts/build.ps1）" % EXE, file=sys.stderr)
        return 2

    sizes = table_sizes()
    server = Server()
    rows = []
    try:
        for label, loader in segments(server):
            before = server.rss_kb()
            loaded = None
            if loader:
                out = loader()
                if isinstance(out, dict) and "loaded" in out:
                    loaded = [p.get("path", "").split("\\")[-1] for p in out["loaded"]]
            after = server.rss_kb()
            peak = server.ps.memory_info().peak_wset / 1024.0 if hasattr(server.ps.memory_info(), "peak_wset") else after
            rows.append({
                "segment": label,
                "rss_before_kb": round(before, 1),
                "rss_after_kb": round(after, 1),
                "delta_kb": round(after - before, 1),
                "peak_kb": round(peak, 1),
                "json_loaded": loaded,
            })
    finally:
        server.close()

    total_disk = sum(r["bytes"] for r in sizes)
    if ns.json:
        print(json.dumps({"tables": sizes, "segments": rows,
                          "total_json_bytes": total_disk}, ensure_ascii=False, indent=2))
        return 0

    print("=== 磁盘侧：会被读进内存的 JSON ===")
    print("%-34s %6s %10s  %s" % ("table", "files", "bytes", "purpose"))
    print("-" * 92)
    for r in sizes:
        print("%-34s %6d %10d  %s" % (r["table"], r["files"], r["bytes"], r["purpose"]))
    print("-" * 92)
    print("合计 %.1f KB（其中 pipeline 目录占 %.1f KB）" % (
        total_disk / 1024.0,
        next(r["bytes"] for r in sizes if r["table"].startswith("pipeline")) / 1024.0))
    print()

    print("=== 内存侧：RSS 曲线（mock 框架，无设备）===")
    print("%-40s %10s %10s %9s" % ("segment", "rss_before", "rss_after", "delta"))
    print("-" * 78)
    for r in rows:
        print("%-40s %8.1f KB %8.1f KB %+7.1f KB" % (
            r["segment"], r["rss_before_kb"], r["rss_after_kb"], r["delta_kb"]))
    print("-" * 78)
    base = rows[0]["rss_after_kb"]
    peak = max(r["rss_after_kb"] for r in rows)
    print("baseline=%.1f KB  peak=%.1f KB  growth=%+.1f KB（%+.1f%%）" % (
        base, peak, peak - base, (peak - base) / base * 100.0 if base else 0.0))
    ratio = (peak - base) / (total_disk / 1024.0) if total_disk else 0.0
    print("内存增长 / 磁盘 JSON 总量 = %.2fx（%.1f KB 内存 / %.1f KB 磁盘）" % (
        ratio, peak - base, total_disk / 1024.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
