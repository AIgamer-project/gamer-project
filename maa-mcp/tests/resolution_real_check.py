#!/usr/bin/env python3
"""分辨率适配：真机只读验收（不跑任何任务）。

只连真机、截一张图、查一次状态，核对「先设选项再报告」的顺序修复在真机上成立：
  - maa_connect 的 screenshot_target 必须带 applied=True（选项真被 set，
    而不是「截图前读不到 raw resolution 就放弃」）
  - 实拍宽高必须与 screenshot_target.target（若存在）一致
  - raw 若出现（status.raw_resolution / screenshot_target.raw），必须为正且
    彼此一致，即等于设备真实分辨率

路径全部走 path_discovery（不硬编码绝对路径），只用标准库；不点击、不跑
maa_task / maa_goto、不写 pipeline。真机依赖：MuMu 已启动并连接在 DEVICE。

用法：python maa-mcp/tests/resolution_real_check.py
退出码：0 全过 / 1 有失败或路径发现失败。
"""

import json
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from path_discovery import find_framework_dir, find_mumu_exe, find_resource_dir

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
DEVICE = os.environ.get("MAA_DEVICE", "127.0.0.1:16384")  # MuMu 默认 adb 地址（同 goto_check）

failures = []


def check(cond, what):
    print(("ok   " if cond else "FAIL ") + what)
    if not cond:
        failures.append(what)


class Server:
    def __init__(self, framework_dir):
        args = [str(EXE), "--framework-dir", str(framework_dir), "--transport", "stdio"]
        self.proc = subprocess.Popen(
            args, cwd=str(ROOT),
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace", bufsize=1,
        )
        self.seq = 0
        self._request("initialize", {
            "protocolVersion": "2024-11-05", "capabilities": {},
            "clientInfo": {"name": "resolution_real_check", "version": "1"},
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

    def tool(self, name, arguments):
        result = self._request("tools/call", {"name": name, "arguments": arguments})
        if result.get("isError"):
            text = "".join(p.get("text", "") for p in result.get("content", []))
            raise SystemExit("%s failed: %s" % (name, text))
        text = "".join(p.get("text", "") for p in result.get("content", []))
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
        print("resolution_real_check: 缺 %s（先跑 scripts/build.ps1）" % EXE, file=sys.stderr)
        return 1
    # framework / adb 是硬依赖；resource 缺失不阻断本只读检查（留空即可）。
    try:
        framework_dir = find_framework_dir()
        adb_path = find_mumu_exe("adb.exe")
    except RuntimeError as e:
        print("resolution_real_check: 路径发现失败: %s" % e, file=sys.stderr)
        return 1
    try:
        resource_dir = str(find_resource_dir(ROOT))
    except RuntimeError:
        resource_dir = ""

    s = Server(framework_dir)
    try:
        print("=== maa_connect（截图之前）===")
        conn = s.tool("maa_connect", {
            "controller": "adb",
            "device": DEVICE,
            "resource_path": resource_dir,
            "adb_path": str(adb_path),
        })
        conn_tgt = conn.get("screenshot_target") or {}
        print("screenshot_target = %s" % json.dumps(conn_tgt, ensure_ascii=False))
        check(conn_tgt.get("applied") is True,
              "connect screenshot_target.applied == True")

        print("=== maa_screenshot（触发首次截图）===")
        shot = s.tool("maa_screenshot", {"save": False})
        shot_w, shot_h = shot.get("width"), shot.get("height")
        print("实拍宽高 = %sx%s" % (shot_w, shot_h))

        print("=== maa_status（截图之后）===")
        st = s.tool("maa_status", {})
        raw = st.get("raw_resolution") or {}
        st_tgt = st.get("screenshot_target") or {}
        print("raw_resolution    = %s" % json.dumps(raw, ensure_ascii=False))
        print("screenshot_target = %s" % json.dumps(st_tgt, ensure_ascii=False))

        # 实拍宽高与 target（若存在，含 applied 后回填）一致。
        target = st_tgt.get("target") or conn_tgt.get("target") or {}
        if target:
            check(shot_w == target.get("width") and shot_h == target.get("height"),
                  "实拍宽高与 target 一致 (%sx%s == %sx%s)"
                  % (shot_w, shot_h, target.get("width"), target.get("height")))
        else:
            print("note: 无 target 字段，跳过实拍/target 一致性断言")

        # raw 若出现则等于设备真实分辨率：status.raw_resolution 是框架从设备
        # 读到的真实 raw，screenshot_target.raw 应与之一致，且都为正（非 0x0）。
        raws = [r for r in (raw, st_tgt.get("raw") or {})
                if isinstance(r, dict) and r.get("width") and r.get("height")]
        if raws:
            w0, h0 = raws[0]["width"], raws[0]["height"]
            check(all(r["width"] == w0 and r["height"] == h0 for r in raws),
                  "raw 一致且为正（=设备真实分辨率 %sx%s）" % (w0, h0))
        else:
            print("note: raw 未出现（截图前不可用属正常），跳过 raw 断言")
    finally:
        s.close()

    if failures:
        print("\nresolution_real_check: %d FAILURE(S)" % len(failures))
        return 1
    print("\nresolution_real_check: PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main())
