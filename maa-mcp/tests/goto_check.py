#!/usr/bin/env python3
"""maa_goto 验收脚本：走 stdio，直接对真机发 MCP 调用。"""

import json
import subprocess
import sys
import threading
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from path_discovery import find_mumu_exe

ROOT = str(Path(__file__).resolve().parents[2])
EXE = ROOT + "/maa-mcp/build/maa_mcp_server.exe"
CONFIG = ROOT + "/maa-mcp/config/mcp.local.json"
MOCK_FRAMEWORK = ROOT + "/maa-mcp/tests/mock"  # MaaFramework.dll from build.ps1 (all-unknown controller)
RESOURCE = ROOT + "/tools/alas2maa/out"
DEVICE = "127.0.0.1:16384"
ADB = find_mumu_exe('adb.exe')
HOME_PAGE = "page_main_white"
BACK_NODES = [
    "ALAS_UI_WHITE_BACK_ARROW_WHITE",
    "ALAS_UI_BACK_ARROW",
]


class Server:
    def __init__(self, screencap=None, config=None, controller=None, device=None,
                 framework_dir=None):
        args = [EXE, "--config", CONFIG, "--resource", RESOURCE, "--transport", "stdio"]
        if framework_dir:
            args += ["--framework-dir", framework_dir]  # overrides config's framework_dir
        self.proc = subprocess.Popen(
            args,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace", bufsize=1,
        )
        self.seq = 0
        self.stderr_lines = []
        threading.Thread(target=self._drain, daemon=True).start()
        self._request("initialize", {
            "protocolVersion": "2024-11-05",
            "capabilities": {},
            "clientInfo": {"name": "goto_check", "version": "1"},
        })
        self._notify("notifications/initialized")
        connect = {
            "controller": controller or "adb",
            "device": device if device is not None else DEVICE,
            "resource_path": RESOURCE,
            "adb_path": ADB,
        }
        if screencap:
            connect["screencap"] = screencap
        if config:
            connect["config"] = config
        self.tool("maa_connect", connect)

    def _drain(self):
        for line in self.proc.stderr:
            self.stderr_lines.append(line.rstrip())
            if len(self.stderr_lines) > 200:
                del self.stderr_lines[:100]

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
                raise SystemExit("server closed. stderr tail:\n" + "\n".join(self.stderr_lines[-15:]))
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
            text = "".join(part.get("text", "") for part in result.get("content", []))
            raise SystemExit("%s failed: %s" % (name, text))
        for part in result.get("content", []):
            if part.get("type") == "text":
                try:
                    return json.loads(part["text"])
                except json.JSONDecodeError:
                    return {"raw": part["text"]}
        return {}

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        self.proc.wait(timeout=20)


def page(server):
    return server.tool("maa_page", {})


def go_home(server):
    """回主界面：先试 maa_goto(page_main_white)（走恢复链路，能关已知模态框），
    再退化为逐层点返回箭头 / 返回键。"""
    info = page(server)
    if info.get("page") == HOME_PAGE:
        return info
    nav = server.tool("maa_goto", {"target": HOME_PAGE, "intent": "回主界面"})
    if nav.get("ok") and nav.get("page") == HOME_PAGE:
        return nav
    for _ in range(6):
        info = page(server)
        if info.get("page") == HOME_PAGE:
            return info
        clicked = False
        for node in BACK_NODES:
            click = server.tool("maa_click_node", {"node": node, "intent": "返回", "timeout_ms": 3000})
            if click.get("hit"):
                clicked = True
                break
        if not clicked:
            server.tool("maa_key", {"keycode": 4})
        time.sleep(0.6)
    info = page(server)
    if info.get("page") != HOME_PAGE:
        print("  回主界面失败，当前 page=%s" % info.get("page"))
    return info


def one_goto(server, target):
    info = page(server)
    start = info.get("page")
    if start != HOME_PAGE:
        info = go_home(server)
        start = info.get("page")
    at_start = server.tool("maa_trace", {"action": "begin", "intent": "goto " + target})
    result = server.tool("maa_goto", {"target": target, "intent": "goto " + target})
    server.tool("maa_trace", {"action": "end"})
    print("  start=%-20s ok=%-5s page=%-22s steps=%s degraded=%s"
          % (start, result.get("ok"), result.get("page"), result.get("steps"), result.get("degraded")))
    if result.get("reason"):
        print("  reason: %s" % result["reason"])
    for row in result.get("trail") or []:
        extra = ""
        if row.get("score") is not None:
            extra += " score=%.3f" % row["score"]
        if row.get("box"):
            extra += " box=%s" % row["box"]
        print("    %-22s --%s--> %-22s ok=%s%s"
              % (row.get("from"), row.get("button"), row.get("page_after"), row.get("ok"), extra))
    return result


