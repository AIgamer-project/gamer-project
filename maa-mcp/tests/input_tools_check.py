#!/usr/bin/env python3
"""P1 输入原语的 MCP 端到端验收（mock 框架，无设备）。

验的是「工具层」而不是 Session 层：
  - 缺参数必须变成 isError，不能再静默填默认值（这是本层的核心回归点）
  - 三个新工具正常调用时返回体字段齐全、带 elapsed_ms
  - 现有四个工具能回显实际执行参数

用法：python maa-mcp/tests/input_tools_check.py
退出码：0 全过 / 1 有失败 / 2 缺 exe。
"""

import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
MOCK = ROOT / "maa-mcp" / "tests" / "mock"

failures = []


def check(cond, what):
    if cond:
        print("ok   %s" % what)
    else:
        print("FAIL %s" % what)
        failures.append(what)


class Server:
    def __init__(self):
        args = [str(EXE), "--framework-dir", str(MOCK), "--transport", "stdio"]
        self.proc = subprocess.Popen(
            args, cwd=str(ROOT),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace", bufsize=1,
        )
        self.seq = 0
        self._request("initialize", {
            "protocolVersion": "2024-11-05", "capabilities": {},
            "clientInfo": {"name": "input_tools_check", "version": "1"},
        })
        self._notify("notifications/initialized")
        self.tool("maa_connect", {
            "controller": "adb", "device": "mock-device",
            "resource_path": str(MOCK),
        })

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

    def raw(self, name, arguments):
        """返回 (is_error, text)。"""
        result = self._request("tools/call", {"name": name, "arguments": arguments})
        text = "".join(p.get("text", "") for p in result.get("content", []))
        return bool(result.get("isError")), text

    def tool(self, name, arguments):
        is_error, text = self.raw(name, arguments)
        if is_error:
            return {"_error": text}
        try:
            return json.loads(text)
        except json.JSONDecodeError:
            return {"_raw": text}

    def close(self):
        try:
            self.proc.stdin.close()
        except Exception:
            pass
        try:
            self.proc.wait(timeout=20)
        except Exception:
            self.proc.kill()


