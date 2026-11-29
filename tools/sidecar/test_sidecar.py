# -*- coding: utf-8 -*-
"""宿主 + 侧车协议的自测：device-free，用假侧车驱动。

覆盖：正常任务、跨界坐标被拒、动作预算被拒、未知 op 不崩、超时。
"""
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
HOST = os.path.join(HERE, "host.py")

FAKE_PLUGIN = r'''
import sys, os, json, time
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
import protocol as P

OUT = sys.stdout
sys.stdout = sys.stderr

def call(op, **params):
    rid = P.Ids("p").next()
    OUT.write(P.encode({"t":"req","id":rid,"op":op,"params":params}).decode()); OUT.flush()
    while True:
        line = sys.stdin.readline()
        msg = P.decode(line.strip())
        if msg and msg.get("t") == "res" and msg.get("id") == rid:
            return msg

def main():
    mode = os.environ.get("FAKE_MODE", "ok")
    task = os.environ.get("SIDECAR_TASK", "t")
    OUT.write(P.encode({"t":"evt","op":"log","params":{"level":"info","msg":"start "+task}}).decode()); OUT.flush()
    shot = call("device.screenshot")
    assert shot["ok"] and shot["result"]["png_b64"]

    if mode == "ok":
        a = call("device.click", xy=[640, 360])
        assert a["ok"], a
        b = call("device.click", xy=[700, 400])
        assert b["ok"], b
        OUT.write(P.encode({"t":"res","id":"h1","ok":True,"result":{"steps":2}}).decode()); OUT.flush()
    elif mode == "oob":
        r = call("device.click", xy=[5000, 5000])
        OUT.write(P.encode({"t":"res","id":"h1","ok":False,"error":"refused: "+(r.get("error") or "")}).decode()); OUT.flush()
    elif mode == "budget":
        first = call("device.click", xy=[10, 10]); assert first["ok"], first
        second = call("device.click", xy=[20, 20])
        OUT.write(P.encode({"t":"res","id":"h1","ok":False,"error":"second refused: "+(second.get("error") or "")}).decode()); OUT.flush()
    elif mode == "unknown":
        r = call("device.nonexistent")
        OUT.write(P.encode({"t":"res","id":"h1","ok":False,"error":"unknown op -> "+str(r.get("error"))}).decode()); OUT.flush()
    elif mode == "spawn":
        import subprocess
        try:
            subprocess.run(["adb", "devices"], timeout=2)
            err = "spawn NOT blocked"
        except Exception as exc:
            err = "spawn blocked: " + type(exc).__name__
        OUT.write(P.encode({"t":"res","id":"h1","ok":"blocked" in err,"result":{"steps":0,"note":err}}).decode()); OUT.flush()
    elif mode == "hang":
        time.sleep(30)
        OUT.write(P.encode({"t":"res","id":"h1","ok":True,"result":{"steps":0}}).decode()); OUT.flush()

main()
'''


def setup(dirpath):
    manifest = {"name": "fake", "api": "sidecar-v2",
                "runtime": {"exec": [sys.executable, "fake_plugin.py"]},
                "capabilities": ["screenshot", "click"],
                "limits": {"max_actions": 4, "max_seconds": 30}}
    with open(os.path.join(dirpath, "manifest.json"), "w", encoding="utf-8") as fp:
        json.dump(manifest, fp)
    with open(os.path.join(dirpath, "fake_plugin.py"), "w", encoding="utf-8") as fp:
        fp.write(FAKE_PLUGIN)
    return os.path.join(dirpath, "manifest.json")


def run(manifest, mode, extra=()):
    env = dict(os.environ, FAKE_MODE=mode)
    proc = subprocess.run([sys.executable, HOST, "--manifest", manifest, "--task", "demo",
                           "--fake-device", "--max-seconds", "8"] + list(extra),
                          capture_output=True, text=True, encoding="utf-8", errors="replace",
                          env=env, timeout=120)
    line = next((l for l in proc.stdout.splitlines() if l.startswith("RESULT ")), "")
    return proc.returncode, (json.loads(line[7:]) if line else None), proc.stdout + proc.stderr


FAILED = []
COUNT = [0]
DEMO_MANIFEST = os.path.join(HERE, "executors", "demo", "manifest.json")


def check(name, cond, detail=""):
    COUNT[0] += 1
    if cond:
        print("PASS  %s" % name)
    else:
        print("FAIL  %s  %s" % (name, detail))
        FAILED.append(name)


