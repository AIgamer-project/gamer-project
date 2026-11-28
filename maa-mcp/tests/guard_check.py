#!/usr/bin/env python3
"""JIT-9 验收：全局 JSON「内存权威副本 + 退出校验/修复」防护（device-free）。

与 dry_run_check.py 同口径：不调用 maa_connect，只给 server 传
`--framework-dir` 指向 build.ps1 产出的 mock MaaFramework.dll，让 session.load
成功但完全没有设备/连接。用 `maa_task dry_run`（把 graph 三表 / 任务索引读进
JsonCache）+ `maa_usage`（把速查表读进 JsonCache）把常驻表装进内存，随后用
`maa_guard` 跑四类判定的三个真实场景。

**必须可重复跑且幂等**：任何场景都在自己的 finally 里还原 local/nodes.json、
清掉 `.corrupt.<epochms>` 备份；main 的 finally 再把所有 WATCH 文件按启动时的
字节整体还原、删掉任何残留备份，最后断言所有 WATCH 文件的 sha256 回到初始值。
连跑两次结果完全一致。

场景：
  - status：断言全部 ok（ok==checked、missing/corrupt/drifted=0、每条目 kind=ok）
  - save restore:false：只报告不写（restored=0、checked 一致）
  - corrupt：写非法 JSON -> status 判 corrupt/action=restore/digest==原 sha ->
             save restore:true 判 restored>=1、字节恢复、生成 .corrupt. 备份
  - drifted：写合法但不同的 JSON -> save restore:true 判 drifted/action=report、
             内容【未被覆盖】
  - missing：临时改名 -> status 判 missing -> save restore:true 恢复
  - 退出钩子：server 关闭后 stderr 应出现 `[maa-mcp] guard: ...`（stdout 不输出）

用法（先跑 scripts/build.ps1，再在仓库根执行）：

    python maa-mcp/tests/guard_check.py

退出码：0 全部通过 / 1 至少一个断言失败 / 2 缺少前置条件（exe / mock / 源文件）。
"""
import hashlib
import json
import os
import subprocess
import threading
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]              # f:/Project/maaproject
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
MOCK = ROOT / "maa-mcp" / "tests" / "mock"              # MaaFramework.dll（build.ps1 产出）
MOCK_DLL = MOCK / "MaaFramework.dll"
NAV_TASKS = ROOT / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json"
LOCAL_DIR = ROOT / "maa-alas" / "local"
LOCAL_NODES = LOCAL_DIR / "nodes.json"

# sha256 幂等校验覆盖的仓库文件（guard 会读/写回的常驻表来源）。
WATCH = [
    ROOT / "maa-alas" / "graph" / "edges.json",
    ROOT / "maa-alas" / "graph" / "pages.json",
    LOCAL_NODES,
    ROOT / "maa-alas" / "usage" / "frequent-tasks.json",
    ROOT / "tools" / "alas2maa" / "out" / "alas_nav_tasks_index.json",
    ROOT / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json",
]

NODES_SUFFIX = "maa-alas/local/nodes.json"


