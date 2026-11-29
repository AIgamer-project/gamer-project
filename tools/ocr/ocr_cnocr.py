# -*- coding: utf-8 -*-
"""直接用 cnocr 读演习页四张卡的主力量/先锋（ALAS toolkit 自带 cnocr）。

用法：toolkit\python.exe ocr_cnocr.py <screenshot.png>
输出：{"rows": [[t1,t2,t3,t4],[...]], "powers": [[m,v],...], "weakest": i}
"""
import json
import os
import re
import sys

ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
os.chdir(ALAS)
sys.path.insert(0, ALAS)

import cv2
from cnocr import CnOcr

image = cv2.imread(sys.argv[1])

# 四张卡：卡间距 244，主力行 y≈258..288，先锋行 y≈288..318，数字从 x≈250 起
X0, DX = 250, 244
Y_MAIN, Y_VAN = 256, 286
W, H = 78, 30

ocr = CnOcr()


def read(x, y):
    piece = image[y:y + H, x:x + W]
    big = cv2.resize(piece, None, fx=3, fy=3, interpolation=cv2.INTER_CUBIC)
    try:
        lines = ocr.ocr(big)
    except Exception as exc:
        return ""
    return " ".join(line.get("text", "") for line in lines)


mains, vans = [], []
for i in range(4):
    mains.append(read(X0 + i * DX, Y_MAIN))
    vans.append(read(X0 + i * DX, Y_VAN))


def digits(text):
    found = re.findall(r"\d+", text or "")
    return int(found[0]) if found else -1


powers = [[digits(mains[i]), digits(vans[i])] for i in range(4)]
totals = [sum(v for v in p if v > 0) for p in powers]
valid = [(t, i) for i, t in enumerate(totals) if t > 0]
weakest = min(valid)[1] if valid else -1
print("RESULT " + json.dumps({"mains": mains, "vans": vans, "powers": powers,
                              "totals": totals, "weakest": weakest}, ensure_ascii=False))
