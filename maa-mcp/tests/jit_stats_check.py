#!/usr/bin/env python3
"""JIT-4 端到端可观测验收：不连设备，用 build.ps1 产出的 mock MaaFramework。

与 dry_run_check.py 同口径：不调用 maa_connect，只给 server 传
`--framework-dir` 指向 mock `MaaFramework.dll`，让 session.load 成功但
完全没有设备/连接。同一个 server 进程里连续调用 5 次 `maa_task dry_run`
（同一任务），让进程内缓存保持热态，再用 `maa_cache stats` 观察 JIT 计数。

验证：
  1. 5 次 dry_run 后 `jit.node_set.hits > 0`（JIT-3 节点集合缓存确有命中）
     且 `jit.task_index.hits + jit.task_index.misses > 0`（JIT-1 索引路径被观察）；
  2. `loaded` / `ttl_ms` / `node_cache` 三个既有字段形状不变（向后兼容）；
  3. `maa_cache clear` 后读 stats，`jit.*` 的 hits / misses 全部归零；
  4. 退出码 0=PASS / 1=断言失败 / 2=缺 exe 或前置产物（环境未就绪）。

用法（先跑 scripts/build.ps1，再在仓库根执行）：

    python maa-mcp/tests/jit_stats_check.py
"""
import json
import subprocess
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]              # f:/Project/maaproject
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
MOCK = ROOT / "maa-mcp" / "tests" / "mock"              # mock MaaFramework.dll 所在目录
MOCK_DLL = MOCK / "MaaFramework.dll"
NAV_TASKS = ROOT / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json"

REPEAT = 5


class Server:
    def __init__(self):
        # 不给 --resource（否则 main() 会自动 connect），不给 --config；
        # 只给 --framework-dir 指向 mock：session.load 成功，但零设备依赖。
        args = [str(EXE), "--framework-dir", str(MOCK), "--transport", "stdio"]
        self.proc = subprocess.Popen(
            args, cwd=str(ROOT),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace", bufsize=1,
        )
        self.seq = 0
        self.stderr_lines = []
        threading.Thread(target=self._drain, daemon=True).start()
        self._request("initialize", {
            "protocolVersion": "2024-11-05",
            "capabilities": {},
            "clientInfo": {"name": "jit_stats_check", "version": "1"},
        })
        self._notify("notifications/initialized")

    def _drain(self):
        for line in self.proc.stderr:
            self.stderr_lines.append(line.rstrip())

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
                raise SystemExit("server closed. stderr tail:\n"
                                 + "\n".join(self.stderr_lines[-15:]))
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
        if result.get("isError"):
            text = "".join(p.get("text", "") for p in result.get("content", []))
            raise SystemExit("%s failed: %s" % (name, text))
        for part in result.get("content", []):
            if part.get("type") == "text":
                return json.loads(part["text"])
        return {}

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        self.proc.wait(timeout=20)


def as_int(row, key):
    try:
        return int(row.get(key, 0))
    except (TypeError, ValueError):
        return 0


def main():
    if not EXE.exists():
        print("missing %s — run scripts/build.ps1 first" % EXE)
        return 2
    if not MOCK_DLL.exists():
        print("missing %s — run scripts/build.ps1 first" % MOCK_DLL)
        return 2
    if not NAV_TASKS.exists():
        print("missing %s — run compile first" % NAV_TASKS)
        return 2

    nav = json.loads(NAV_TASKS.read_text(encoding="utf-8"))
    task_ids = sorted(nav.keys())
    if not task_ids:
        print("no compiled tasks in %s — run compile first" % NAV_TASKS)
        return 2
    # 用一个确实已编译、确实有 proposal/索引条目的任务：保证 dry_run 会走到
    # task_from_index 与 pipeline_nodes（这两个计数点在读 proposal 之前/期间）。
    task_id = task_ids[0]
    task_args = {"id": task_id, "dry_run": True}

    server = Server()
    try:
        print("=== JIT-4: %d x maa_task dry_run (%s, same server process) ===" % (REPEAT, task_id))
        for i in range(1, REPEAT + 1):
            server.tool("maa_task", task_args)
            print("[%d/%d] dry_run %s" % (i, REPEAT, task_id))

        stats = server.tool("maa_cache", {"op": "stats"})
        jit = stats.get("jit") or {}
        print("=== maa_cache stats.jit (after %d dry_run) ===" % REPEAT)
        print(json.dumps(jit, ensure_ascii=False, indent=2, sort_keys=True))

        node_set = jit.get("node_set") or {}
        task_index = jit.get("task_index") or {}
        node_hits = as_int(node_set, "hits")
        ti_sum = as_int(task_index, "hits") + as_int(task_index, "misses")

        checks = [
            ("jit.node_set.hits > 0 (node cache actually reused)", node_hits > 0),
            ("jit.task_index.hits + misses > 0 (index path observed)", ti_sum > 0),
            ("stats.loaded preserved (backward compatible)", "loaded" in stats),
            ("stats.ttl_ms preserved (backward compatible)", "ttl_ms" in stats),
            ("stats.node_cache preserved (backward compatible)", "node_cache" in stats),
        ]
        for label, ok in checks:
            print("%s %s" % ("ok  " if ok else "FAIL", label))
        print("       jit.node_set.hits=%d  jit.task_index.hits=%d misses=%d (sum=%d)"
              % (node_hits, as_int(task_index, "hits"), as_int(task_index, "misses"), ti_sum))
        before_ok = all(ok for _, ok in checks)

        cleared = server.tool("maa_cache", {"op": "clear"})
        print("=== maa_cache clear -> cleared=%s ===" % cleared.get("cleared"))
        stats2 = server.tool("maa_cache", {"op": "stats"})
        jit2 = stats2.get("jit") or {}
        print("=== maa_cache stats.jit (after clear) ===")
        print(json.dumps(jit2, ensure_ascii=False, indent=2, sort_keys=True))

        zero_ok = True
        for key in ("task_index", "route", "node_set"):
            row = jit2.get(key) or {}
            h, m, e = as_int(row, "hits"), as_int(row, "misses"), as_int(row, "evictions")
            ok = (h == 0 and m == 0)
            print("%s jit.%s hits=%d misses=%d evictions=%d"
                  % ("ok  " if ok else "FAIL", key, h, m, e))
            if not ok:
                zero_ok = False

        ok = before_ok and zero_ok
        print("=== summary ===")
        print("jit_stats_check:", "PASS" if ok else "FAIL")
        return 0 if ok else 1
    finally:
        server.close()


if __name__ == "__main__":
    raise SystemExit(main())
