# -*- coding: utf-8 -*-
"""侧车宿主：把 ALAS 这类大东西当"扩展"跑。

宿主拥有设备/预算/安全/台账；侧车只执行自己的任务逻辑，通过 JSONL RPC 请求设备动作。
用法：
    python host.py --manifest executors/alas/manifest.json --task freebies --max-seconds 240
    python host.py --manifest <manifest> --task <t> --fake-device      # device-free 自测
输出最后一行：RESULT {...}
"""
import argparse
import base64
import json
import os
import queue
import signal
import struct
import subprocess
import sys
import threading
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import protocol as P  # noqa: E402
import manifest_schema as schema  # noqa: E402

SCREEN = (1280, 720)
KEYCODES = {"back": 4, "home": 3, "menu": 82, "enter": 66, "power": 26}


# ---------------------------------------------------------------- 设备后端
def _tiny_png():
    """1x1 透明 PNG：fake 设备只要求"能拿到字节"，不解码。"""
    def chunk(tag, data):
        return (struct.pack(">I", len(data)) + tag + data
                + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff))
    ihdr = struct.pack(">IIBBBBB", 1, 1, 8, 6, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
            + chunk(b"IDAT", zlib.compress(b"\x00\x00\x00\x00\x00")) + chunk(b"IEND", b""))


class FakeDevice(object):
    def __init__(self):
        self.png = _tiny_png()
        self.actions = []

    def screenshot(self):
        return self.png

    def click(self, xy):
        self.actions.append(("click", list(xy)))

    def swipe(self, frm, to, ms):
        self.actions.append(("swipe", list(frm), list(to), ms))

    def app(self, action):
        self.actions.append(("app", action))
        return {"running": action != "stop"}

    def key(self, code):
        self.actions.append(("key", code))

    def long_press(self, xy, ms):
        self.actions.append(("long_press", list(xy), ms))

    def text(self, s):
        self.actions.append(("text", s))


class AdbDevice(object):
    def __init__(self, adb, serial):
        self.adb, self.serial = adb, serial
        self.actions = []
        self.package = self.activity = None
        # MuMu 的 adbd 端口会变（16384 → 7555/emulator-5554 都出现过）：
        # 指定的 serial 不在线时，自动落到唯一在线设备，避免"设备 not found"。
        try:
            out = subprocess.run([adb, "devices"], capture_output=True, timeout=20).stdout
            online = [ln.split()[0] for ln in out.decode("utf-8", "ignore").splitlines()
                      if ln.strip() and "device" in ln and "offline" not in ln]
            online = [s for s in online if s != "List"]
            if self.serial not in online and online:
                preferred = next((s for s in online if s.startswith("emulator-")), online[0])
                print("[host] serial %r 不在线，改用 %r" % (self.serial, preferred), file=sys.stderr)
                self.serial = preferred
        except Exception as exc:
            print("[host] adb devices 探测失败: %s" % exc, file=sys.stderr)

    def _run(self, *args, timeout=40):
        return subprocess.run([self.adb, "-s", self.serial] + list(args),
                              capture_output=True, timeout=timeout)

    def screenshot(self):
        for attempt in range(3):
            proc = self._run("exec-out", "screencap", "-p")
            out = proc.stdout
            if out.startswith(b"\x89PNG"):
                return out
            if attempt == 2:
                raise RuntimeError("screencap 失败（%d 字节, %s）"
                                   % (len(out), proc.stderr.decode("utf-8", "ignore")[:120]))
            time.sleep(0.5)
        return out

    def click(self, xy):
        self._run("shell", "input", "tap", str(int(xy[0]), ), str(int(xy[1])))
        self.actions.append(("click", list(xy)))

    def swipe(self, frm, to, ms):
        self._run("shell", "input", "swipe", str(int(frm[0])), str(int(frm[1])),
                  str(int(to[0])), str(int(to[1])), str(int(ms)))
        self.actions.append(("swipe", list(frm), list(to), ms))

    def key(self, code):
        self._run("shell", "input", "keyevent", str(int(code)))
        self.actions.append(("key", int(code)))

    def long_press(self, xy, ms):
        self._run("shell", "input", "swipe", str(int(xy[0])), str(int(xy[1])),
                  str(int(xy[0])), str(int(xy[1])), str(int(ms)))
        self.actions.append(("long_press", list(xy), ms))

    def text(self, s):
        safe = str(s).replace(" ", "%s")
        self._run("shell", "input", "text", safe)
        self.actions.append(("text", str(s)))

    def app(self, action):
        raw = self._run("shell", "dumpsys", "window").stdout
        running = b"mCurrentFocus" in raw
        if action == "stop":
            self._run("shell", "am", "force-stop", self.package)
        elif action == "start":
            self._run("shell", "am", "start", "-n", "%s/%s" % (self.package, self.activity))
        self.actions.append(("app", action))
        return {"running": running if action == "running" else (action == "start")}