def sweep(server, skip):
    """逐页导航并核对落点，输出分类器在真实页面上的准确率。"""
    payload = json.loads(open(ROOT + "/maa-alas/graph/pages.json", encoding="utf-8").read())
    aliases = {name: info["alias_of"] for name, info in payload["pages"].items() if info.get("alias_of")}

    def canonical(name):
        return aliases.get(name, name)

    targets = [name for name in sorted(payload["pages"]) if name not in skip]
    ok, alias_ok, fail = [], [], []
    for index, target in enumerate(targets, 1):
        print("[%d/%d] %s" % (index, len(targets), target), flush=True)
        result = server.tool("maa_goto", {"target": target, "intent": "sweep " + target})
        if not (result.get("ok") and canonical(result.get("page")) == canonical(target)):
            go_home(server)
            result = server.tool("maa_goto", {"target": target, "intent": "sweep " + target})
        if result.get("ok") and canonical(result.get("page")) == canonical(target):
            if result.get("page") == target:
                ok.append(target)
                print("  ok", flush=True)
            else:
                alias_ok.append((target, result.get("page")))
                print("  ok alias=%s" % result.get("page"), flush=True)
        else:
            fail.append((target, result.get("page"), result.get("reason")))
            print("  FAIL page=%s reason=%s" % (result.get("page"), result.get("reason")), flush=True)
    print("passed %d/%d (exact %d, alias %d)" % (len(ok) + len(alias_ok), len(targets), len(ok), len(alias_ok)), flush=True)
    for target, page in alias_ok:
        print("  %-26s alias of %s" % (target, page), flush=True)
    for target, page, reason in fail:
        print("  %-26s landed=%-24s %s" % (target, page, reason), flush=True)
    return 0 if len(ok) + len(alias_ok) == len(targets) else 1


def dbg_recovery(fixture):
    """Deterministic replay of the bounded-recovery FAILURE path.

    The release MaaFramework runtime does not ship MaaDbgControlUnit.dll, so the
    real 'dbg' image-replay controller cannot be created. Instead we load the
    mock MaaFramework.dll (built by build.ps1) via --framework-dir: it always
    yields a non-PAGE_* node, i.e. classify stays page=null on every attempt,
    and taps/BACK are no-ops. maa_goto must therefore exhaust exactly 3 recovery
    attempts and return a degraded failure with a screenshot, never looping.

    `fixture` is kept as the documented doze/clock frame for a real dbg setup;
    the mock controller ignores it.
    """
    server = Server(controller="dbg", device=fixture, framework_dir=MOCK_FRAMEWORK)
    try:
        info = page(server)
        print("  initial page:", info.get("page"), "(expect None)")
        result = server.tool("maa_goto", {"target": "page_main_white", "intent": "dbg recovery replay"})
        print(json.dumps(result, ensure_ascii=False, indent=2))
        ok = (result.get("ok") is False
              and result.get("page") in ("", None)
              and result.get("degraded") is True
              and result.get("reason") == "page unknown after 3 recovery attempts"
              and result.get("recovery_attempts") == 3
              and bool(result.get("shot")))
        print("dbg_recovery:", "PASS" if ok else "FAIL")
        return 0 if ok else 1
    finally:
        server.close()


def main():
    argv = sys.argv[1:]
    if not argv:
        print(__doc__)
        print("usage: goto_check.py page | home | goto <target> | loop <n> <target> "
              "| sweep [skip ...] | bench [n] | dbg_recovery [doze.png]")
        return 2

    cmd = argv[0]
    if cmd == "dbg_recovery":
        fixture = argv[1] if len(argv) > 1 else (ROOT + "/episodes/doze_scaled.png")
        return dbg_recovery(fixture)

    server = Server()
    try:
        if cmd == "page":
            print(json.dumps(page(server), ensure_ascii=False, indent=2))
            return 0
        if cmd == "home":
            print(json.dumps(go_home(server), ensure_ascii=False, indent=2))
            return 0
        if cmd == "goto":
            result = one_goto(server, argv[1])
            return 0 if result.get("ok") else 1
        if cmd == "loop":
            rounds = int(argv[1])
            target = argv[2]
            passed = 0
            for index in range(rounds):
                print("[%d/%d]" % (index + 1, rounds))
                if one_goto(server, target).get("ok"):
                    passed += 1
                else:
                    print("  -> 失败，终止循环")
                    break
            print("passed %d/%d" % (passed, rounds))
            return 0 if passed == rounds else 1
        if cmd == "sweep":
            skip = set(argv[1:]) or {"page_unknown"}
            return sweep(server, skip)
        if cmd == "bench":
            rounds = int(argv[1]) if len(argv) > 1 else 10
            samples = []
            seen = {}
            for _ in range(rounds):
                start = time.perf_counter()
                info = page(server)
                samples.append((time.perf_counter() - start) * 1000)
                name = info.get("page")
                seen[name] = seen.get(name, 0) + 1
            samples.sort()
            print("rounds %d / probed %s" % (rounds, info.get("probes")))
            print("pages  %s" % seen)
            print("ms     min %.0f / median %.0f / p90 %.0f / max %.0f"
                  % (samples[0], samples[len(samples) // 2],
                     samples[min(len(samples) - 1, int(len(samples) * 0.9))], samples[-1]))
            return 0
        print("unknown command: %s" % cmd)
        return 2
    finally:
        server.close()


if __name__ == "__main__":
    sys.exit(main())
