# -*- coding: utf-8 -*-
"""桥的驱动端：ALAS 任务线程 + 真设备闭环（截图 -> 决策 -> adb 点击 -> 新截图）。

用法（ALAS toolkit python）：
    python bridge_drive.py --task daily --steps 8 --delay 1.2
    python bridge_drive.py --task daily --steps 1 --dry   # 只决策不点（零游戏成本）

原理：
  - ALAS 任务在子线程里跑，StubDevice.screenshot() 阻塞等待"下一帧"
  - 主线程从设备取帧喂进去，拿到动作后执行 adb tap，再取新帧
  - 这样 ALAS 的 while 循环天然变成"一步一帧"，状态全在它自己对象里，不用改 ALAS 一行代码
"""
import argparse
import os
import queue
import subprocess
import sys
import threading
import time
import traceback

ALAS = os.environ.get("ALAS_ROOT") or r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
sys.path.insert(0, ALAS)
os.chdir(ALAS)
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import cv2  # noqa: E402
from module.config.config import AzurLaneConfig  # noqa: E402
from alas_stub import StubDevice  # noqa: E402

ADB = r"D:\MuMu Player 12\nx_main\adb.exe"
SERIAL = "127.0.0.1:16384"

TASKS = {
    "daily":      ("module.daily.daily", "Daily", "Daily"),
    "commission": ("module.commission.commission", "RewardCommission", "Commission"),
    "research":   ("module.research.research", "RewardResearch", "Research"),
    "exercise":   ("module.exercise.exercise", "Exercise", "Exercise"),
    "dorm":       ("module.dorm.dorm", "RewardDorm", "Dorm"),
    "freebies":   ("module.freebies.freebies", "Freebies", "Freebies"),
    "tactical":   ("module.tactical.tactical_class", "RewardTacticalClass", "Tactical"),
}
try:                              # 优先用 ALAS 自己的映射（alas.py），防止名字漂移
    import registry as _reg
    for _t, _mc in _reg.load().items():
        TASKS.setdefault(_t, (_mc[0], _mc[1], _reg.config_task(_t)))
except Exception as _exc:
    print("registry fallback: %s" % _exc, file=sys.stderr)


def instantiate(cls, cfg, dev):
    """不同 ALAS 任务类的 __init__ 不一样，统一在这里兼容。

    优先直接注入 device；不行就按 ModuleBase.__init__ 的语义手工初始化，
    避免它自己 new 一个真 Device（那会去连 adb、抢控制器）。
    """
    for kwargs in ({"config": cfg, "device": dev}, {"config": cfg, "device": dev, "task": None}):
        try:
            return cls(**kwargs)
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


def adb(*args, timeout=30):
    return subprocess.run([ADB, "-s", SERIAL] + list(args),
                          capture_output=True, timeout=timeout)


def grab():
    """取一帧，返回 RGB ndarray。"""
    proc = adb("exec-out", "screencap", "-p", timeout=40)
    arr = cv2.imdecode(__import__("numpy").frombuffer(proc.stdout, __import__("numpy").uint8),
                       cv2.IMREAD_COLOR)
    if arr is None:
        raise RuntimeError("screencap failed: %d bytes" % len(proc.stdout))
    return cv2.cvtColor(arr, cv2.COLOR_BGR2RGB)


def tap(x, y):
    adb("shell", "input", "tap", str(int(x)), str(int(y)))


def swipe(x1, y1, x2, y2, duration_ms=300):
    adb("shell", "input", "swipe", str(int(x1)), str(int(y1)),
        str(int(x2)), str(int(y2)), str(int(duration_ms)))