# ---------------------------------------------------------------- 宿主
class Host(object):
    def __init__(self, manifest, device, dry=False, max_actions=400, verbose=False,
                 instance="default", config_name=None):
        self.instance = instance
        self.config_name = config_name
        self.manifest = manifest
        self.device = device
        self.dry = dry
        self.max_actions = max_actions
        self.verbose = verbose
        self.actions = 0
        self.logs = []
        self.budget_hit = False
        self.keys = 0
        self.allowed_ops = schema.ops_for(manifest)
        limits = manifest.get("limits") or {}
        self.max_key_events = int(limits.get("max_key_events", 50))

    def _serve_device(self, msg, payload):
        op = msg.get("op", "")
        params = msg.get("params") or {}
        if op not in self.allowed_ops:
            return False, None, ("op %r 未在清单 capabilities 中声明（允许：%s）"
                                 % (op, ", ".join(sorted(self.allowed_ops))))
        if op == "device.screenshot":
            png = self.device.screenshot()
            return True, {"png_b64": base64.b64encode(png).decode("ascii"),
                          "size": list(SCREEN)}, None
        if op == "device.click":
            xy = params.get("xy") or [0, 0]
            x, y = int(xy[0]), int(xy[1])
            if not (0 <= x < SCREEN[0] and 0 <= y < SCREEN[1]):
                return False, None, "click out of screen: %r" % (xy,)
            if self.actions >= self.max_actions:
                self.budget_hit = True
                return False, None, "action budget exhausted (%d)" % self.max_actions
            self.actions += 1
            if not self.dry:
                self.device.click((x, y))
            return True, {"clicked": not self.dry, "xy": [x, y]}, None
        if op == "device.swipe":
            if self.actions >= self.max_actions:
                self.budget_hit = True
                return False, None, "action budget exhausted"
            self.actions += 1
            frm = params.get("from") or [0, 0]
            to = params.get("to") or [0, 0]
            if not self.dry:
                self.device.swipe(frm, to, params.get("ms", 400))
            return True, {"swiped": not self.dry}, None
        if op == "device.app":
            action = params.get("action", "running")
            pkg = params.get("package")
            allow = (self.manifest.get("device") or {}).get("package")
            if pkg and allow and pkg != allow:
                return False, None, "package %r 不在清单允许范围（%r）" % (pkg, allow)
            return True, self.device.app(action), None
        if op == "device.key":
            name = params.get("name")
            code = params.get("code", KEYCODES.get((name or "").lower(), 0))
            if not code:
                return False, None, "未知按键 %r（可用：%s）" % (name, ", ".join(KEYCODES))
            if self.keys >= self.max_key_events:
                return False, None, "按键预算耗尽（%d）" % self.max_key_events
            self.keys += 1
            if not self.dry:
                self.device.key(code)
            return True, {"key": code, "sent": not self.dry}, None
        if op == "device.long_press":
            xy = params.get("xy") or [0, 0]
            x, y = int(xy[0]), int(xy[1])
            if not (0 <= x < SCREEN[0] and 0 <= y < SCREEN[1]):
                return False, None, "long_press out of screen"
            if self.actions >= self.max_actions:
                self.budget_hit = True
                return False, None, "action budget exhausted"
            self.actions += 1
            if not self.dry:
                self.device.long_press((x, y), params.get("ms", 800))
            return True, {"long_pressed": not self.dry}, None
        if op == "device.text":
            value = str(params.get("text", ""))[:120]
            if self.actions >= self.max_actions:
                self.budget_hit = True
                return False, None, "action budget exhausted"
            self.actions += 1
            if not self.dry:
                self.device.text(value)
            return True, {"typed": not self.dry}, None
        return False, None, "unknown op %s" % op

    def run(self, task, args, max_seconds):
        runtime = self.manifest.get("runtime") or {}
        exe = [str(x) for x in runtime.get("exec") or self.manifest.get("exec") or []]
        cwd = os.path.join(os.path.dirname(os.path.abspath(self.manifest["_path"])),
                           runtime.get("cwd") or self.manifest.get("cwd") or ".")
        env = dict(os.environ)
        env["SIDECAR_TASK"] = task
        env["INSTANCE_ID"] = self.instance
        if self.config_name:
            env["INSTANCE_CONFIG"] = self.config_name
        # 契约包（protocol.py）随宿主一起供给侧车，侧车不必猜宿主路径
        env["PYTHONPATH"] = HERE + (os.pathsep + env["PYTHONPATH"] if env.get("PYTHONPATH") else "")
        env.pop("PROJDB_DB", None)
        proc = subprocess.Popen(exe, cwd=cwd, env=env, stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=False, bufsize=0)
        q = queue.Queue()
        tail = []

        def pump_out():
            for raw in iter(proc.stdout.readline, b""):
                line = raw.decode("utf-8", "replace").strip()
                if line:
                    tail.append(line)
                    q.put(("msg", line))

        def pump_err():
            for raw in iter(proc.stderr.readline, b""):
                text = raw.decode("utf-8", "replace").rstrip()
                tail.append(text)
                if self.verbose:
                    print("[sidecar-err] " + text, file=sys.stderr)

        for fn in (pump_out, pump_err):
            threading.Thread(target=fn, daemon=True).start()

        ids = P.Ids("h")
        run_id = "h1"
        P.send = None  # 只用下面的 write()
        write = lambda m: (proc.stdin.write(P.encode(m)), proc.stdin.flush())
        write({"t": "req", "id": run_id, "op": "run", "task": task, "params": args})

        result = {"ok": False, "done": False, "steps": 0, "error": None, "task": task}
        deadline = time.time() + max_seconds
        while True:
            remain = deadline - time.time()
            if remain <= 0:
                result["error"] = "timeout %ds" % max_seconds
                try:
                    write({"t": "req", "id": "h_cancel", "op": "cancel", "params": {}})
                except Exception:
                    pass
                break
            try:
                kind, line = q.get(timeout=min(remain, 1.0))
            except queue.Empty:
                if proc.poll() is not None and q.empty():
                    result["error"] = result["error"] or "sidecar exited (%s)" % proc.returncode
                    break
                continue
            if self.verbose and kind == "msg":
                print("[host] <- " + line[:200], file=sys.stderr)
            if kind != "msg":
                continue
            msg = P.decode(line)
            if msg is None:
                continue
            if msg.get("t") == "req":
                ok, payload, error = self._serve_device(msg, None)
                write(P.res(msg.get("id"), ok, payload, error))
            elif msg.get("t") == "evt":
                op = msg.get("op")
                params = msg.get("params") or {}
                if op == "log":
                    self.logs.append((params.get("level", "info"), params.get("msg", "")))
                    print("[sidecar] %s" % params.get("msg", ""), file=sys.stderr)
                continue
            elif msg.get("t") == "res" and msg.get("id") == run_id:
                payload = msg.get("result") or {}
                result.update({"ok": bool(msg.get("ok")), "done": True,
                               "steps": payload.get("steps", len(self.logs)),
                               "error": msg.get("error")})
                if payload.get("elapsed_s") is not None:
                    result["elapsed_s"] = payload["elapsed_s"]
                break

        try:
            proc.stdin.close()
        except Exception:
            pass
        if proc.poll() is None:
            try:
                proc.terminate()
                proc.wait(timeout=5)
            except Exception:
                proc.kill()
        result["actions"] = self.actions
        result["budget_hit"] = self.budget_hit
        result["exit"] = proc.returncode
        result["instance"] = self.instance
        result["tail"] = tail[-6:]
        return result


