# ALAS ⇄ MAA 桥（bridge）

让 **ALAS 的流程代码原样运行**，但截图和点击通过我们自己的层（adb / MAA）执行。
一行 ALAS 代码都不改，因此 ALAS 更新即生效。

## 为什么能不改代码

ALAS 的任务类是 `ModuleBase` 子类，所有识别都走：

```
ModuleBase.appear() → button.appear_on(self.device.image)
                    → self.device.screenshot() / stuck_record_add()
所有动作          → self.device.click(button) / drag / swipe / multi_click
```

只要替换 `device`（鸭子类型即可，`ModuleBase.__init__` 对非 Device 对象只告警不报错），
ALAS 的全部业务逻辑就落在我们提供的画面和点击上。

实测依据：`module/` 下 **1,345 次 `self.device.*` 调用、52 个方法**，
前 30 个覆盖 **98.4%**：`click 454 / image 318 / screenshot 277 / sleep 75 /
click_record_clear 47 / stuck_record_clear 23 / click_record 18 /
screenshot_interval_set 17 / drag 17 / swipe_vector 13 / multi_click 8`。

## 文件

| 文件 | 作用 |
|---|---|
| `alas_stub.py` | StubDevice：不碰真设备，只提供 image 并记录动作 |
| `bridge_live.py` | **主入口**：ALAS 任务在子线程跑，device 层按需抓帧 + 真点击 |
| `bridge_drive.py` | v1（点击后喂帧），遇到 Unknown ui page 会死锁，仅留作对照 |
| `run_task.py` | 静态截图跑任务逻辑，输出动作序列（调试用，零游戏成本） |
| `registry.py` | 从 `alas.py` 正则解析出「任务 → 模块/类」，48 个任务 |
| `task_config.py` | 从 `argument/args.json` 生成配置 schema；`--apply` 写回配置 |

## 用法（远端，ALAS toolkit python）

```powershell
# 跑到任务自己结束（真点击）
powershell -File D:\project\_xfer\run_live.ps1 commission done

# 只决策不点击（零游戏成本，看它会选哪个按钮）
powershell -File D:\project\_xfer\run_live.ps1 daily dry
```

## 四个必须知道的坑

1. **`device.image` 必须是 RGB**。ALAS 的 `extract_letters()` 按通道算颜色距离，
   喂 BGR 会让所有颜色掩码失效、OCR 恒为 0。
2. **坐标中心 = `(x1+x2)/2`**，不是 `x1 + w/2`；写错会出现 1754 这种超出 1280 的值。
3. **必须补 `goto_main()` 前置**（`alas.py::goto_main` 的内容）：任务从任意页面开始会
   直接 `GamePageUnknownError`。
4. **页面未知要重启应用**：ALAS 调度器对 `GamePageUnknownError` 的处理就是
   `LoginHandler.app_restart()`。所以 StubDevice 必须把 `app_stop/app_start/app_is_running`
   真转发给 adb（`am force-stop` / `am start`），否则重启是空操作，永远卡在结算页。

## 实测记录

| 任务 | 步数 | 动作 | 结果 |
|---|---|---|---|
| daily | 3 | 回主界面 → 出击(1192,508) → 战役菜单 → 每日任务 | 正确到达每日页 |
| commission | 5 | 回主界面 → 奖励(20,234) → 领取(466,278) → 领奖弹窗 → 道具弹窗 | 领到奖励 |

**附带结论**：领取类功能不需要单独实现——ALAS 的 reward 处理直接可用。
