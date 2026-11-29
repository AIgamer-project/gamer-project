# -*- coding: utf-8 -*-
"""读演习页四张对手卡的主力量/先锋（用 ALAS 自带的 azur_lane OCR 模型，离线）。

用法：toolkit\python.exe ocr_powers.py <screenshot.png>
输出：{"powers": [[主力,先锋] x4], "totals": [...], "weakest": i}
"""
import json
import os
import re
import sys

ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
os.chdir(ALAS)
sys.path.insert(0, ALAS)

import cv2
from module.ocr.models import OCR_MODEL

# 四张卡：卡间距 244；主力行 y≈256..286、先锋行 y≈286..316；数字从 x≈246 起
X0, DX = 246, 244
Y_MAIN, Y_VAN = 255, 285
W, H = 84, 32


TMP = r"D:\project\_xfer\_crop.png"


def read_digits(ocr, image, x, y):
    piece = image[y:y + H, x:x + W]
    big = cv2.resize(piece, None, fx=3, fy=3, interpolation=cv2.INTER_CUBIC)
    cv2.imwrite(TMP, big)          # 走文件路径：cnocr 对 ndarray 的兼容性差
    try:
        lines = ocr.ocr(TMP)
    except Exception as exc:
        sys.stderr.write("ocr fail (%d,%d): %s\n" % (x, y, exc))
        return -1, ""
    text = " ".join(
        (line.get("text", "") if isinstance(line, dict) else str(line)) for line in lines
    )
    found = re.findall(r"\d+", text)
    return (int(found[0]) if found else -1), text


def main():
    image = cv2.imread(sys.argv[1])
    if image is None:
        print("RESULT " + json.dumps({"error": "cannot read image"}))
        return 1
    ocr = OCR_MODEL.azur_lane

    powers, texts = [], []
    for i in range(4):
        main_val, main_txt = read_digits(ocr, image, X0 + i * DX, Y_MAIN)
        van_val, van_txt = read_digits(ocr, image, X0 + i * DX, Y_VAN)
        powers.append([main_val, van_val])
        texts.append([main_txt, van_txt])

    totals = [sum(v for v in p if v > 0) for p in powers]
    valid = [(t, i) for i, t in enumerate(totals) if t > 0]
    weakest = min(valid)[1] if valid else -1
    print("RESULT " + json.dumps({"powers": powers, "texts": texts,
                                  "totals": totals, "weakest": weakest},
                                 ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
