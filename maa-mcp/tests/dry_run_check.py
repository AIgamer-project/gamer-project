#!/usr/bin/env python3
"""M28 验收：无设备遍历全部已编译任务，调用 `maa_task` 的 dry_run（source-only）。

与 goto_check.Server 不同，这里**不调用 maa_connect**：只给 server 传
`--framework-dir` 指向 build.ps1 产出的 mock MaaFramework.dll，让 session.load
成功但完全没有设备/连接。每次 tools/call 都返回离线校验 JSON。

用法（先跑 scripts/build.ps1，再在仓库根执行）：

    python maa-mcp/tests/dry_run_check.py
"""
import json
import subprocess
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]              # f:/Project/maaproject
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
MOCK = ROOT / "maa-mcp" / "tests" / "mock"              # MaaFramework.dll（build.ps1 产出）
FIXTURES = ROOT / "maa-mcp" / "tests" / "fixtures" / "proposals"
NAV_TASKS = ROOT / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json"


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
            "clientInfo": {"name": "dry_run_check", "version": "1"},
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


def check_one(server, task_id, arguments):
    """单任务 dry_run：ok/route_ok 为 true 且 issues 为空才算通过。"""
    result = server.tool("maa_task", arguments)
    issues = result.get("issues") or []
    passed = (result.get("dry_run") is True
              and result.get("ok") is True
              and result.get("route_ok") is True
              and not issues)
    return result, issues, passed


def main():
    if not EXE.exists():
        print("missing %s — run scripts/build.ps1 first" % EXE)
        return 2
    if not NAV_TASKS.exists():
        print("missing %s — run compile first" % NAV_TASKS)
        return 2

    nav = json.loads(NAV_TASKS.read_text(encoding="utf-8"))
    task_ids = sorted(nav.keys())
    total = len(task_ids)
    passed = 0
    failures = []

    server = Server()
    try:
        print("=== dry_run: %d compiled tasks ===" % total)
        for index, task_id in enumerate(task_ids, 1):
            result, issues, ok = check_one(server, task_id, {"id": task_id, "dry_run": True})
            if ok:
                passed += 1
                print("[%02d/%02d] ok   %s" % (index, total, task_id))
            else:
                failures.append((task_id, issues))
                print("[%02d/%02d] FAIL %s ok=%s route_ok=%s issues=%s"
                      % (index, total, task_id, result.get("ok"),
                         result.get("route_ok"), json.dumps(issues, ensure_ascii=False)))

        # 原有坏 fixture 必须仍然失败（ok=false / route_ok=false）。
        bad = server.tool("maa_task", {
            "id": "TASK_EXERCISE_BAD", "dir": str(FIXTURES), "dry_run": True})
        bad_issues = bad.get("issues") or []
        bad_ok = (bad.get("ok") is False and bad.get("route_ok") is False
                  and bool(bad_issues))
        print("=== broken fixture: TASK_EXERCISE_BAD ===")
        print("ok=%s route_ok=%s issues=%s"
              % (bad.get("ok"), bad.get("route_ok"),
                 json.dumps(bad_issues, ensure_ascii=False)))
    finally:
        server.close()

    failed = total - passed
    print("=== summary ===")
    print("total=%d passed=%d failed=%d" % (total, passed, failed))
    for task_id, issues in failures:
        print("FAIL %s issues=%s" % (task_id, json.dumps(issues, ensure_ascii=False)))

    ok = failed == 0 and bad_ok
    if not bad_ok:
        print("FAIL broken fixture did not fail as expected")
    print("dry_run_check:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
