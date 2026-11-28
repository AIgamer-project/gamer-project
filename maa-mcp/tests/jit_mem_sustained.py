#!/usr/bin/env python3
"""JIT 常驻内存的「持续负载曲线」：跑 N 轮混合调用，按轮采样 RSS（不连设备）。

回答的问题：缓存会不会无界增长 / 有没有泄漏 / 峰值之后是否回落。
除了阶梯采样，还会在结尾做 `maa_cache clear` 观察能退回多少，并对比
「峰值 - 基线」与「clear 后 - 基线」判断常驻开销是否可回收。

用法：
    python maa-mcp/tests/jit_mem_sustained.py            # 默认 200 轮
    python maa-mcp/tests/jit_mem_sustained.py --rounds 500 --every 25

退出码：0 成功；1 断言失败（增长超阈值）；2 缺 exe / psutil。
"""

import argparse
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
MOCK = ROOT / "maa-mcp" / "tests" / "mock"

try:
    import psutil
except ImportError:
    print("jit_mem_sustained: SKIP - psutil not installed", file=sys.stderr)
    raise SystemExit(2)

# 有界性判据：跑完 N 轮后，相比第一轮稳态的增量不应超过该值（KB）。
# 缓存条目数是有上限的（任务数 / 页面对数 / 单个节点集合 / 单张速查表），
# 所以曲线应当「先涨后平」；持续线性上涨通常意味着泄漏。
GROWTH_LIMIT_KB = 512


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
            "clientInfo": {"name": "jit_mem_sustained", "version": "1"},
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


TASK_CYCLE = [
    "TASK_DOCK_OPEN", "TASK_MISSION_OPEN", "TASK_DAILY_OPEN", "TASK_DORM_OPEN",
    "TASK_ISLAND_OPEN", "TASK_ISLAND_PHONE", "TASK_SHOP_OPEN", "TASK_REWARD_OPEN",
]
ROUTE_CYCLE = [
    ("page_main_white", "page_mission"),
    ("page_main_white", "page_reward"),
    ("page_main_white", "page_dormmenu"),
    ("page_dormmenu", "page_island"),
    ("page_island", "page_island_phone"),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rounds", type=int, default=200)
    ap.add_argument("--every", type=int, default=20)
    ap.add_argument("--json", action="store_true")
    ns = ap.parse_args()

    if not EXE.exists():
        print("jit_mem_sustained: 缺 %s（先跑 scripts/build.ps1）" % EXE, file=sys.stderr)
        return 2

    server = Server()
    samples = []
    try:
        baseline = server.rss_kb()
        for i in range(ns.rounds):
            server.tool("maa_task", {"id": TASK_CYCLE[i % len(TASK_CYCLE)], "dry_run": True})
            frm, to = ROUTE_CYCLE[i % len(ROUTE_CYCLE)]
            server.tool("maa_route", {"from": frm, "to": to})
            if i % 5 == 0:
                server.tool("maa_usage", {"top": 20})
            if (i + 1) % ns.every == 0 or i == 0:
                samples.append({"round": i + 1, "rss_kb": round(server.rss_kb(), 1)})
        peak = max(s["rss_kb"] for s in samples)
        stats = server.tool("maa_cache", {"op": "stats"})
        server.tool("maa_cache", {"op": "clear"})
        after_clear = server.rss_kb()
        stats_after = server.tool("maa_cache", {"op": "stats"})
    finally:
        server.close()

    steady = samples[0]["rss_kb"] if samples else baseline
    last = samples[-1]["rss_kb"] if samples else baseline
    growth = last - steady
    ok = growth <= GROWTH_LIMIT_KB

    if ns.json:
        print(json.dumps({
            "rounds": ns.rounds, "baseline_kb": round(baseline, 1),
            "samples": samples, "peak_kb": peak,
            "growth_kb": round(growth, 1), "limit_kb": GROWTH_LIMIT_KB, "ok": ok,
            "after_clear_kb": round(after_clear, 1),
            "loaded_before_clear": len(stats.get("loaded", [])),
            "loaded_after_clear": len(stats_after.get("loaded", [])),
            "jit": stats.get("jit"),
        }, ensure_ascii=False, indent=2))
        return 0 if ok else 1

    print("=== 持续负载 RSS 曲线（%d 轮，mock 框架无设备）===" % ns.rounds)
    print("%8s %12s" % ("round", "rss_kb"))
    print("-" * 24)
    for s in samples:
        print("%8d %12.1f" % (s["round"], s["rss_kb"]))
    print("-" * 24)
    print("baseline=%.1f KB  steady(round1)=%.1f KB  last=%.1f KB  peak=%.1f KB" % (
        baseline, steady, last, peak))
    print("稳态后增长 = %+.1f KB（阈值 %d KB）→ %s" % (
        growth, GROWTH_LIMIT_KB, "有界 PASS" if ok else "疑似泄漏 FAIL"))
    print("maa_cache clear：loaded %d → %d；RSS %.1f → %.1f KB（回落 %.1f KB）" % (
        len(stats.get("loaded", [])), len(stats_after.get("loaded", [])),
        peak, after_clear, peak - after_clear))
    if stats.get("jit"):
        print("jit 计数：%s" % json.dumps(stats["jit"], ensure_ascii=False))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
