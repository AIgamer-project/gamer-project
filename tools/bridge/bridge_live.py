# -*- coding: utf-8 -*-
"""桥 v2：ALAS 任务在子线程跑，截图/点击都在 device 层按需完成。

与 v1（bridge_drive.py）的区别：
  v1 靠"点击后才喂下一帧"，遇到 ALAS 的 Unknown ui page 重试循环会死锁（screenshot 等帧没有来源）。
  v2 让 screenshot() 自己按需抓帧（0.35s 节流，点击后强制刷新），点击直接执行 adb tap。

用法（ALAS toolkit python）：
    python bridge_live.py --task commission --until-done
    python bridge_live.py --task daily --steps 3 --dry     # 只决策不点，零游戏成本
"""
import argparse
import json
import os
import subprocess
import sys
import threading
import time
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bridge_conf  # noqa: E402

CONF = bridge_conf.defaults()
ALAS = CONF["alas_root"]
sys.path.insert(0, ALAS)
os.chdir(ALAS)

ADB = CONF["adb"]
SERIAL = CONF["serial"]
PACKAGE = CONF["package"]
ACTIVITY = CONF["activity"]

bridge_conf.install_shims()                # ALAS 老形状 vs 新依赖，先兜平再 import

from alas_stub import StubDevice  # noqa: E402  纯 stdlib，不拖 cv2

TASKS = {
    "daily": ("module.daily.daily", "Daily", "Daily"),
    "commission": ("module.commission.commission", "RewardCommission", "Commission"),
    "research": ("module.research.research", "RewardResearch", "Research"),
    "exercise": ("module.exercise.exercise", "Exercise", "Exercise"),
    "dorm": ("module.dorm.dorm", "RewardDorm", "Dorm"),
    "freebies": ("module.freebies.freebies", "Freebies", "Freebies"),
    "tactical": ("module.tactical.tactical_class", "RewardTacticalClass", "Tactical"),
}
try:                                   # 优先用 alas.py 里的映射，避免类名漂移
    import registry as _reg
    for _t, _mc in _reg.load(ALAS).items():
        TASKS.setdefault(_t, (_mc[0], _mc[1], _reg.config_task(_t)))
except Exception as _exc:
    print("[bridge] registry fallback: %s" % _exc, file=sys.stderr)


def adb(*args, timeout=40):
    return subprocess.run([ADB, "-s", SERIAL] + list(args),
                          capture_output=True, timeout=timeout)


def grab():
    """取一帧 RGB；失败返回 None（不抛，避免打断 ALAS 循环）。"""
    import cv2
    import numpy as np
    try:
        proc = adb("exec-out", "screencap", "-p")
        arr = cv2.imdecode(np.frombuffer(proc.stdout, np.uint8), cv2.IMREAD_COLOR)
        if arr is None:
            return None
        return cv2.cvtColor(arr, cv2.COLOR_BGR2RGB)
    except Exception as exc:
        print("[bridge] grab failed: %s" % exc, file=sys.stderr)
        return None


def tap(x, y):
    adb("shell", "input", "tap", str(int(x)), str(int(y)))


def swipe(x1, y1, x2, y2, ms=400):
    adb("shell", "input", "swipe", str(int(x1)), str(int(y1)),
        str(int(x2)), str(int(y2)), str(int(ms)))


def instantiate(cls, cfg, dev):
    """兼容 ALAS 各种 __init__ 形状，绝不 new 真 Device。"""
    for kwargs in ({"config": cfg, "device": dev},
                   {"config": cfg, "device": dev, "task": None},
                   {"config": cfg}):
        try:
            obj = cls(**kwargs)
            obj.device = dev
            return obj
        except TypeError:
            continue
    obj = cls.__new__(cls)
    obj.config = cfg
    obj.device = dev
    obj.interval_timer = {}
    early = getattr(obj, "early_ocr_import", None)
    if callable(early):
        try:
            early()
        except Exception:
            pass
    return obj


class LiveDevice(StubDevice):
    """按需抓帧 + 直接执行动作的设备替身。"""

    THROTTLE = 0.35
    SETTLE = 1.0

    def __init__(self, dry=False, max_actions=400):
        super().__init__(grab())
        self.dry = dry
        self.max_actions = max_actions
        self.last_grab = time.time()
        self.needs_fresh = False
        self.t0 = time.time()

    def screenshot(self, *args, **kwargs):
        self.screenshot_count += 1
        now = time.time()
        if self.needs_fresh or (now - self.last_grab) >= self.THROTTLE:
            if not self.dry:
                fresh = grab()
                if fresh is not None:
                    self.image = fresh
            self.last_grab = now
            self.needs_fresh = False
        return self.image

    def _exec(self, kind, button=None, xy=None, extra=None):
        rec = super()._record(kind, button, xy, extra)
        print("[bridge] %6.1fs %-20s %s" % (time.time() - self.t0,
                                            rec.get("name") or kind, rec.get("xy")),
              file=sys.stderr)
        if len(self.actions) >= self.max_actions:
            raise RuntimeError("超过 max_actions=%d" % self.max_actions)
        if kind == "click" and rec.get("xy") and not self.dry:
            tap(*rec["xy"])
            time.sleep(self.SETTLE)
            self.needs_fresh = True
        elif kind in ("drag", "swipe_vector") and not self.dry:
            xy0 = rec.get("xy") or [640, 400]
            to = rec.get("to") or [xy0[0], xy0[1] - 300]
            swipe(xy0[0], xy0[1], to[0], to[1])
            time.sleep(self.SETTLE)
            self.needs_fresh = True
        return rec

    # ---- 应用生命周期：真转发给 adb（ALAS 的登录/重启流程要用）----
    def app_stop(self, *a, **k):
        print("[bridge] app_stop", file=sys.stderr)
        adb("shell", "am", "force-stop", PACKAGE)
        return True

    def app_start(self, *a, **k):
        print("[bridge] app_start", file=sys.stderr)
        adb("shell", "am", "start", "-n", "%s/%s" % (PACKAGE, ACTIVITY))
        return True

    def app_is_running(self, *a, **k):
        try:
            out = adb("shell", "dumpsys", "window").stdout.decode("utf-8", "ignore")
            return PACKAGE in out
        except Exception:
            return False

    # 把 StubDevice 的动作方法接到 _exec 上
    def click(self, button, *a, **k):
        return self._exec("click", button)

    def multi_click(self, button, times, *a, **k):
        return self._exec("multi_click", button, extra={"times": times})

    def long_click(self, button, duration=1.0, *a, **k):
        return self._exec("long_click", button, extra={"duration": duration})

    def drag(self, p1, p2, speed=1.0, *a, **k):
        p1 = p1 if isinstance(p1, (tuple, list)) else (0, 0)
        p2 = p2 if isinstance(p2, (tuple, list)) else (0, 0)
        return self._exec("drag", xy=p1, extra={"to": list(p2), "speed": speed})

    def swipe_vector(self, *a, **k):
        return self._exec("swipe_vector", xy=k.get("vector"))