class BridgeDevice(StubDevice):
    """截图阻塞等帧、点击上报动作的 StubDevice。"""

    REFRESH_EVERY = 25      # 连续这么多次 screenshot 没点击，也强制换一帧
    FRAME_TIMEOUT = 40

    def __init__(self, first_frame, blocking=True):
        super().__init__(first_frame)
        self.blocking = blocking
        self.frame_q = queue.Queue()
        self.action_q = queue.Queue()
        self.calls_since_frame = 0
        self.stop_flag = threading.Event()

    def screenshot(self, *args, **kwargs):
        self.calls_since_frame += 1
        if self.calls_since_frame >= self.REFRESH_EVERY and self.blocking:
            self.image = self._wait_frame()
        return self.image

    def _wait_frame(self):
        self.calls_since_frame = 0
        try:
            return self.frame_q.get(timeout=self.FRAME_TIMEOUT)
        except queue.Empty:
            raise RuntimeError("bridge: 等新帧超时（驱动端没喂图）")

    def click(self, button, *args, **kwargs):
        rec = super().click(button, *args, **kwargs)
        self.action_q.put(rec)
        if self.blocking:
            # 点完之后要等新一帧，ALAS 下一次 screenshot() 才继续
            self.image = self._wait_frame()
        return rec


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--task", required=True)
    ap.add_argument("--config", default="template")
    ap.add_argument("--steps", type=int, default=8)
    ap.add_argument("--delay", type=float, default=1.2, help="点击后等 UI 动画的秒数")
    ap.add_argument("--dry", action="store_true", help="只决策不点击")
    ap.add_argument("--until-done", action="store_true",
                    help="一直跑到 ALAS 任务自己结束（而不是跑满 steps）")
    ap.add_argument("--max-seconds", type=int, default=900, help="整体上限（秒）")
    args = ap.parse_args()

    if args.task not in TASKS:
        print("RESULT " + str({"ok": False, "error": "unknown task"}))
        return 1
    mod_path, cls_name, cfg_task = TASKS[args.task]

    first = grab()
    dev = BridgeDevice(first, blocking=not args.dry)
    cfg = AzurLaneConfig(args.config, task=cfg_task)
    mod = __import__(mod_path, fromlist=[cls_name])
    obj = instantiate(getattr(mod, cls_name), cfg, dev)

    err = {}

    def worker():
        try:
            obj.run()
        except Exception as exc:  # 任务内部异常要能传出来
            err["error"] = "%s: %s" % (type(exc).__name__, exc)
            err["trace"] = traceback.format_exc().splitlines()[-8:]
            dev.action_q.put({"type": "error"})

    th = threading.Thread(target=worker, daemon=True)
    th.start()

    actions = []
    ok = True
    done = False
    t0 = time.time()
    limit = 400 if args.until_done else args.steps
    for step in range(limit):
        if args.until_done and not th.is_alive() and dev.action_q.empty():
            done = True
            break
        if time.time() - t0 > args.max_seconds:
            err.setdefault("error", "超过 --max-seconds，主动收工")
            break
        try:
            act = dev.action_q.get(timeout=90)
        except queue.Empty:
            if args.until_done and not th.is_alive():
                done = True
                break
            ok = False
            err.setdefault("error", "等动作超时（ALAS 卡住）")
            break
        if act.get("type") == "error":
            ok = False
            break
        actions.append(act)
        print("[bridge] %3d %-18s %s" % (step + 1, act.get("name") or act.get("type"),
                                        act.get("xy")), file=sys.stderr)

        if act.get("type") == "click" and act.get("xy"):
            if args.dry:
                dev.frame_q.put(dev.image)      # 不点：把同一帧还给它，避免死等
            else:
                tap(*act["xy"])
                time.sleep(args.delay)
                dev.frame_q.put(grab())
        elif act.get("type") in ("drag", "swipe_vector") and not args.dry:
            xy = act.get("xy") or [640, 400]
            to = act.get("to") or [xy[0], xy[1] - 300]
            swipe(xy[0], xy[1], to[0], to[1], 400)
            time.sleep(args.delay)
            dev.frame_q.put(grab())
        elif not args.dry and act.get("type") != "click":
            dev.frame_q.put(grab())
        # 其他动作（drag/swipe）暂时不执行，只记录
        if dev.stop_flag.is_set():
            break

    out = {"task": args.task, "ok": ok, "done": done, "steps": len(actions), "dry": args.dry,
           "actions": actions, "error": err.get("error")}
    if err.get("trace"):
        out["trace"] = err["trace"]
    print("RESULT " + __import__("json").dumps(out, ensure_ascii=False))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
