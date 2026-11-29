# -*- coding: utf-8 -*-
"""一条指令打一局演习：截图 -> ALAS OCR 读四张卡战力 -> 选最弱 -> 出击。

必须用 ALAS 的 toolkit python（有 cv2 + cnocr + 本地 azur_lane 模型）：
    "D:\\cangku\\AlasApp_0.4.8_fullcn\\AzurLaneAutoScript\\toolkit\\python.exe" exercise_once.py [--dry-run]

--dry-run 只截图+读数+报告"会选哪张"，不点任何东西（零游戏成本）。
"""
import json
import os
import subprocess
import sys

ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
ROOT = r"D:\project\maaproject"
PACK = r"D:\project\_xfer\pack_run"
ADB = r"D:\MuMu Player 12\nx_main\adb.exe"
EXE = os.path.join(ROOT, r"maa-mcp\build\maa_runner.exe")
SHOT = r"D:\project\_xfer\exercise_once_src.png"

sys.path.insert(0, ALAS)
os.chdir(ALAS)

import cv2
from module.ocr.ocr import Digit

# ALAS 自己的网格（alas/module/exercise/opponent.py::get_power）
GRID_X0, GRID_DX, GRID_Y0, GRID_DY = 222, 244, 257, 30
BTN_W, BTN_H = 72, 28
# 卡片点击中心（四张卡的大致中心，与截图一致）
CARD_CENTER_X = [215, 459, 703, 947]
CARD_CENTER_Y = 210


def runner(args, timeout=180):
    cmd = [EXE, "--pack", PACK,
           "--framework-dir", os.path.join(ROOT, r"runtime\bin"),
           "--resource", os.path.join(PACK, r"tools\alas2maa\out"),
           "--device", "127.0.0.1:16384", "--adb-path", ADB] + args
    proc = subprocess.run(cmd, capture_output=True, timeout=timeout)
    return proc.returncode, proc.stdout.decode("utf-8", "ignore"), proc.stderr.decode("utf-8", "ignore")


def read_powers(shot):
    image = cv2.imread(shot)
    if image is None:
        return None
    image = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)  # device.image 是 RGB
    powers = []
    for i in range(4):
        x = GRID_X0 + i * GRID_DX
        areas = [(x, GRID_Y0, x + BTN_W, GRID_Y0 + BTN_H),
                 (x, GRID_Y0 + GRID_DY, x + BTN_W, GRID_Y0 + GRID_DY + BTN_H)]
        ocr = Digit(areas, name="POWER", letter=(255, 223, 57), threshold=128)
        try:
            vals = ocr.ocr(image)
        except Exception:
            vals = [0, 0]
        if not isinstance(vals, list):
            vals = [vals]
        vals = [int(v) if isinstance(v, (int, float)) else 0 for v in vals][:2]
        while len(vals) < 2:
            vals.append(0)
        powers.append(vals)
    return powers


def main():
    dry = ("--dry-run" in sys.argv) or ("dry" in sys.argv)
    out = {"dry_run": dry}

    rc, so, se = runner(["--probe", "--save-shot", SHOT])
    out["probe_exit"] = rc
    if rc != 0:
        out["error"] = "probe failed"
        print("RESULT " + json.dumps(out, ensure_ascii=False))
        return 1

    powers = read_powers(SHOT)
    if not powers:
        out["error"] = "cannot read screenshot"
        print("RESULT " + json.dumps(out, ensure_ascii=False))
        return 1

    totals = [sum(v for v in p if v > 0) for p in powers]
    valid = [(t, i) for i, t in enumerate(totals) if t > 0]
    if not valid:
        out["error"] = "no readable opponent"
        out["powers"] = powers
        print("RESULT " + json.dumps(out, ensure_ascii=False))
        return 1

    target = min(valid)[1]
    out["powers"] = powers
    out["totals"] = totals
    out["target"] = target
    out["click"] = [CARD_CENTER_X[target], CARD_CENTER_Y]

    if dry:
        print("RESULT " + json.dumps(out, ensure_ascii=False))
        return 0

    plan = {"nodes": [
        {"run": "EP2_PICK_%d" % target, "timeout": 8000},
        {"run": "EP2_START", "timeout": 12000},
        {"run": "EP2_SORTIE", "timeout": 15000},
    ]}
    plan_path = r"D:\project\_xfer\plans\deck_%d.json" % target
    os.makedirs(os.path.dirname(plan_path), exist_ok=True)
    with open(plan_path, "w", encoding="utf-8") as fp:
        json.dump(plan, fp, ensure_ascii=False, indent=2)

    rc, so, se = runner(["--plan-graph", plan_path], timeout=240)
    out["plan_exit"] = rc
    out["plan_out"] = [ln for ln in so.splitlines() if "[graph]" in ln][-6:]
    print("RESULT " + json.dumps(out, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
