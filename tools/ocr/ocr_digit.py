# -*- coding: utf-8 -*-
"""用 ALAS 的 Digit + Button(area) 直接读整图（和我们手动裁切等价，但走 ALAS 内部预处理）。"""
import json
import os
import re
import sys

ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
os.chdir(ALAS)
sys.path.insert(0, ALAS)

import cv2
from module.base.button import Button
from module.ocr.ocr import Digit

image = cv2.imread(sys.argv[1])

# 从截图目测：主力行 y≈262..292，先锋行 y≈292..320；数字 x≈250..320（卡 0）
ROWS = {"main": (250, 260, 322, 292), "vang": (250, 290, 322, 322)}
X0, DX = 246, 244
out = {}
for name, (x1, y1, x2, y2) in ROWS.items():
    values = []
    for i in range(4):
        x1i, x2i = x1 + i * DX, x2 + i * DX
        btn = Button(
            area={"cn": (x1i, y1, x2i, y2)},
            color={"cn": (255, 223, 57)},
            button={"cn": (x1i, y1, x2i, y2)},
            file={"cn": "./assets/cn/exercise/OPPONENT_1.png"},
        )
        try:
            ocr = Digit([btn], name="POWER")
            val = ocr.ocr(image)
            values.append(val if isinstance(val, list) else [val])
        except Exception as exc:
            values.append("ERR: %s" % exc)
    out[name] = values

print("RESULT " + json.dumps(out, ensure_ascii=False, default=str))
