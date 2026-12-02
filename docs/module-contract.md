# 模块协议 v1（Module Contract）：把 ALAS 这类大东西变成"扩展"

## 一句话（给不看代码的人）

**模块 = 一个能独立开关的功能包。** 装上就能用，卸掉不影响别人；
它自己带运行环境和配置，主程序只管给它设备（截图/点击）和记账。

## 目标

ALAS 有 2000+ 文件、101 个 pinned 依赖、任务逻辑全在 python 里。
**不搬进我们的仓库、不侵入我们的构建、不共享进程内存**，而是当成一个**可执行模块**：

- 宿主（Host）拥有：设备（adb / MAA）、台账、队列、安全策略、日志、超时；
- 模块（Plugin）拥有：任务逻辑（ALAS 本体）；
- 二者只通过 **stdio 上的 JSONL RPC** 通信，模块永远不碰 adb、不写台账。

这样 ALAS 升级只换模块目录，我们的 Runtime 一行不改；模块崩了只影响一个任务。

## 清单（manifest.json，v2）

```json
{
  "name": "demo",
  "api": "module-v1",
  "runtime": {"exec": ["python", "module.py"], "cwd": "."},
  "capabilities": ["screenshot", "click", "key"],
  "tasks": ["demo"],
  "device": {"resolution": [1280, 720], "package": "com.bilibili.azurlane"},
  "limits": {"max_actions": 5, "max_seconds": 30, "max_key_events": 3}
}
```

- `runtime.exec` 就是模块自己的解释器与依赖（**模块自带环境**，宿主只提供设备）；
- `capabilities` 决定宿主放行哪些 op，**没声明的一律拒绝**（fail-closed）；
- v1 清单（`exec`/`app_lifecycle` 平铺）自动升到 v2，老模块不用改；
- `host.py --describe` 打印能力、任务表、校验结果。

| 能力 | 放行的 op |
|---|---|
| screenshot | `device.screenshot` |
| click | `device.click` |
| swipe | `device.swipe` |
| key | `device.key`（back/home/menu/enter/power，另有 `limits.max_key_events`） |
| app | `device.app`（start/stop/running；`package` 必须在 `device.package` 白名单内） |
| long_press | `device.long_press` |
| text | `device.text`（默认不给，需要单独声明） |

## 通用性：模块不限 ALAS

`tools/modules/demo/` 是一个 40 行的最小模块（取帧→点击→BACK→汇报），
自测里用它证明宿主对任何执行者一视同仁（不特判 ALAS）。

## 协议（每行一个 JSON，host ↔ plugin 双向）

| 方向 | 消息 | 说明 |
|---|---|---|
| host→plugin | `{"t":"req","id":"1","op":"run","task":"freebies","args":{}}` | 开始一个任务 |
| host→plugin | `{"t":"req","id":"1","op":"cancel"}` | 取消（宿主超时前先发） |
| plugin→host | `{"t":"req","id":"2","op":"device.screenshot"}` | 取一帧，回 `{"result":{"png_b64":...}}` |
| plugin→host | `{"t":"req","id":"3","op":"device.click","xy":[640,360]}` | 点击（宿主执行 + 安全策略） |
| plugin→host | `{"t":"req","id":"4","op":"device.swipe","from":[x,y],"to":[x,y],"ms":400}` | 滑动 |
| plugin→host | `{"t":"req","id":"5","op":"device.app","action":"start|stop|running"}` | 应用生命周期 |
| plugin→host | `{"t":"evt","op":"log","level":"info","msg":"..."}` | 日志（宿主统一落盘） |
| plugin→host | `{"t":"res","id":"1","ok":true,"result":{"steps":23}}` | 任务结束（或 `ok:false` + `error`） |
| host→plugin | `{"t":"res","id":"2","ok":true,"result":{...}}` | 宿主对模块请求的回复 |

