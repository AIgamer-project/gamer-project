# -*- coding: utf-8 -*-
"""读演习页四张卡战力：ALAS Digit（图像必须转成 RGB 再喂，device.image 就是 RGB）。

用法：toolkit\python.exe ocr_powers3.py <screenshot.png>
输出：{"powers": [[主力,先锋] x4], "totals": [...], "weakest": i}
"""
import json
import os
import sys

ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
os.chdir(ALAS)
sys.path.insert(0, ALAS)

import cv2
from module.ocr.ocr import Digit

# ALAS 自己的网格（alas/module/exercise/opponent.py::get_power）
GRID_X0, GRID_DX = 222, 244
GRID_Y0, GRID_DY = 257, 30
BTN_W, BTN_H = 72, 28


def main():
    image = cv2.imread(sys.argv[1])
    if image is None:
        print("RESULT " + json.dumps({"error": "cannot read image"}))
        return 1
    image = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)   # 关键：ALAS device.image 是 RGB

    powers, texts = [], []
    for i in range(4):
        areas = [
            (GRID_X0 + i * GRID_DX, GRID_Y0, GRID_X0 + i * GRID_DX + BTN_W, GRID_Y0 + BTN_H),
            (GRID_X0 + i * GRID_DX, GRID_Y0 + GRID_DY,
             GRID_X0 + i * GRID_DX + BTN_W, GRID_Y0 + GRID_DY + BTN_H),
        ]
        ocr = Digit(areas, name="POWER", letter=(255, 223, 57), threshold=128)
        try:
            vals = ocr.ocr(image)
        except Exception as exc:
            vals = [0, 0]
            sys.stderr.write("card %d: %s\n" % (i, exc))
        if not isinstance(vals, list):
            vals = [vals]
        vals = [int(v) if isinstance(v, (int, float)) else 0 for v in vals][:2]
        while len(vals) < 2:
            vals.append(0)
        powers.append(vals)
        texts.append(vals)

    totals = [sum(v for v in p if v > 0) for p in powers]
    valid = [(t, i) for i, t in enumerate(totals) if t > 0]
    weakest = min(valid)[1] if valid else -1
    print("RESULT " + json.dumps({"powers": powers, "totals": totals, "weakest": weakest},
                                 ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