def goto_main(dev, cfg):
    """ALAS 调度器跑任何任务前都会做的前置（alas.py::goto_main）。

    不做这一步，任务会从任意界面开始，直接 GamePageUnknownError。
    """
    from module.handler.login import LoginHandler
    from module.ui.ui import UI
    ui = UI(cfg, device=dev)
    login = LoginHandler(cfg, device=dev)
    if dev.app_is_running():
        ui.ui_goto_main()
    else:
        login.app_start()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--task", default=None, help="任务名；--check 时可不填")
    ap.add_argument("--config", default="bridge")
    ap.add_argument("--steps", type=int, default=400)
    ap.add_argument("--dry", action="store_true")
    ap.add_argument("--until-done", action="store_true")
    ap.add_argument("--max-seconds", type=int, default=900)
    ap.add_argument("--no-prep", action="store_true", help="跳过 goto_main 前置")
    ap.add_argument("--alas-root", default=None)
    ap.add_argument("--adb", default=None)
    ap.add_argument("--serial", default=None)
    ap.add_argument("--package", default=None)
    ap.add_argument("--activity", default=None)
    ap.add_argument("--check", action="store_true",
                    help="device-free：只报任务表与配置，不连设备")
    args = ap.parse_args()

    if args.check:
        import registry as _reg
        conf = bridge_conf.defaults()
        for key in ("alas_root", "adb", "serial", "package", "activity", "config"):
            value = getattr(args, key)
            if value:
                conf[key] = value
        tasks = _reg.load(conf["alas_root"])
        dst, err = bridge_conf.ensure_bridge_config(conf)
        print("RESULT " + json.dumps({
            "alas_root": conf["alas_root"], "adb": conf["adb"], "serial": conf["serial"],
            "package": conf["package"], "bridge_config": dst, "config_error": err,
            "tasks": len(tasks), "task_names": sorted(tasks),
        }, ensure_ascii=False))
        return 0

    out = {"task": args.task, "ok": False, "done": False, "steps": 0,
           "dry": args.dry, "actions": [], "error": None}

    if args.task not in TASKS:
        out["error"] = "unknown task %s" % args.task
        print("RESULT " + json.dumps(out, ensure_ascii=False))
        return 1

    mod_path, cls_name, cfg_task = TASKS[args.task]
    from module.config.config import AzurLaneConfig  # 延迟导入：--check 不需要
    dev = LiveDevice(dry=args.dry, max_actions=args.steps)
    cfg = AzurLaneConfig(args.config, task=cfg_task)
    mod = __import__(mod_path, fromlist=[cls_name])
    obj = instantiate(getattr(mod, cls_name), cfg, dev)

    err = {}
    if not args.no_prep:
        from module.exception import GamePageUnknownError
        from module.handler.login import LoginHandler
        try:
            goto_main(dev, cfg)
        except GamePageUnknownError:
            # 和 ALAS 调度器一致：认不出页面就重启游戏再来
            print("[bridge] page unknown -> app_restart", file=sys.stderr)
            try:
                LoginHandler(cfg, device=dev).app_restart()
                goto_main(dev, cfg)
            except Exception as exc:
                err["prep"] = "restart: %s: %s" % (type(exc).__name__, exc)
        except Exception as exc:
            err["prep"] = "%s: %s" % (type(exc).__name__, exc)
            print("[bridge] goto_main failed: %s" % err["prep"], file=sys.stderr)

    def worker():
        try:
            obj.run()
            err["finished"] = True
        except Exception as exc:
            err["error"] = "%s: %s" % (type(exc).__name__, exc)
            err["trace"] = traceback.format_exc().splitlines()[-8:]

    th = threading.Thread(target=worker, daemon=True)
    th.start()
    th.join(timeout=args.max_seconds)

    out["actions"] = dev.actions
    out["steps"] = len(dev.actions)
    out["screenshots"] = dev.screenshot_count
    out["elapsed_s"] = round(time.time() - dev.t0, 1)
    if err.get("finished"):
        out["ok"] = True
        out["done"] = True
    elif err.get("error"):
        out["error"] = err["error"]
        out["trace"] = err.get("trace")
    else:
        out["error"] = "超时未完成（%ds）" % args.max_seconds
    print("RESULT " + json.dumps(out, ensure_ascii=False))
    return 0 if out["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
