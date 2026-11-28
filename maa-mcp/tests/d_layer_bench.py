#!/usr/bin/env python3
"""P1：D 层基线（一次工具调用的宿主开销，不含截图 / 识别 / 动作 / settle）。

D 层的定义（docs/AGENTS.md「口径」）：MCP stdio 往返 + JSON 编解码 + 进程边界。
本脚本测的就是这三件事，不打任何设备主意：

    client 进程  --写一行 JSON-->  server(stdin)  --handle_line--> 工具实现
                 <--读一行 JSON--   server(stdout)

测量方法：
  - 选一个**不做任何工作**的工具（`maa_cache stats`，只读内存计数器）；
  - 每次调用都计时：写请求 → 读到对应 id 的响应（含 JSON 解码）；
  - N 次取 p50 / p99 / max，并报告请求/响应字节数（JSON 编解码规模）。

用法：
    python maa-mcp/tests/d_layer_bench.py            # 默认 300 次
    python maa-mcp/tests/d_layer_bench.py -n 1000
    python maa-mcp/tests/d_layer_bench.py --json
退出码：0 成功 / 2 缺 exe。
"""

import argparse
import json
import statistics
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
MOCK = ROOT / "maa-mcp" / "tests" / "mock"


class Server:
    def __init__(self):
        self.proc = subprocess.Popen(
            [str(EXE), "--framework-dir", str(MOCK), "--transport", "stdio"],
            cwd=str(ROOT), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, encoding="utf-8", errors="replace", bufsize=1,
        )
        self.seq = 0
        self._request("initialize", {
            "protocolVersion": "2024-11-05", "capabilities": {},
            "clientInfo": {"name": "d_layer_bench", "version": "1"},
        })
        self.proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
        self.proc.stdin.flush()

    def _request(self, method, params):
        self.seq += 1
        request = {"jsonrpc": "2.0", "id": self.seq, "method": method, "params": params}
        payload = json.dumps(request)
        self.proc.stdin.write(payload + "\n")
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
            return reply.get("result", {}), len(payload), len(line)
        return {}, 0, 0

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        try:
            self.proc.wait(timeout=20)
        except Exception:
            self.proc.kill()


def percentile(values, pct):
    ordered = sorted(values)
    return ordered[int(round((pct / 100.0) * (len(ordered) - 1)))]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-n", "--calls", type=int, default=300)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()
    if not EXE.exists():
        print("d_layer_bench: 缺 %s（先跑 scripts/build.ps1）" % EXE, file=sys.stderr)
        return 2

    server = Server()
    try:
        # 预热：首次调用会触发懒加载，不能计入稳态
        for _ in range(20):
            server._request("tools/call", {"name": "maa_cache", "arguments": {"op": "stats"}})

        samples = []
        for _ in range(args.calls):
            started = time.perf_counter()
            server._request("tools/call", {"name": "maa_cache", "arguments": {"op": "stats"}})
            samples.append((time.perf_counter() - started) * 1000.0)
        # 单独取一次字节规模（只用于说明 JSON 编解码规模，不计入延迟）
        _, req_len, res_len = server._request(
            "tools/call", {"name": "maa_cache", "arguments": {"op": "stats"}})
    finally:
        server.close()

    summary = {
        "calls": args.calls,
        "unit": "ms",
        "p50": round(percentile(samples, 50), 4),
        "p90": round(percentile(samples, 90), 4),
        "p99": round(percentile(samples, 99), 4),
        "min": round(min(samples), 4),
        "max": round(max(samples), 4),
        "mean": round(statistics.fmean(samples), 4),
        "request_bytes": req_len,
        "response_bytes": res_len,
        "tool": "maa_cache stats（无设备、无识别、无动作）",
    }
    if args.json:
        print(json.dumps(summary, ensure_ascii=False, indent=2))
        return 0
    print("=== D 层基线（MCP stdio 往返 + JSON 编解码，%d 次）===" % args.calls)
    print("tool = %s" % summary["tool"])
    print("p50 = %.4f ms   p90 = %.4f ms   p99 = %.4f ms" % (summary["p50"], summary["p90"], summary["p99"]))
    print("min = %.4f ms   max = %.4f ms   mean = %.4f ms" % (
        summary["min"], summary["max"], summary["mean"]))
    print("请求 %d B / 响应 %d B（JSON 规模）" % (summary["request_bytes"], summary["response_bytes"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
