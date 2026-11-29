# -*- coding: utf-8 -*-
"""宿主 + 插件契约的自测：device-free，用假插件驱动。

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
    task = os.environ.get("PLUGIN_TASK", "t")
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
    elif mode == "hang":
        time.sleep(30)
        OUT.write(P.encode({"t":"res","id":"h1","ok":True,"result":{"steps":0}}).decode()); OUT.flush()

main()
'''


def setup(dirpath):
    manifest = {"name": "fake", "api": "plugin-v1", "exec": [sys.executable, "fake_plugin.py"],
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

    print("plugin_host_test: %s  (%d checks)" % ("PASS" if not FAILED else "FAIL", COUNT[0]))
    return 0 if not FAILED else 1


if __name__ == "__main__":
    sys.exit(main())