def sha256_file(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def norm(path):
    return str(path).replace("\\", "/")


def find_entry(report, suffix):
    for e in report.get("entries", []):
        if norm(e.get("path", "")).endswith(suffix):
            return e
    return None


class Results:
    def __init__(self):
        self.rows = []  # (ok, name, detail)

    def check(self, cond, name, detail=""):
        self.rows.append((bool(cond), name, detail))

    def failed(self):
        return sum(1 for ok, _, _ in self.rows if not ok)

    def all_ok(self):
        return self.failed() == 0


class Server:
    def __init__(self):
        # 不给 --resource（否则 main() 会自动 connect），不给 --config（走默认
        # guard.verify_on_exit / restore_on_exit = true）；只给 mock framework。
        args = [str(EXE), "--framework-dir", str(MOCK), "--transport", "stdio"]
        self.proc = subprocess.Popen(
            args, cwd=str(ROOT),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace", bufsize=1,
        )
        self.seq = 0
        self.stderr_lines = []
        self._stderr_thread = threading.Thread(target=self._drain, daemon=True)
        self._stderr_thread.start()
        self._request("initialize", {
            "protocolVersion": "2024-11-05",
            "capabilities": {},
            "clientInfo": {"name": "guard_check", "version": "1"},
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
        self._stderr_thread.join(timeout=5)


def call(results, server, name, arguments, label):
    try:
        return server.tool(name, arguments)
    except SystemExit as exc:
        results.check(False, label + " tool call", str(exc))
        return {}
    except Exception as exc:  # 不因单点异常中断后续场景（finally 仍会还原）
        results.check(False, label + " tool call", repr(exc))
        return {}


def first_task_id():
    try:
        nav = json.loads(NAV_TASKS.read_text(encoding="utf-8"))
        keys = sorted(nav.keys())
        return keys[0] if keys else "TASK_GUARD_PROBE"
    except Exception:
        return "TASK_GUARD_PROBE"


def load_cache(server, results):
    # maa_task dry_run 触发 ensure_graph（把 edges/pages/local 装进 JsonCache），
    # maa_usage 把 frequent-tasks.json 装进 JsonCache。二者都不连设备。
    tid = first_task_id()
    for name, arguments in (
        ("maa_task", {"id": tid, "dry_run": True}),
        ("maa_usage", {}),
    ):
        try:
            server.tool(name, arguments)
        except Exception as exc:
            results.check(False, "load_cache " + name, repr(exc))


def scenario_status_ok(server, results):
    st = call(results, server, "maa_guard", {"op": "status"}, "status")
    checked = st.get("checked", 0)
    ok = st.get("ok", 0)
    results.check(isinstance(checked, int) and checked >= 1,
                  "status: checked>=1", "checked=%r" % checked)
    results.check(ok == checked and checked >= 1,
                  "status: all ok (ok==checked)", "ok=%r checked=%r" % (ok, checked))
    results.check(st.get("missing", -1) == 0 and st.get("corrupt", -1) == 0
                  and st.get("drifted", -1) == 0,
                  "status: missing/corrupt/drifted all 0",
                  "m=%r c=%r d=%r" % (st.get("missing"), st.get("corrupt"), st.get("drifted")))
    results.check(st.get("restored", -1) == 0,
                  "status: restored=0 (read-only)", "restored=%r" % st.get("restored"))
    kinds = [e.get("kind") for e in st.get("entries", [])]
    results.check(len(kinds) == checked and all(k == "ok" for k in kinds),
                  "status: every entry kind=ok", "kinds=%r" % kinds)
    results.check(find_entry(st, NODES_SUFFIX) is not None,
                  "status: local/nodes.json is a resident entry")

    # op=save restore:false 只报告不写（等同 status 的副作用版）。
    sv = call(results, server, "maa_guard", {"op": "save", "restore": False}, "save:false")
    results.check(sv.get("restored", -1) == 0,
                  "save restore:false: does not write", "restored=%r" % sv.get("restored"))
    results.check(sv.get("checked", -1) == checked,
                  "save restore:false: same checked as status",
                  "checked=%r" % sv.get("checked"))


def scenario_corrupt(server, results, orig_bytes, orig_sha):
    try:
        # 备份由脚本自己持有 orig_bytes；这里写一段明显非法的 JSON。
        LOCAL_NODES.write_bytes(b"{ this is NOT valid JSON ,,, ")
        st = call(results, server, "maa_guard", {"op": "status"}, "corrupt:status")
        ent = find_entry(st, NODES_SUFFIX)
        results.check(ent is not None, "corrupt: entry present")
        if ent:
            results.check(ent.get("kind") == "corrupt",
                          "corrupt: kind=corrupt", "kind=%r" % ent.get("kind"))
            results.check(ent.get("action") == "restore",
                          "corrupt: action=restore (待修复)", "action=%r" % ent.get("action"))
            results.check(ent.get("digest") == orig_sha,
                          "corrupt: digest==sha256(original bytes)",
                          "digest=%r expect=%s" % (ent.get("digest"), orig_sha))
        sv = call(results, server, "maa_guard",
                  {"op": "save", "restore": True}, "corrupt:save")
        results.check(sv.get("restored", 0) >= 1,
                      "corrupt: restored>=1", "restored=%r" % sv.get("restored"))
        results.check(sha256_file(LOCAL_NODES) == orig_sha,
                      "corrupt: file bytes restored to original (sha256)",
                      "sha=%s" % sha256_file(LOCAL_NODES))
        backups = list(LOCAL_DIR.glob("nodes.json.corrupt.*"))
        results.check(len(backups) >= 1,
                      "corrupt: .corrupt.<epochms> backup exists",
                      "count=%d names=%r" % (len(backups), [b.name for b in backups]))
    finally:
        for b in LOCAL_DIR.glob("nodes.json.corrupt.*"):
            try:
                b.unlink()
            except OSError:
                pass
        LOCAL_NODES.write_bytes(orig_bytes)


def scenario_drifted(server, results, orig_bytes):
    try:
        doc = json.loads(orig_bytes)
        if isinstance(doc, dict):
            doc["_guard_probe_harmless_key"] = 12345
        elif isinstance(doc, list):
            doc.append({"_guard_probe_harmless": True})
        else:
            doc = {"_guard_probe": True, "orig": doc}
        modified = json.dumps(doc, ensure_ascii=False, indent=2).encode("utf-8")
        LOCAL_NODES.write_bytes(modified)
        sv = call(results, server, "maa_guard",
                  {"op": "save", "restore": True}, "drifted:save")
        ent = find_entry(sv, NODES_SUFFIX)
        results.check(ent is not None, "drifted: entry present")
        if ent:
            results.check(ent.get("kind") == "drifted",
                          "drifted: kind=drifted", "kind=%r" % ent.get("kind"))
            results.check(ent.get("action") == "report",
                          "drifted: action=report (never overwrite)",
                          "action=%r" % ent.get("action"))
        results.check(LOCAL_NODES.read_bytes() == modified,
                      "drifted: content NOT overwritten (still our JSON)",
                      "size=%d" % len(LOCAL_NODES.read_bytes()))
    finally:
        LOCAL_NODES.write_bytes(orig_bytes)


def scenario_missing(server, results, orig_bytes, orig_sha):
    moved = LOCAL_DIR / "nodes.json.guard_moved"
    try:
        os.replace(str(LOCAL_NODES), str(moved))  # 临时改名 = missing
        st = call(results, server, "maa_guard", {"op": "status"}, "missing:status")
        ent = find_entry(st, NODES_SUFFIX)
        results.check(ent is not None, "missing: entry present")
        if ent:
            results.check(ent.get("kind") == "missing",
                          "missing: kind=missing", "kind=%r" % ent.get("kind"))
        sv = call(results, server, "maa_guard",
                  {"op": "save", "restore": True}, "missing:save")
        results.check(sv.get("restored", 0) >= 1,
                      "missing: restored>=1", "restored=%r" % sv.get("restored"))
        results.check(sha256_file(LOCAL_NODES) == orig_sha,
                      "missing: file bytes restored to original (sha256)",
                      "sha=%s" % sha256_file(LOCAL_NODES))
    finally:
        if moved.exists():
            try:
                moved.unlink()
            except OSError:
                pass
        LOCAL_NODES.write_bytes(orig_bytes)


def cleanup_all(orig_bytes):
    """整体还原 + 删除任何残留备份/改名文件。始终在 server 关闭后运行。"""
    for b in LOCAL_DIR.glob("nodes.json.corrupt.*"):
        try:
            b.unlink()
        except OSError:
            pass
    for m in LOCAL_DIR.glob("nodes.json.guard_moved*"):
        try:
            m.unlink()
        except OSError:
            pass
    for path, data in orig_bytes.items():
        try:
            path.write_bytes(data)
        except OSError:
            pass


def main():
    # ---- 前置条件 -> 退出码 2 ---------------------------------------------
    for label, path in (("exe", EXE), ("mock dll", MOCK_DLL), ("nav tasks", NAV_TASKS),
                        ("local nodes", LOCAL_NODES)):
        if not path.exists():
            print("missing %s: %s — run scripts/build.ps1 first" % (label, path))
            return 2

    orig_bytes = {p: p.read_bytes() for p in WATCH if p.exists()}
    initial_sha = {p: hashlib.sha256(b).hexdigest() for p, b in orig_bytes.items()}
    orig_nodes_sha = initial_sha[LOCAL_NODES]

    results = Results()
    server = None
    try:
        server = Server()
        load_cache(server, results)
        scenario_status_ok(server, results)
        scenario_corrupt(server, results, orig_bytes[LOCAL_NODES], orig_nodes_sha)
        scenario_drifted(server, results, orig_bytes[LOCAL_NODES])
        scenario_missing(server, results, orig_bytes[LOCAL_NODES], orig_nodes_sha)
    except Exception as exc:
        results.check(False, "no uncaught exception during scenarios", repr(exc))
    finally:
        if server is not None:
            try:
                server.close()      # 触发退出钩子 guard_save(restore_on_exit=true)
                # 退出钩子把一行摘要打到 stderr，stdout 绝不输出（不污染协议）。
                guard_lines = [l for l in server.stderr_lines
                               if l.startswith("[maa-mcp] guard:")]
                results.check(len(guard_lines) >= 1,
                              "exit hook: guard summary on stderr",
                              "lines=%r" % guard_lines[-1:])
            except Exception as exc:
                results.check(False, "server.close()", repr(exc))
        cleanup_all(orig_bytes)     # 兜底还原，无论上面是否异常都执行，保证幂等

    # ---- 结尾幂等断言：所有 WATCH 文件 sha256 回到初始值 ------------------
    for path, expect in initial_sha.items():
        got = sha256_file(path) if path.exists() else "<missing>"
        results.check(got == expect,
                      "final sha256 unchanged: " + norm(path),
                      "got=%s expect=%s" % (got, expect))
    results.check(len(list(LOCAL_DIR.glob("nodes.json.corrupt.*"))) == 0,
                  "final: no stray .corrupt. backups")
    results.check(len(list(LOCAL_DIR.glob("nodes.json.guard_moved*"))) == 0,
                  "final: no stray .guard_moved files")

    # ---- 报告 -------------------------------------------------------------
    for ok, name, detail in results.rows:
        print("[%s] %-54s %s" % ("PASS" if ok else "FAIL", name, detail))
    print("guard_check:", "PASS" if results.all_ok() else "FAIL")
    return 0 if results.all_ok() else 1


if __name__ == "__main__":
    raise SystemExit(main())