**规则**
1. `id` 由发起方分配，全局唯一（host 用 `h1,h2…`，plugin 用 `p1,p2…`），回复必须带原 `id`。
2. 任何一方收到不认识的 `op` → 回 `ok:false, error:"unknown op"`，不崩。
3. 宿主对 `device.click` 强制：动作预算（manifest limits）、安全策略（禁点区域/节点名）、包名白名单。
4. 模块禁止直接 import adb / subprocess 调用设备（契约而非技术限制；违反者在 review 时拒收）。
5. 超时由宿主计时；超时先发 `cancel`，再 SIGTERM。

## 目录

```
tools/modules/
  host.py            # 宿主：拉起模块、替模块执行设备动作、记台账
  protocol.py        # 消息封装/解析（纯 stdlib）
  tools/modules/alas/
    manifest.json
    module.py        # ALAS 侧适配：StubDevice 的方法全部转成 device.* RPC
  test_module.py
```

## 多开（多实例）

一个"实例"= (serial, package, config)。宿主按实例清单并发拉起模块：

```json
{"instances": [
  {"id": "slot1", "serial": "emulator-5554", "config": "bridge_slot1"},
  {"id": "slot2", "serial": "127.0.0.1:7555",  "config": "bridge_slot2"}
]}
```

```bash
python host.py --manifest tools/modules/alas/manifest.json --task freebies --instances instances.json
```

- 每个实例：一个独立模块进程 + 一条独立 adb 连接 + 独立动作预算 + **独立台账键**
  （`date|module:alas:<instance>|task`）；
- 模块通过环境变量 `INSTANCE_ID` / `INSTANCE_CONFIG` 得到自己的身份与配置，
  互不共享内存、不共享序列号；
- 宿主自动发现设备：写死的 serial 不在线时落到在线设备（MuMu 端口会在 16384/7555/emulator-5554 间漂移）。

实测（2026-11-29，两台 MuMu 同时开）：slot1=`emulator-5554`、slot2=`127.0.0.1:7555`，
各跑 19 个动作、台账两条独立记录（都停在 cnocr OCR 墙）。

## 沙箱：让"模块碰 adb"变成做不到

契约不是口头承诺：模块在执行任务前调用 `sandbox.forbid_shell()`，
之后 `subprocess.*` / `os.system` / `os.popen` 一律抛 RuntimeError。
想放行（模块自己要拉子服务）设 `MODULE_ALLOW_SUBPROCESS=1`。
自测里有一条"模块的 subprocess 被沙箱拦住"。

## 与三条路线的关系

| 路线 | 谁执行 | 是否走模块 |
|---|---|---|
| 编译路线 | `maa_runner.exe`（MAA pipeline） | 否 |
| **运行时路线** | **模块宿主 + ALAS 模块** | **是** |
| 探索路线 | Studio MCP + AI | 否 |

队列里 `kind: "plugin"` 的单元：`ref` 写模块任务名（`alas:freebies`），
宿主把结果与用时写进台账，由调度器回填 `next_due`。

## 已实现 / 待实现

- 已实现：协议、宿主（设备代理 + 动作预算 + 超时 + 台账）、ALAS 适配器、fake 模块自测。
## OCR 为什么不该由宿主提供

ALAS 的 OCR 是它黑盒内部的一环（`module/ocr/al_ocr.py` → cnocr 1.2.2 → mxnet）。
把它做成宿主的 `device.ocr` 等于往黑盒里塞东西，破坏"模块自带运行时"的自洽性。

事实核查：`mxnet==1.9.1` **没有 Windows wheel**（只有 manylinux/macOS），
所以"pip 装个 py3.8 环境就有 OCR"这条路在 Windows 上不成立——ALAS 发行版是自带 toolkit python 的。

模块自洽的两条路（都不经过宿主）：
1. **复用 ALAS 分发包自带的 toolkit python**（它里面 mxnet 是预编译的）；
2. **在模块目录内提供 cnocr 兼容层**（例如 onnxruntime/rapidocr 实现 `CnOcr.ocr()` 的返回形状），
   对 ALAS 来说仍然是"本地依赖"，宿主完全不知情。

## 待实现

- 宿主 C++ 版本（供 `maa_runner` 直接调用，免 Python 依赖）
- 模块沙箱加强（文件系统写限制、Job Object 资源配额）
