# 演习对手战力读取（OCR 试验台）

目标：让程序自己读四张卡的「主力/先锋」战力，用于 ALAS 的**比较模式**（easiest / max_exp），不再靠人眼看图。

## 已验证的定位数据（1280x720）
- 卡间距 244px；主力行 y≈258..292；先锋行 y≈292..322
- 数字起点 x≈250（卡 0），颜色实测 (255,222,56)，ALAS 期望 (255,223,57) —— 一致
- ALAS 自己的网格：`ButtonGrid(origin=(222,257), delta=(244,30), button_shape=(72,28), grid_shape=(4,2))`

## 试过的三条路
| 脚本 | 做法 | 结果 |
|---|---|---|
| `ocr_powers.py` | ALAS `Digit` + 原网格整图 | 全部读成 0 |
| `ocr_cnocr.py` / `ocr_powers2.py` | 直连 cnocr（ALAS 自带模型） | 模型能加载，报 `Slicing stop 128 exceeds limit of 1` |
| `ocr_digit.py` | 自定 `Button(area)` + `Digit` | 全部读成 0 |

## 下一步（最短路径）
在 ALAS 环境里用它自己的 device 管线跑一次 `Exercise`，确认 ALAS 本尊能否读出战力：
- 能 → 把那条调用链（`OCR_MODEL.azur_lane` + `Digit.ocr(device.image)`）逐行抄过来
- 不能 → 说明这套 OCR 模型与当前游戏 UI 有代差，转 C 方案（战力档位模板分类）
