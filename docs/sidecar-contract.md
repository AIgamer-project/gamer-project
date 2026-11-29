# 侧车协议 v1（Sidecar Contract）：把 ALAS 这类大东西变成"扩展"

## 目标

ALAS 有 2000+ 文件、101 个 pinned 依赖、任务逻辑全在 python 里。
**不搬进我们的仓库、不侵入我们的构建、不共享进程内存**，而是当成一个**可执行侧车**：

- 宿主（Host）拥有：设备（adb / MAA）、台账、队列、安全策略、日志、超时；
- 侧车（Plugin）拥有：任务逻辑（ALAS 本体）；
- 二者只通过 **stdio 上的 JSONL RPC** 通信，侧车永远不碰 adb、不写台账。

这样 ALAS 升级只换侧车目录，我们的 Runtime 一行不改；侧车崩了只影响一个任务。

## 清单（manifest.json）

```json
{
  "name": "alas",
  "api": "sidecar-v1",
  "exec": ["python", "sidecar.py"],
  "capabilities": ["screenshot", "click", "swipe", "app_lifecycle"],
  "tasks": ["freebies", "commission", "daily"],
  "limits": {"max_actions": 400, "max_seconds": 900}
}
```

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
| host→plugin | `{"t":"res","id":"2","ok":true,"result":{...}}` | 宿主对侧车请求的回复 |

**规则**
1. `id` 由发起方分配，全局唯一（host 用 `h1,h2…`，plugin 用 `p1,p2…`），回复必须带原 `id`。
2. 任何一方收到不认识的 `op` → 回 `ok:false, error:"unknown op"`，不崩。
3. 宿主对 `device.click` 强制：动作预算（manifest limits）、安全策略（禁点区域/节点名）、包名白名单。
4. 侧车禁止直接 import adb / subprocess 调用设备（契约而非技术限制；违反者在 review 时拒收）。
5. 超时由宿主计时；超时先发 `cancel`，再 SIGTERM。

## 目录

```
tools/sidecar/
  host.py            # 宿主：拉起侧车、替侧车执行设备动作、记台账
  protocol.py        # 消息封装/解析（纯 stdlib）
  executors/alas/
    manifest.json
    sidecar.py        # ALAS 侧适配：StubDevice 的方法全部转成 device.* RPC
  test_sidecar.py
```

## 多开（多实例）

一个"实例"= (serial, package, config)。宿主按实例清单并发拉起侧车：

```json
{"instances": [
  {"id": "slot1", "serial": "emulator-5554", "config": "bridge_slot1"},
  {"id": "slot2", "serial": "127.0.0.1:7555",  "config": "bridge_slot2"}
]}
```

```bash
python host.py --manifest executors/alas/manifest.json --task freebies --instances instances.json
```

- 每个实例：一个独立侧车进程 + 一条独立 adb 连接 + 独立动作预算 + **独立台账键**
  （`date|sidecar:alas:<instance>|task`）；
- 侧车通过环境变量 `INSTANCE_ID` / `INSTANCE_CONFIG` 得到自己的身份与配置，
  互不共享内存、不共享序列号；
- 宿主自动发现设备：写死的 serial 不在线时落到在线设备（MuMu 端口会在 16384/7555/emulator-5554 间漂移）。

实测（2026-11-29，两台 MuMu 同时开）：slot1=`emulator-5554`、slot2=`127.0.0.1:7555`，
各跑 19 个动作、台账两条独立记录（都停在 cnocr OCR 墙）。

## 沙箱：让"侧车碰 adb"变成做不到

契约不是口头承诺：侧车在执行任务前调用 `sandbox.forbid_shell()`，
之后 `subprocess.*` / `os.system` / `os.popen` 一律抛 RuntimeError。
想放行（侧车自己要拉子服务）设 `SIDECAR_ALLOW_SUBPROCESS=1`。
自测里有一条"侧车的 subprocess 被沙箱拦住"。

## 与三条路线的关系

| 路线 | 谁执行 | 是否走侧车 |
|---|---|---|
| 编译路线 | `maa_runner.exe`（MAA pipeline） | 否 |
| **运行时路线** | **侧车宿主 + ALAS 侧车** | **是** |
| 探索路线 | Studio MCP + AI | 否 |

队列里 `kind: "plugin"` 的单元：`ref` 写侧车任务名（`alas:freebies`），
宿主把结果与用时写进台账，由调度器回填 `next_due`。

## 已实现 / 待实现

- 已实现：协议、宿主（设备代理 + 动作预算 + 超时 + 台账）、ALAS 适配器、fake 侧车自测。
- 待实现：宿主的 C++ 版本（供 `maa_runner` 直接调用，免 Python 依赖）、侧车沙箱（限制文件系统写）。