def main():
    if not EXE.exists():
        print("input_tools_check: 缺 %s（先跑 scripts/build.ps1）" % EXE, file=sys.stderr)
        return 2

    s = Server()
    try:
        print("=== 缺参数必须 isError（不许静默填默认）===")
        for name, args, label in [
            ("maa_click", {"y": 10}, "maa_click 缺 x"),
            ("maa_click", {"x": 10}, "maa_click 缺 y"),
            ("maa_key", {}, "maa_key 缺 keycode"),
            ("maa_swipe", {"x1": 1, "y1": 2, "x2": 3, "y2": 4}, "maa_swipe 缺 duration"),
            ("maa_input_text", {"text": ""}, "maa_input_text 空串"),
            ("maa_long_press", {"x": 1, "y": 2, "long_press_ms": 0}, "maa_long_press ms=0"),
            ("maa_drag", {"x1": 1, "y1": 2, "x2": 3, "y2": 4, "steps": 0, "ms": 10},
             "maa_drag steps=0"),
            ("maa_drag", {"x1": 1, "y1": 2, "x2": 3, "y2": 4, "steps": 4, "ms": -1},
             "maa_drag ms<0"),
            ("maa_drag", {"x1": 1, "y1": 2, "x2": 3, "y2": 4, "steps": 4, "ms": 10001},
             "maa_drag ms>10000"),
            ("maa_drag", {"x1": 1, "y1": 2, "x2": 3, "y2": 4, "ms": 10},
             "maa_drag 缺 steps"),
            ("maa_long_press", {"x": 1, "y": 2, "long_press_ms": 10001},
             "maa_long_press ms>10000"),
        ]:
            err, text = s.raw(name, args)
            check(err, "%s -> isError (%s)" % (label, text[:70]))

        print("=== 正常调用：返回体回显 + elapsed_ms ===")
        r = s.tool("maa_click", {"x": 100, "y": 200})
        check(r.get("clicked") is True and r.get("x") == 100 and r.get("y") == 200,
              "maa_click echoes x/y")
        check("elapsed_ms" in r, "maa_click has elapsed_ms")

        r = s.tool("maa_long_press", {"x": 640, "y": 360, "long_press_ms": 20})
        check(r.get("pressed") is True and r.get("long_press_ms") == 20,
              "maa_long_press echoes long_press_ms")

        r = s.tool("maa_scroll", {"dx": -3, "dy": 7})
        check(r.get("scrolled") is True and r.get("dx") == -3 and r.get("dy") == 7,
              "maa_scroll echoes dx/dy")

        r = s.tool("maa_drag", {"x1": 1, "y1": 2, "x2": 30, "y2": 40, "steps": 3, "ms": 30})
        check(r.get("dragged") is True and r.get("steps") == 3,
              "maa_drag echoes steps")
        check(r.get("from_x") == 1 and r.get("from_y") == 2
              and r.get("to_x") == 30 and r.get("to_y") == 40,
              "maa_drag echoes from/to points")
        check(r.get("ms") == 30 and "elapsed_ms" in r, "maa_drag echoes ms + elapsed_ms")

        r = s.tool("maa_swipe", {"x1": 1, "y1": 2, "x2": 3, "y2": 4, "duration": 100})
        check(r.get("swiped") is True and r.get("duration_ms") == 100,
              "maa_swipe echoes duration_ms")
        check(r.get("from_x") == 1 and r.get("from_y") == 2
              and r.get("to_x") == 3 and r.get("to_y") == 4,
              "maa_swipe echoes from/to points")
        check("elapsed_ms" in r, "maa_swipe has elapsed_ms")

        r = s.tool("maa_key", {"keycode": 4})
        check(r.get("pressed") is True and r.get("keycode") == 4, "maa_key echoes keycode")
        check("elapsed_ms" in r, "maa_key has elapsed_ms")

        r = s.tool("maa_input_text", {"text": "abc"})
        check(r.get("input") is True and r.get("length") == 3, "maa_input_text echoes length")
        check("elapsed_ms" in r, "maa_input_text has elapsed_ms")

        print("=== 截图目标已显式设定（P1）===")
        r = s.tool("maa_connect", {
            "controller": "adb", "device": "mock-device", "resource_path": str(MOCK),
        })
        tgt = r.get("screenshot_target") or {}
        check(tgt.get("mode") == "short_side_720", "connect reports screenshot_target.mode")
        # aspect_ok 只能"截图之后"才算得出来（raw 分辨率在首次截图前不可用），
        # 所以这条断言挪到下方 status 段，不在 connect 阶段断言。

        print("=== 分辨率适配：截图前 / 截图后 两条路径 ===")
        # 门闩：mock 的 GetResolution 现在模拟真机顺序依赖（首次截图前返回
        # false/0x0）。下面的 connect 发生在任何截图之前，即 has_raw=false 状态：
        # 选项仍必须被 set、且不能因读不到分辨率就报 "cannot read raw resolution"。
        check(tgt.get("applied") is True,
              "connect screenshot_target.applied is True (option really set)")
        check("cannot read raw resolution" not in json.dumps(tgt),
              "connect(before screencap) reports no 'cannot read raw resolution' error (note allowed)")

        # 截图之后：maa_screenshot 触发 PostScreencap，门闩翻转，
        # maa_status 应能拿到 raw / target 分辨率 1280x720。
        s.tool("maa_screenshot", {"save": False})
        st = s.tool("maa_status", {})
        st_tgt = st.get("screenshot_target") or {}
        res_candidates = [
            st.get("raw_resolution") or {},
            st_tgt.get("raw") or {},
            st_tgt.get("target") or {},
        ]
        check(any(c.get("width") == 1280 and c.get("height") == 720 for c in res_candidates),
              "after screencap, status exposes raw/target resolution 1280x720")
        check(st_tgt.get("aspect_ok") is True,
              "after screencap, status reports aspect_ok (raw==target aspect)")
    finally:
        s.close()

    if failures:
        print("\ninput_tools_check: %d FAILURE(S)" % len(failures))
        return 1
    print("\ninput_tools_check: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
