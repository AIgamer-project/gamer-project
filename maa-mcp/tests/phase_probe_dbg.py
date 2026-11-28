#!/usr/bin/env python3
"""P1：用 dbg 回放控制器在**真框架 + 真模板**上量 t_capture / t_classify。

为什么需要它：`episodes/` 的历史 trace 只有 `cost_ms`，没有分段字段；而"53 页匹配
到底多少毫秒"存在 20.35 ms（cv2 微基准）与 705 ms（回归斜率）两种结论，差 35 倍。
本脚本用 MaaFramework 自带的 **dbg 控制器**（把目录里的图片循环当作屏幕，点击是
no-op，`MaaController.h:93-101`），因此：

  - 不需要设备、不需要 adb；
  - 页面判定走的是**真框架**的 `PAGE_CLASSIFY` 链，不是我复现的近似；
  - `capture_ms` 是"读盘"而不是"adb screencap"，所以它只能作为**下界**，
    `classify_ms` 才是可与真机直接对比的那一段。

用法：
    python maa-mcp/tests/phase_probe_dbg.py -n 30
    python maa-mcp/tests/phase_probe_dbg.py --json
退出码：0 成功 / 2 缺 exe 或缺图。
"""

import argparse
import json
import shutil
import statistics
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from path_discovery import find_framework_dir

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "maa-mcp" / "build" / "maa_mcp_server.exe"
RESOURCE = ROOT / "tools" / "alas2maa" / "out"
FRAMEWORK_REAL = Path(find_framework_dir())


class Server:
    def __init__(self, framework_dir, controller, device, resource):
        self.proc = subprocess.Popen(
            [str(EXE), "--framework-dir", str(framework_dir), "--transport", "stdio"],
            cwd=str(ROOT), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=subprocess.PIPE, text=True, encoding="utf-8", errors="replace", bufsize=1,
        )
        self.seq = 0
        self._request("initialize", {
            "protocolVersion": "2024-11-05", "capabilities": {},
            "clientInfo": {"name": "phase_probe_dbg", "version": "1"},
        })
        self.proc.stdin.write(json.dumps({"jsonrpc": "2.0", "method": "notifications/initialized"}) + "\n")
        self.proc.stdin.flush()
        self.connect = self.tool("maa_connect", {
            "controller": controller, "device": device, "resource_path": str(resource),
        })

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
        text = "".join(p.get("text", "") for p in result.get("content", []))
        if result.get("isError"):
            raise SystemExit("%s failed: %s" % (name, text))
        try:
            return json.loads(text)
        except json.JSONDecodeError:
            return {"raw": text}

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


def pick_screenshot():
    for path in sorted((ROOT / "episodes").glob("ep_*/shots/*.png")):
        if path.is_file():
            return path
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-n", "--calls", type=int, default=30)
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    if not EXE.exists():
        print("phase_probe_dbg: 缺 %s" % EXE, file=sys.stderr)
        return 2
    shot = pick_screenshot()
    if shot is None:
        print("phase_probe_dbg: episodes/ 下找不到截图", file=sys.stderr)
        return 2
    if not (FRAMEWORK_REAL / "MaaFramework.dll").exists():
        print("phase_probe_dbg: 缺真 MaaFramework.dll（%s）" % FRAMEWORK_REAL, file=sys.stderr)
        return 2

    workdir = Path(tempfile.mkdtemp(prefix="maa_dbg_"))
    try:
        # dbg 控制器每取一次截图就换下一张；放同一张的多个副本，保证画面稳定。
        for i in range(args.calls + 5):
            shutil.copyfile(shot, workdir / ("%04d.png" % i))

        server = Server(FRAMEWORK_REAL, "dbg", str(workdir), RESOURCE)
        try:
            if not server.connect.get("connected"):
                print("phase_probe_dbg: connect(dbg) 失败: %s" % server.connect, file=sys.stderr)
                return 2
            server.tool("maa_page", {})  # 预热
            rows = []
            for _ in range(args.calls):
                page = server.tool("maa_page", {})
                rows.append((page.get("capture_ms") or 0, page.get("classify_ms") or 0))
        finally:
            server.close()
    finally:
        shutil.rmtree(workdir, ignore_errors=True)

    caps = [r[0] for r in rows]
    clas = [r[1] for r in rows]
    summary = {
        "calls": args.calls,
        "controller": "dbg (读盘，非 adb)",
        "screenshot": str(shot.relative_to(ROOT)),
        "capture_ms": {
            "p50": percentile(caps, 50), "p90": percentile(caps, 90),
            "mean": round(statistics.fmean(caps), 2),
        },
        "classify_ms": {
            "p50": percentile(clas, 50), "p90": percentile(clas, 90),
            "mean": round(statistics.fmean(clas), 2),
        },
        "note": "capture 是读盘下界；classify 是真框架真模板，可直接与真机对比",
    }
    if args.json:
        print(json.dumps(summary, ensure_ascii=False, indent=2))
        return 0
    print("=== dbg 回放下的四段计时（%d 次 maa_page）===" % args.calls)
    print("截图来源 = %s（controller = dbg，读盘）" % summary["screenshot"])
    print("capture_ms  p50=%s  p90=%s  mean=%s  ← 读盘下界，真机 adb 会更慢"
          % (summary["capture_ms"]["p50"], summary["capture_ms"]["p90"], summary["capture_ms"]["mean"]))
    print("classify_ms p50=%s  p90=%s  mean=%s  ← 真框架 + 53 页链，可比真机"
          % (summary["classify_ms"]["p50"], summary["classify_ms"]["p90"], summary["classify_ms"]["mean"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