def write_ledger(path, task, ok, steps, instance="default"):
    entry_key = "%s|sidecar:alas:%s|%s" % (time.strftime("%Y-%m-%d"), instance, task)
    data = {"schema": 2, "entries": {}}
    if os.path.isfile(path):
        try:
            with open(path, encoding="utf-8") as fp:
                data = json.load(fp)
        except ValueError:
            data = {"schema": 2, "entries": {}}
    data.setdefault("entries", {})[entry_key] = {
        "outcome": "reached" if ok else "failed",
        "ts": int(time.time() * 1000),
        "steps": steps,
    }
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as fp:
        json.dump(data, fp, ensure_ascii=False, indent=2)


def main():
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8", errors="replace")
        except Exception:
            pass
    ap = argparse.ArgumentParser()
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--task", default=None, help="要跑的任务；--describe 时可不填")
    ap.add_argument("--describe", action="store_true", help="只打印清单能力与任务表，不跑")
    ap.add_argument("--max-actions", type=int, default=400)
    ap.add_argument("--max-seconds", type=int, default=900)
    ap.add_argument("--dry", action="store_true", help="只发动作不真点")
    ap.add_argument("--fake-device", action="store_true", help="device-free 自测")
    ap.add_argument("--adb", default=os.environ.get("ALAS_ADB") or r"D:\MuMu Player 12\nx_main\adb.exe")
    ap.add_argument("--serial", default=os.environ.get("ALAS_SERIAL") or "127.0.0.1:16384")
    ap.add_argument("--package", default=os.environ.get("ALAS_PACKAGE") or "com.bilibili.azurlane")
    ap.add_argument("--activity", default="com.manjuu.azurlane.MainActivity")
    ap.add_argument("--instances", default=None, help="多开实例清单 JSON")
    ap.add_argument("--ledger", default=None)
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    manifest = schema.load(args.manifest)
    manifest["_path"] = args.manifest
    ok, errors = schema.validate(manifest)
    if args.describe:
        info = schema.describe(manifest)
        print("RESULT " + json.dumps(info, ensure_ascii=False))
        return 0 if ok else 2
    if not ok:
        print("RESULT " + json.dumps({"ok": False, "errors": errors}, ensure_ascii=False))
        return 2
    if not args.task:
        print("RESULT " + json.dumps({"ok": False, "error": "--task 必填（或用 --describe）"}))
        return 2

    # 实例清单：--instances 文件 > 单个 --serial
    if args.instances:
        with open(args.instances, encoding="utf-8") as fp:
            instances = json.load(fp)
        if isinstance(instances, dict):
            instances = instances.get("instances", [])
    else:
        instances = [{"id": "default", "serial": args.serial,
                      "package": args.package, "activity": args.activity,
                      "config": None}]

    limits = manifest.get("limits") or {}
    max_seconds = min(args.max_seconds, int(limits.get("max_seconds", args.max_seconds)))

    def run_one(inst):
        if args.fake_device:
            device = FakeDevice()
        else:
            device = AdbDevice(args.adb, inst.get("serial") or args.serial)
            device.package = inst.get("package") or args.package
            device.activity = inst.get("activity") or args.activity
        host = Host(manifest, device, dry=args.dry, max_actions=args.max_actions,
                    verbose=args.verbose, instance=inst.get("id", "default"),
                    config_name=inst.get("config"))
        result = host.run(args.task, {"dry": args.dry}, max_seconds)
        result["serial"] = getattr(device, "serial", inst.get("serial"))
        if args.ledger and not args.fake_device:
            write_ledger(args.ledger, args.task, result["ok"], result["steps"],
                         inst.get("id", "default"))
            result["ledger"] = args.ledger
        return result

    if len(instances) == 1:
        results = [run_one(instances[0])]
    else:
        # 多开：每个实例一个独立侧车进程 + 独立 adb 连接，互不共享状态
        from concurrent.futures import ThreadPoolExecutor
        with ThreadPoolExecutor(max_workers=len(instances)) as pool:
            results = [f.result() for f in
                       [pool.submit(run_one, inst) for inst in instances]]

    if len(results) == 1:
        result = results[0]
        print("RESULT " + json.dumps(result, ensure_ascii=False))
        return 0 if result["ok"] else 1

    summary = {"ok": all(r["ok"] for r in results), "task": args.task,
               "instances": len(results), "results": results}
    print("RESULT " + json.dumps(summary, ensure_ascii=False))
    return 0 if summary["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
