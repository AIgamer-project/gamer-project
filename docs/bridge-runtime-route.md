# 运行时路线（Bridge）：把 ALAS 当成黑盒，只换设备层

## 为什么需要第三条路线

ALAS 的任务逻辑与配置**硬编码在 python 模块里**：

- 任务入口在 `alas.py`（48 个可识别任务方法），类名与配置名写在代码里；
- 任务参数在 `module/config/argument/*.py` 里声明，值来自 `config/<配置名>.json`；
- 设备层在 `module/device/`（uiautomator2 / adbutils / cnocr），101 个 pinned 依赖。

因此"把 ALAS 全部数据化成节点图"不现实。可行的第三条路是：
**ALAS 的 python 原样运行，只把 device 换掉**——截图/点击走我们自己的层（adb 或 MAA），
流程本身一行不改。ALAS 更新即生效。

## 三条路线的分工

| 路线 | 执行体 | 成本 | 适用 |
|---|---|---|---|
| 编译路线（Runtime） | `maa_runner.exe` 读 pack，走 MAA pipeline | 零 token，按单元/台账计时 | 已固化、可复现的流程 |
| **运行时路线（Bridge）** | ALAS 本体 + StubDevice | 零 token，按 ALAS 原生逻辑 | ALAS 硬编码、尚未数据化的任务（委托/科研/大世界/岛屿） |
| 探索路线（Studio） | MCP + AI | 有 token | 未知页面、新玩法、固化前的证据采集 |

## 契约（StubDevice 的五个坑，都有实测依据）

1. `device.image` 必须是 **RGB**；`cv2.imread`/`adb screencap` 后要 `BGR2RGB`，
   否则 ALAS 的颜色掩码全失效、`extract_letters()` 恒 0。
2. 按钮中心 = `(x1+x2)/2`，不是 `x1 + w/2`（后者会算出超出屏幕的坐标）。
3. 跑任务前必须 `goto_main()`（`alas.py::goto_main` 的内容），否则从任意页起步会 `GamePageUnknownError`。
4. 页面未知要**真的重启应用**：`am force-stop` / `am start -n` 必须真转发，
   否则"重启"是空操作，会永远卡在结算页。
5. `screenshot()` 自己按需抓帧（0.3–0.4s 节流、点击后强制刷新），
   不要"点击后才喂下一帧"——ALAS 的 `ui_get_current_page()` 未知页会连续重试，队列喂图会死锁。

## 入口与参数（不再硬编码）

```bash
# device-free：任务表 + 配置生成，不连设备
python tools/bridge/bridge_live.py --check
# 真机：ALAS 原生任务逻辑，动作用 adb 执行
python tools/bridge/bridge_live.py --task commission --until-done --max-seconds 180
# 只决策不点击（零消耗验证动作序列）
python tools/bridge/bridge_live.py --task daily --steps 3 --dry
```

参数优先级：命令行 > 环境变量（`ALAS_ROOT`/`ALAS_ADB`/`ALAS_SERIAL`/`ALAS_PACKAGE`/`ALAS_CONFIG`）> 仓库内 `alas/` > 旧 cangku 路径。

`bridge_conf.ensure_bridge_config()` 会用 `alas/config/template.json` 生成
`alas/config/bridge.json`（固定 `ScreenshotMethod=ADB`：MuMu 12 上 `nemu_ipc` 常失效；
`ControlMethod` 保持 `MaaTouch`）。

## 与队列/台账的关系

- 队列里 `kind: "bridge"` 的单元，`ref` 直接写 ALAS 任务名（`commission`/`daily`/…），
  到期判定仍由 `maa_queue` 的 `window/every_min/max_runs/gate` 做；
- 执行由 runner 拉起 `bridge_live.py`，把 RESULT 行（actions/steps/elapsed）原样记进台账；
- 桥**不产出** navigational 证据（它不走页面图），所以不影响 `edges.json` 的 evidence；
  但可以把"任务成功/失败 + 用时"写进台账，供调度器回填 `next_due`。

## 已验证

- device-free：从仓库 `alas/alas.py` 解析出 **48 个可桥接任务**；生成 `alas/config/bridge.json`。
- 历史真机（cangku 版 ALAS，toolkit python）：`daily` 3 步到达每日页、`commission` 5 步完成领奖。
- 本机/远端都不再带 ALAS 的 toolkit python（py3.7 代），
  新环境跑真机桥需要先装 `opencv-python-headless numpy pyyaml pywebio uiautomator2 adbutils`
  （`cnocr/mxnet` 只有 OCR 路径需要，`module/base` 里是懒加载）。