def main():
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        manifest = setup(tmp)

        rc, out, log = run(manifest, "ok")
        check("正常任务 ok", rc == 0 and out and out["ok"], (str(out) + "\n" + log)[-800:])
        check("动作被计数", out and out["actions"] == 2, str(out))

        rc, out, log = run(manifest, "oob")
        check("越界点击被拒", out is not None and not out["ok"] and out["actions"] == 0, str(out))
        check("拒绝原因可读", "out of screen" in (out or {}).get("error", ""), str(out))

        rc, out, log = run(manifest, "budget", extra=("--max-actions", "1"))
        check("预算耗尽被拒", out is not None and not out["ok"] and out["actions"] == 1, str(out))
        check("预算标记", out is not None and out["budget_hit"] is True, str(out))

        rc, out, log = run(manifest, "unknown")
        check("未知 op 回 ok:false 不崩", out is not None and not out["ok"]
              and "unknown op" in (out or {}).get("error", ""), str(out))

        rc, out, log = run(manifest, "hang", extra=("--max-seconds", "2"))
        check("超时被宿主打断", out is not None and not out["ok"]
              and "timeout" in (out or {}).get("error", ""), str(out))

        # 沙箱：forbid_shell 之后 subprocess 必须抛
        probe = ("import sys; sys.path.insert(0, %r); from sandbox import forbid_shell; "
                 "forbid_shell(); import subprocess\n"
                 "try:\n subprocess.run(['adb','devices'])\n print('NOT-BLOCKED')\n"
                 "except Exception as exc: print('BLOCKED', type(exc).__name__)") % HERE
        proc = subprocess.run([sys.executable, "-c", probe], capture_output=True,
                              text=True, encoding="utf-8", errors="replace", timeout=60)
        check("侧车的 subprocess 被沙箱拦住", "BLOCKED" in proc.stdout, proc.stdout + proc.stderr)

        # 多开：两份实例清单，各自独立侧车进程与设备连接
        inst_path = os.path.join(tmp, "instances.json")
        with open(inst_path, "w", encoding="utf-8") as fp:
            json.dump({"instances": [
                {"id": "slot1", "serial": "emulator-5554"},
                {"id": "slot2", "serial": "127.0.0.1:7555"},
                {"id": "slot3", "serial": "127.0.0.1:7556"},
            ]}, fp)
        env = dict(os.environ, FAKE_MODE="ok")
        proc = subprocess.run([sys.executable, HOST, "--manifest", manifest, "--task", "demo",
                               "--fake-device", "--instances", inst_path, "--max-seconds", "10"],
                              capture_output=True, text=True, encoding="utf-8",
                              errors="replace", env=env, timeout=180)
        line = next((l for l in proc.stdout.splitlines() if l.startswith("RESULT ")), "")
        multi = json.loads(line[7:]) if line else None
        check("多开三实例全部 ok", bool(multi) and multi["ok"]
              and multi["instances"] == 3
              and all(r["ok"] for r in multi["results"]), str(multi)[:300])
        check("多开实例互不串", bool(multi)
              and {r["instance"] for r in multi["results"]} == {"slot1", "slot2", "slot3"},
              str(multi)[:300])

    # 通用性：非 ALAS 的最小侧车示例
    proc = subprocess.run([sys.executable, HOST, "--manifest", DEMO_MANIFEST, "--task", "demo",
                           "--fake-device", "--max-seconds", "20"],
                          capture_output=True, text=True, encoding="utf-8", errors="replace",
                          timeout=120)
    line = next((l for l in proc.stdout.splitlines() if l.startswith("RESULT ")), "")
    demo = json.loads(line[7:]) if line else None
    check("示例侧车（非 ALAS）跑通", bool(demo) and demo["ok"] and demo["steps"] == 2, str(demo)[:260])

    # 能力未声明 -> 宿主拒绝（fail-closed）
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp2:
        m = json.load(open(DEMO_MANIFEST, encoding="utf-8"))
        m["capabilities"] = ["screenshot", "click"]      # 去掉 key
        m["runtime"]["exec"] = [sys.executable,
                                os.path.join(HERE, "executors", "demo", "sidecar.py")]
        bad = os.path.join(tmp2, "manifest.json")
        with open(bad, "w", encoding="utf-8") as fp:
            json.dump(m, fp)
        proc = subprocess.run([sys.executable, HOST, "--manifest", bad, "--task", "demo",
                               "--fake-device", "--max-seconds", "20"],
                              capture_output=True, text=True, encoding="utf-8",
                              errors="replace", timeout=120)
        line = next((l for l in proc.stdout.splitlines() if l.startswith("RESULT ")), "")
        denied = json.loads(line[7:]) if line else None
        check("未声明能力被宿主拒绝", bool(denied) and "未在清单 capabilities" in str(denied),
              str(denied)[:260])

    # 清单校验
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp3:
        bad2 = os.path.join(tmp3, "manifest.json")
        with open(bad2, "w", encoding="utf-8") as fp:
            json.dump({"name": "broken", "api": "sidecar-v2"}, fp)
        proc = subprocess.run([sys.executable, HOST, "--manifest", bad2, "--describe"],
                              capture_output=True, text=True, encoding="utf-8",
                              errors="replace", timeout=60)
        check("坏清单被校验拦下", proc.returncode == 2 and "runtime.exec" in proc.stdout,
              proc.stdout[-200:])

    proc = subprocess.run([sys.executable, HOST, "--manifest", DEMO_MANIFEST, "--describe"],
                          capture_output=True, text=True, encoding="utf-8",
                          errors="replace", timeout=60)
    desc = json.loads(proc.stdout[len("RESULT "):]) if proc.stdout.startswith("RESULT ") else None
    check("--describe 报能力与任务", bool(desc) and desc["valid"]
          and "device.key" in desc["allowed_ops"], str(desc)[:200])

    print("sidecar_test: %s  (%d checks)" % ("PASS" if not FAILED else "FAIL", COUNT[0]))
    return 0 if not FAILED else 1


if __name__ == "__main__":
    sys.exit(main())
