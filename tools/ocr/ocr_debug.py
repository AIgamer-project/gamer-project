# -*- coding: utf-8 -*-
"""诊断：为什么 ALAS 的 POWER OCR 读不到战力。

对同一张图，用几种变体各 OCR 一次，打印结果：
  1) ALAS 原样（letter 黄色过滤）在 ALAS 的网格上
  2) 同区域但 letter=None（不做颜色过滤）
  3) 把 ROI 放大 2 倍再识别
"""
import json
import os
import sys

ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
sys.path.insert(0, ALAS)
os.chdir(ALAS)

import cv2
from module.base.button import ButtonGrid, Button
from module.ocr.ocr import Digit

path = sys.argv[1]
image = cv2.imread(path)
out = {}

grids = ButtonGrid(origin=(222, 257), delta=(244, 30), button_shape=(72, 28),
                   grid_shape=(4, 2), name="POWER")

# 变体 1：ALAS 原样
v1 = []
for i in range(4):
    ocr = Digit([grids[i, 0], grids[i, 1]], name="POWER", letter=(255, 223, 57), threshold=128)
    try:
        v1.append(ocr.ocr(image))
    except Exception as e:
        v1.append(str(e))
out["alas_default"] = [list(map(int, x)) if isinstance(x, list) else x for x in v1]

# 变体 2：不做颜色过滤
v2 = []
for i in range(4):
    ocr = Digit([grids[i, 0], grids[i, 1]], name="POWER", letter=None, threshold=128)
    try:
        v2.append(ocr.ocr(image))
    except Exception as e:
        v2.append(str(e))
out["no_color_filter"] = [list(map(int, x)) if isinstance(x, list) else x for x in v2]

# 变体 3：ROI 下移 8px（怀疑纵向偏移）
shift = ButtonGrid(origin=(222, 265), delta=(244, 30), button_shape=(72, 28),
                   grid_shape=(4, 2), name="POWER2")
v3 = []
for i in range(4):
    ocr = Digit([shift[i, 0], shift[i, 1]], name="POWER2", letter=(255, 223, 57), threshold=128)
    try:
        v3.append(ocr.ocr(image))
    except Exception as e:
        v3.append(str(e))
out["shift_y8"] = [list(map(int, x)) if isinstance(x, list) else x for x in v3]

print("RESULT " + json.dumps(out, ensure_ascii=False))
