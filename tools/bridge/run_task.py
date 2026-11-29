# -*- coding: utf-8 -*-
"""桥的 ALAS 侧：给一张截图 + 任务名，跑 ALAS 的任务逻辑，吐回动作序列 / 下一个动作。

用法（必须用 ALAS 的 toolkit python）：
    python run_task.py --task daily --shot D:\\x\\shot.png --max-clicks 5
    python run_task.py --task exercise --shot shot.png --once
输出（stdout 一行 JSON，前缀 RESULT）：
    {"task":"daily","ok":true,"actions":[{"type":"click","name":"MAIN_GOTO_DAILY","xy":[640,600]}],
     "clicks":1,"error":null,"missing":"..."}
"""
import argparse
import json
import os
import sys
import traceback

ALAS = os.environ.get("ALAS_ROOT") or r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
sys.path.insert(0, ALAS)
os.chdir(ALAS)

import cv2  # noqa: E402
from module.config.config import AzurLaneConfig  # noqa: E402

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from alas_stub import StubDevice  # noqa: E402

# 任务注册表：名字 -> (模块路径, 类名, 配置任务名)
TASKS = {
    "daily":      ("module.daily.daily", "Daily", "Daily"),
    "commission": ("module.commission.commission", "Commission", "Commission"),
    "research":   ("module.research.research", "Research", "Research"),
    "exercise":   ("module.exercise.exercise", "Exercise", "Exercise"),
    "dorm":       ("module.dorm.dorm", "Dorm", "Dorm"),
    "freebies":   ("module.freebies.freebies", "Freebies", "Freebies"),
    "tactical":   ("module.tactical.tactical", "Tactical", "Tactical"),
    "retire":     ("module.retire.retire", "Retire", "Retire"),
}


def load_image(path):
    img = cv2.imread(path)
    if img is None:
        raise RuntimeError("cannot read %s" % path)
    return cv2.cvtColor(img, cv2.COLOR_BGR2RGB)   # ALAS device.image 是 RGB


class ClickStop(Exception):
    pass


def build(task, image, config_name):
    if task not in TASKS:
        raise KeyError("unknown task %s (known: %s)" % (task, ",".join(sorted(TASKS))))
    mod_path, cls_name, cfg_task = TASKS[task]

    dev = StubDevice(image)
    cfg = AzurLaneConfig(config_name, task=cfg_task)

    mod = __import__(mod_path, fromlist=[cls_name])
    cls = getattr(mod, cls_name)
    obj = instantiate(cls, cfg, dev)
    return obj, dev


def instantiate(cls, cfg, dev):
    """不同 ALAS 任务类的 __init__ 不一样，统一在这里兼容。

    优先直接注入 device；不行就按 ModuleBase.__init__ 的语义手工初始化，
    避免它自己 new 一个真 Device（那会去连 adb、抢控制器）。
    """
    try:
        return cls(cfg, device=dev)
    except TypeError:
        pass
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--task", required=True)
    ap.add_argument("--shot", required=True)
    ap.add_argument("--config", default="template")
    ap.add_argument("--max-clicks", type=int, default=5)
    ap.add_argument("--once", action="store_true", help="只跑一个决策就返回")
    ap.add_argument("--probe-page", action="store_true", help="只报告当前页面识别结果")
    args = ap.parse_args()

    out = {"task": args.task, "ok": False, "actions": [], "error": None}
    try:
        image = load_image(args.shot)
        obj, dev = build(args.task, image, args.config)

        if args.probe_page:
            from module.ui.page import page_main, page_main_white
            out["page_main"] = bool(obj.ui_page_appear(page_main, interval=None))
            out["page_main_white"] = bool(obj.ui_page_appear(page_main_white, interval=None))
            out["ok"] = True
            print("RESULT " + json.dumps(out, ensure_ascii=False))
            return 0

        # 只跑到 N 个点击就停：桥的第一步只验证"能给出合理动作"
        limit = 1 if args.once else args.max_clicks
        original_click = dev.click

        def bounded_click(button, *a, **k):
            res = original_click(button, *a, **k)
            if len(dev.actions) >= limit:
                raise ClickStop()
            return res

        dev.click = bounded_click

        try:
            obj.run()
        except ClickStop:
            out["stopped"] = "click_budget"
        except StopIteration:
            out["stopped"] = "stop_iteration"

        out["actions"] = dev.actions[:limit]
        out["clicks"] = sum(1 for a in dev.actions if a["type"] == "click")
        out["screenshots"] = dev.screenshot_count
        out["ok"] = True
    except Exception as exc:
        out["error"] = "%s: %s" % (type(exc).__name__, exc)
        out["trace"] = traceback.format_exc().splitlines()[-6:]
    print("RESULT " + json.dumps(out, ensure_ascii=False))
    return 0 if out["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
