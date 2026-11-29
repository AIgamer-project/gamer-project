# -*- coding: utf-8 -*-
"""用 ALAS 自己的 OCR 读演习页四张对手卡的战力，输出 JSON。

用法（必须用 ALAS 的 toolkit python，那里有 cv2）：
    toolkit\python.exe ocr_powers.py <screenshot.png>
输出：
    {"powers": [[主力1, 先锋1], [主力2, 先锋2], ...], "totals": [...], "weakest": 2}
"""

import json
import os
import sys

ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
sys.path.insert(0, ALAS)
os.chdir(ALAS)

import cv2  # noqa: E402
from module.base.button import ButtonGrid  # noqa: E402
from module.ocr.ocr import Digit  # noqa: E402


def main():
    if len(sys.argv) < 2:
        print(json.dumps({"error": "need screenshot path"}))
        return 1
    image = cv2.imread(sys.argv[1])
    if image is None:
        print(json.dumps({"error": "cannot read %s" % sys.argv[1]}))
        return 1

    # 与 alas/module/exercise/opponent.py::get_power 完全一致
    grids = ButtonGrid(origin=(222, 257), delta=(244, 30),
                       button_shape=(72, 28), grid_shape=(4, 2), name="POWER")
    powers, totals = [], []
    for i in range(4):
        buttons = [grids[i, 0], grids[i, 1]]
        ocr = Digit(buttons, name="POWER", letter=(255, 223, 57), threshold=128)
        try:
            values = ocr.ocr(image)
        except Exception as exc:  # 单卡失败不影响其他卡
            values = [-1, -1]
            sys.stderr.write("card %d ocr failed: %s\n" % (i, exc))
        if not isinstance(values, list):
            values = [values]
        values = [int(v) if isinstance(v, (int, float)) else -1 for v in values][:2]
        while len(values) < 2:
            values.append(-1)
        powers.append(values)
        totals.append(sum(v for v in values if v > 0))

    valid = [(t, i) for i, t in enumerate(totals) if t > 0]
    weakest = min(valid)[1] if valid else -1
    print(json.dumps({"powers": powers, "totals": totals, "weakest": weakest}))
    return 0


if __name__ == "__main__":
    sys.exit(main())
