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

## 结论：通了（关键在通道顺序）
**根因**：ALAS 的 `device.image` 是 **RGB**，`cv2.imread` 给的是 BGR。
`extract_letters()` 按通道算颜色距离，一旦通道反了，(255,223,57) 的黄色掩码把所有数字全滤掉 → 读数恒为 0。

**修法**：`image = cv2.cvtColor(image, cv2.COLOR_BGR2RGB)` 之后再喂 `Digit.ocr()`。

**实测（真机 0/10 次数画面）**：
```
[[15693, 13175], [10296, 5661], [14848, 13401], [18491, 16154]]
totals [28868, 15957, 28249, 34645] -> 最弱 = 卡 2
```
与画面目视读数逐位一致。

## 用法
```
# 只看会选哪张，不点任何东西（零游戏成本）
tools\ocr\run_exercise_once.ps1 dry

# 真打一局：截图 -> OCR -> 选最弱 -> 选卡 -> 开始 -> 出击
tools\ocr\run_exercise_once.ps1
```
必须用 ALAS 的 toolkit python（带 cv2 + cnocr + 本地 azur_lane 模型）。

## MAA 自身 OCR（B 方案）的现状
- 引擎 dll 齐（`fastdeploy_ppocr_maa.dll` / `onnxruntime_maa.dll`），但原本**一个 .onnx 都没有**
- 已从 `D:\cangku\MAA-v5.26.0-win-x64\resource\PaddleOCR` 铺到 `resource/PaddleOCR/{det,rec}/inference.onnx` + `rec/keys.txt`
- **仍然崩**（`exit=-1073741819`，访问冲突）→ 根因不在模型文件，在 OCR 结果解析（`MaaTaskerGetRecognitionDetail` 的 detail/text 字段处理），需要单独修绑定
