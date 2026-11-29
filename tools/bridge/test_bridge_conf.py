# -*- coding: utf-8 -*-
"""桥的 device-free 断言：任务表解析、路径解析、bridge.json 生成、--check 输出。

不连设备、不 import cv2。失败即非零退出。
"""
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import bridge_conf  # noqa: E402
import registry  # noqa: E402

FAILED = []
CHECKS = [0]


def check(name, cond, detail=""):
    CHECKS[0] += 1
    if cond:
        print("PASS  %s" % name)
    else:
        print("FAIL  %s  %s" % (name, detail))
        FAILED.append(name)


def main():
    conf = bridge_conf.defaults()
    check("alas_root 解析到含 alas.py 的目录",
          os.path.isfile(os.path.join(conf["alas_root"], "alas.py")), conf["alas_root"])

    tasks = registry.load(conf["alas_root"])
    check("可桥接任务 >= 40", len(tasks) >= 40, "n=%d" % len(tasks))
    for name in ("commission", "daily", "exercise", "dorm", "freebies"):
        check("任务表含 %s" % name, name in tasks)
    for name, (mod, cls) in tasks.items():
        if not (mod.startswith("module.") and cls[:1].isupper()):
            check("任务表形状合法 %s" % name, False, "%s/%s" % (mod, cls))
            break

    with tempfile.TemporaryDirectory() as tmp:
        conf2 = dict(conf, config="bridge_selftest")
        dst, err = bridge_conf.ensure_bridge_config(conf2)
        check("bridge.json 生成成功", dst is not None and err is None, str(err))
        if dst:
            data = json.load(open(dst, encoding="utf-8"))
            emu = data["Alas"]["Emulator"]
            check("Serial 写入", emu["Serial"] == conf["serial"], emu["Serial"])
            check("ScreenshotMethod=ADB", emu["ScreenshotMethod"] == "ADB", emu["ScreenshotMethod"])
            os.remove(dst)

    proc = subprocess.run([sys.executable, os.path.join(HERE, "bridge_live.py"), "--check"],
                          capture_output=True, text=True, encoding="utf-8", errors="replace",
                          timeout=120)
    check("--check 退出码 0", proc.returncode == 0, proc.stderr[-300:])
    line = next((l for l in proc.stdout.splitlines() if l.startswith("RESULT")), "")
    check("--check 输出 RESULT 行", bool(line))
    if line:
        payload = json.loads(line[len("RESULT "):])
        check("--check 任务数 >= 40", payload["tasks"] >= 40, str(payload["tasks"]))
        check("--check 无配置错误", payload["config_error"] is None, str(payload["config_error"]))

    print("bridge_conf_test: %s  (%d checks)" % ("PASS" if not FAILED else "FAIL", CHECKS[0]))
    return 0 if not FAILED else 1


if __name__ == "__main__":
    sys.exit(main())
