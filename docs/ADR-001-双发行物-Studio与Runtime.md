# ADR-001 双发行物：Studio（作者态）与 Runtime（运行态）

- 日期：2026-11-28
- 状态：**已接受**（架构方向定案；P0 未开工）
- 范围：本文只定边界、契约、分期与验收口径，不写实现。
- 关联：`docs/结构图.html`（四宿主 + JIT 闭环）、`docs/schedule-master-plan.html`（v4 队列）、
  `docs/progressive-automation.md`（渐进式自动化原则 P1–P4）、`docs/固化两级-操作层合并设计.md`、
  `docs/coverage.md`（覆盖/缺口数值）

## 1. 决策

**一份产物，两个发行物，共用一个执行器。**

- **Studio（作者态）**＝现在的 MCP + 四宿主 Agent + 探索/归纳/compile。负责**产出新知识**。
- **Runtime（运行态）**＝不含 LLM、不含 MCP、不含 Agent Loop 的机械执行程序。负责**消费已编译单元**。
- 两者之间的唯一契约是**产物包**（`pack.json`，v2 扩展自现有 `task_queue/master.json` schema 1）。
- 二者**不是两个进程通信**，而是同一份 C++ 执行器的两个 `main`：`maa_mcp_server.exe`（Studio）与 `maa_runner.exe`（Runtime，待建）。

明确否决：**在 MCP 与 MuMu 之间插一个"机械脚本服务"进程**。理由见 §6。

## 2. 背景

系统在变复杂，且最终要交给"不想碰 AI、只想白嫖别人配置"的普通人。当前所有能力都绑在
Studio 一侧：34 个原语、探索与编译、排期内核都长在 MCP 进程里，`main.cpp` 只有 stdio
JSON-RPC 一条入口。于是"不需要 AI 也能每天跑"这件事根本无处落地。

同时，机械化的产物已经存在且有规模：`coverage.md` 记 **compiled 31 / 分类页覆盖 33·53**。
也就是说 Runtime 今天就能零 token 跑 31 个流程，AI 只在新页面（剩余 20 页）与改版降级时上场。

## 3. 两态定义

| | Studio（作者态） | Runtime（运行态） |
|---|---|---|
| 组成 | MCP + 四宿主 Agent + progressive/compile + 模板管线 | MaaFramework + 执行器 + 队列 + 台账 + 恢复 + 状态 |
| LLM 依赖 | 需要 | **零 token** |
| 何时运行 | 新页面 / 游戏改版 / 连续失败降级 | 常驻，每天开机就活着 |
| 用户 | 你 / 配置作者 | 普通人 |
| 判据 | **是否产出新知识** | 只消费 |

分界线一句话：**产出（探索、归纳、编译、制模板）归 Studio；消费（执行已编译单元、排期、回填、报错）归 Runtime。**
执行器（`progressive.cpp` / `plan_runner.cpp` / `recovery.hpp` / `guard.hpp` / `safety.json`）**两端共用**，
所以是 build target 的差别，不是协议边界。

## 4. 唯一契约：产物包 `pack.json`

不发明新格式。现有 `maa-alas/task_queue/master.json`（schema 1，已含 `units[].when`
的 window/every_min/max_runs/max_attempts/refill_min/backoff、`snapshot.proposal_sha`、`gate`）
就是包的内核，扩展成 schema 2 即可。

```jsonc
{
  "schema": 2,
  "id": "BLHX-STD",
  "version": "2026.11.28",          // 包版本
  "fingerprint": {
    "maafw": "5.16.0",              // 头文件与 dll 必须同版本，ABI 不匹配会崩
    "resolution": [1280, 720],      // 图像坐标的基准，缩放目标 short_side=720
    "classifier_sha": "…",          // pages/labels 模板集指纹
    "graph_sha": "…",               // pages.json + edges.json 指纹
    "safety_sha": "…"               // safety.json 唯一真相的 sha256（等值指纹，不做版本区间）
  },
  "units": [ { "id": "EXERCISE", "kind": "task", "ref": "TASK_EXERCISE_RUN", "when": {…}, "snapshot": {…} } ],
  "artifacts": { "pipeline": [...], "proposals": [...], "labels": [...] }   // 包内清单，逐文件哈希
}
```

规则：

1. **指纹不符 = 拒绝启动**（fail-closed，沿用 `safety.json` 的哲学），并输出人话原因。
2. **包是纯数据**：无代码执行面、无账号、无凭据、无 adb 路径。这是"可以互相传"的前提。
3. **单元 ABI**：Runtime 只认 `unit`，不认 proposal 语义（proposal 是 Studio 的中间态）。
4. 命名避开冲突：仓库里 `--manifest` 已被资源管线占用（`main.cpp`），故包文件叫 `pack.json`。
5. **指纹只做等值比较**：分辨率、classifier_sha、graph_sha、safety_sha 不符即拒绝，不引入版本区间 / 兼容矩阵 / 继承覆盖（用户明确要求"尽量摆脱 Maa 的特殊规则"）。
6. `classifier_sha` 的规范化规则（`sort_keys` + 紧凑分隔符 + UTF-8 不转义）必须由 Studio 与 Runtime 共用同一实现，否则同一份数据算出不同值；实现见 `maa-alas/pack.py`。

## 5. 未实现清单（按"卡住谁"分类，全部带证据）

### 5.1 共用层的债（同时卡住 Studio 与 Runtime，优先级最高）

| # | 痛点 | 证据 | 后果 |
|---|---|---|---|
| 1 | **判定层是唯一硬伤**（已决定滞后） | 结算页只有 S/D 两张真样本；`EXP_INFO_C` 在 D 页误命中 0.953；`BATTLE_STATUS_*` 全族 0.00–0.50（`docs/schedule-master-plan.html` §⑤） | Studio 会把误判编译成规则（违反 P1）；Runtime 会静默走错页。**2026-11-28 决定：不投入**——框架里几乎见不到"战斗失败"，绝大多数是提前撤离，失败结算到开发后期才需要，等因素真的出现再补 |
| 2 | **调度内核写了但没接线** | `maa-mcp/include/maa_mcp/task_queue.hpp` 796 行、header-only、device-free；`grep -rn "task_queue::" src include` **0 命中**；`mcp_tools.cpp` 无 queue 工具 | 计划说"v4 待批"，实际内核是死代码：无调用方、无主循环、无测试接线 |
| 3 | **没有"无 AI 主循环"** | `main.cpp` 只有 stdio JSON-RPC；`maa_status/maa_safety/maa_report` 是各自 `#include` .cpp 单独编译的**只读 CLI**；全仓无 no-agent 模式 | Runtime 整条不存在（见 5.3） |
| 4 | **产物没有指纹/版本** | `master.json` schema 1 只有 `proposal_sha`，无 MaaFW 版本、分辨率、分类器 sha、包版本 | 无法"拒绝启动"，跨机器/换版本必炸且无解释 |
| 5 | **失败语义停在日志** | 台账 `ledger_key(date, manifest_id, index, unit_id)` 只记成功/第 N 次失败 | 普通人拿到的是日志，不是"卡在哪一页、下一步干什么" |
| 6 | **L2 操作合并未做** | `progressive.cpp:1202` 无条件 `classify(before)`（每步 1 次截图 + 53 页匹配） | 运行态也付这份成本：慢、截图多、盘耗大 |
| 7 | **盘耗无 TTL**（已决定滞后） | `graph/failed_clicks` 3,681 张 / 3.25 GiB；10 次/天任务 ≈ 71 MB/天、2.1 GB/月 | 产品化不可接受，但**开发阶段磁盘无压力，2026-11-28 决定推迟到 P3 之后再谈**；只保留"tick 一律 recorder OFF"这条零成本纪律 |

### 5.2 Studio 独有缺口

- 分类页覆盖 **33 / 53**，剩余 **20 页**未覆盖。
- 4 个任务未编译：`TASK_COMMISSION_CLAIM`（contradict=6）、`TASK_MAIL_CLAIM_ALL`（support=0、success_outcome 非法、邮件阻塞）、`TASK_MISSION_CLAIM`（contradict=1）、`TASK_WEEKLY_CLAIM`（support=1 < 3）。
- **11 个阻断**＝"页面可达但无任务覆盖"：`page_island_{manage,map,order,season,shop,storage,technology,transport}`、`page_main`、`page_shop`、`page_supply_pack`。
- v4 排期计划仍"待批"，`safety 闸门（待补）`、`D1 结算页判定 → 一实现多 scope` 仍是待办。

### 5.3 Runtime 独有缺口

- **整条不存在**：无 `maa_runner`、无包导入、无指纹校验、无单元执行主循环、无面向普通人的错误面板、无版本/降级路径。
- 可复用种子已就位：`task_queue.hpp`（内核）、`maa_status.exe`（状态）、`safety.json`（唯一真相）、`plan_runner`（plan v2 + 台账）。

## 6. 为什么不做"MCP ↔ MuMu 之间的中间进程"

三个硬冲突（不是风格问题）：

1. **ADB 单客户端**：Controller 会话 `127.0.0.1:16384` 独占、单线程串行。中间层要动手就得持 controller → 要么抢端口，要么把 34 个原语重写一遍。
2. **守卫失效**：出队守卫要查台账 / `gate` 编译状态 / `proposal_sha` 快照，全在 MCP 侧；跨进程＝复制状态＝静默走错页（破坏 P4）。
3. **双写**：episodes / usage / 台账都在 MCP 侧回填，中间层再记一份，两本账迟早对不上。

**只有当以下任一条成立**，才把"队列 + 台账 + 计时器表"外移成独立 scheduler，MCP 降级为 worker：
① 多台模拟器/多设备并发；② 除 MCP 外还有别的客户端共享同一队列（面板、cron、手机端）；
③ 需要崩溃隔离；④ 需要独立部署/远程监控/热更排期表。

真拆时的切口：外移的**只有**队列 + 台账 + 计时器表（纯状态机，无设备依赖）；MCP 保留 34 原语 + controller 独占，只向上暴露"执行一个 unit"。

## 7. 分期与验收口径

| 期 | 内容 | 验收（能复现、有数字） |
|---|---|---|
| **P0** | `pack.json` 生成器 + `--export-pack`：把现有 `master.json` + 31 个 compiled 导出成一个包 | 干净副本目录导入后，`maa_status --pack <dir>` 列出 **31** 个单元且指纹校验通过；故意改 `classifier_sha` 后**拒绝启动** |
| **P1** | `maa_runner` 最小 main（无 AI）：读包 → 校验 → 跑一个 unit（`TASK_EXERCISE_PREPARE`）→ 写台账 | 真机一次跑通 + 台账出现一行 `index=0`；杀进程重启后不重跑当日已成功单元 |
| **P2** | 把 v4 计时器/队列接进 runner（`task_queue.hpp` 接线，`master.json` 的 when 生效） | 连跑 2 小时：`every_min=30` 到期入队 ≥4 次；`max_runs=10`/`refill_min=120` 生效；失败按 `backoff [0,60s,300s]` 重插 |
| **P3** | 导入/状态（一条命令 + 文本面板）；截图 TTL 已推迟，只需 recorder OFF | 导入外部 pack 并跑通；tick 期间不新增截图（`failed_clicks` 张数不增长） |

P3 之后若仍无第二台设备/第二个客户端，就**不要**上中间调度进程。

## 7.1 本轮外包分工（2026-11-28）

| 任务 | 派给 | 边界 | 验收 |
|---|---|---|---|
| 队列内核接线（先跑通 EXERCISE） | CodeBuddy hy4flash `cb-A` | 只新建 `maa-mcp/src/queue_cli.cpp` + `tests/queue_cli_test.py` + notes | `g++` 出 `maa_queue.exe`；`python3 tests/queue_cli_test.py` 打印 `PASSED n`；`--now` 三态（window 外 / 到期 / 已成功）逐条断言 |
| 产物指纹 `pack.json` schema 2 | CodeBuddy hy4flash `cb-B` | 只新建 `maa-alas/pack.py` + `tests/test_pack.py` | `build` 出 fingerprint；`validate` 正常 0、分辨率不符 **2** |
| L2 操作合并 | CodeBuddy hy4flash `cb-C` | 只改 `maa-mcp/src/progressive.cpp`，开关默认关 | `scripts/build.ps1` 退出码 0 + 自带 11 个 test 全过 |

派发前已备份：`F:\_xfer\backup_20261128\{progressive.cpp, task_queue.hpp, master.json}`（MD5 已记录）。仓库无 git，故以备份 + 验收复跑代替回滚。

## 7.2 本轮外包验收结果（复跑，2026-11-28）

| 任务 | 结论 | 复跑证据 |
|---|---|---|
| A 队列接线 | ✅ 通过（第 2 轮修完台账与计时语义） | `g++` exit 0；`queue_cli_test.py` → **PASSED 15**；`--now 08:31` 三单元 due、`--now 05:00` 报 `window_closed`；台账已改用 `plan::ledger_load/ledger_key/ledger_should_skip` 与 `<dir>/ledger/.plan-ledger.json`（同 `plan_runner.cpp`） |
| B 产物指纹 | ✅ 通过 | `py_compile` ok；`build` 出 fingerprint；`validate` 正常 exit 0、`--resolution 1920x1080` → 拒绝并 exit 2；`test_pack.py` **PASSED 4** |
| C L2 合并 | ✅ 代码通过，收益待真机 | `scripts/build.ps1` exit 0，22 项 test 全 PASS（含既有 `task_queue_test`）；开关 `trust_prev_page_` 默认关，关闭时 `cache_stats_json()` 输出逐字节不变；开时计数 `total=4 / reused=3 / fresh=1` |

**遗留（下一轮必须做）**：

1. **台账无时间戳** → 真实 `.plan-ledger.json` 的 outcome 没有时刻，`every_min` 无法算"上次成功 + 30min"，A 的 CLI 只能退化为"窗口起点"。→ `ledger_key` 或记录体必须加时间字段，这是 P2 的前置。
2. `refill` / `at` 两类计时条目仍未实现（`refill_min` 只在 `master.json` 里被解析）。
3. L2 只作用于 key 步 / 无 node 步（见 `docs/固化两级-操作层合并设计.md` 顶部复核修正），且复用帧的误判窗口未跑真机 → 开关保持关闭。
4. `classifier_sha` 的规范化规则（`sort_keys` 紧凑 JSON）必须由将来 C++ Runtime 复用同一实现，否则跨语言算不出同一个值。

## 7.3 P0 部分完成（2026-11-28，自查复跑）

| 项 | 结果 | 证据 |
|---|---|---|
| 版本库 | ✅ | `git init` + `.gitignore`（排除 `failed_clicks` 3.4G / `episodes` 2.5G / venv / build / 二进制）；首 commit 2318 文件 **60 MiB**；`alas/` 作为嵌入仓库记 gitlink（保留上游 commit） |
| 台账时刻 | ✅ | `plan_schema.hpp` 升 **schema 2**：`ledger_save` 自动补 `ts`，同 outcome 不刷新（幂等）、变化才推进；新增 `ledger_load_rows` / `ledger_last_success_ms`；`queue_cli` 用真实 `ts` 算 `every_min`。`build.ps1` 25 项 PASS（含新 `ledger_ts_test`），`queue_cli_test` **PASSED 17** |
| 整包导出 | ✅ | `pack.py export-pack` 产出 **54 个产物**（graph 2 · config 1 · task_queue 1 · **pipeline 48** · proposals 2）+ `pack.json`，共 1.1 MB；目录形态逐文件重算 sha256，改一个字节→「包内文件被改动」，删一个→「缺文件」；`test_pack` **PASSED 7** |

**本节暴露的两个待办**：

1. **包里只有 3 个单元，编译产物里有 32 个任务**（`pipeline/alas_nav_tasks.json` 32 条，`coverage.md` 记的 31 已滞后）。→ `master.json` 需要把高频任务补进 `units[]`，否则"零 AI 可跑 31 个流程"只是产能在包外。
2. `pack.py` 的 `classifier_sha` 规范化规则（`sort_keys` 紧凑 JSON）必须被将来 C++ Runtime 逐字复用。

## 7.4 P1 最小 runner 落地（2026-11-28，设备无关部分已验）

| 项 | 结果 |
|---|---|
| 新 binary | `maa-mcp/src/runner_main.cpp` → `build/maa_runner.exe`（同一份执行器，无 MCP / 无 Agent Loop / 无 LLM） |
| 包校验 | 逐文件 sha256 + `graph_sha`（pages+edges 字节）+ `safety_sha` + `classifier_sha`（读 `maa-alas/graph/classifier.canon`）；任一不符 **exit 2 拒绝启动** |
| 单元解析 | `--list` / `--unit <ID>`；合成单单元 plan v2（只含白名单键）写到 `<state>/plans/unit-<ID>.json` |
| 台账预检 | 当日成功 → **exit 3 `done_today`**（重启不重跑） |
| 设备无关验收 | `tests/runner_pack_test.py` **PASSED 5**：list / dry-run / 篡改拒绝 / 跳过 / 缺 framework 拒绝 |
| 构建 | `scripts/build.ps1` 新增 runner target，整体 exit 0 / 25 项 PASS |

**两处结构性决定**（都写进实现注释）：

1. **包目录 = 执行器的工作树**：`pack.py` 的清单键改为 `maa-alas/...`、`tools/alas2maa/out/pipeline/...`，真跑时
   `chdir` 进包，`plan_runner` 里硬编码的 repo 相对路径（`maa-alas/graph`、`kCompiledTasks`、`kProposalsDir`、
   `kSafety`）零改动即可命中。
2. **规范化只在 Studio 做一次**：`classifier_sha` 的 sort_keys 规则由 Python 侧算出并落成
   `maa-alas/graph/classifier.canon`，C++ 只哈希这个文件——跨语言不再需要复现规范化。

**未验证（必须真机）**：`Session::connect` + `plan_runner::run` 的实际执行路径；ADR §7 的 P1 验收
（「真机一次跑通 + 台账 index=0」）仍需设备时间窗。

## 7.5 远端真机环境（2026-11-28 摸底 + probe 通过）

设备不在本机：本机是代码工作副本，**真机在远程 Windows 主机**。

| 项 | 值 |
|---|---|
| SSH | `fs@192.168.1.5:22`（key `~/.ssh/id_ed25519_fs`，默认 shell = PowerShell） |
| 远端仓库 | `D:\project\maaproject`（**旧快照**：没有 pack.py / queue_cli / runner_main，需自带二进制） |
| MaaFramework 运行时 | `D:\project\maaproject\runtime\bin`（MaaFramework.dll 2.6 MB / MaaToolkit / MaaAdbControlUnit / opencv_world4_maa / onnxruntime，全套） |
| 模板图 | `D:\project\maaproject\tools\alas2maa\out\image`（alas/、local/） |
| MuMu | `D:\MuMu Player 12`，adbd 监听 **127.0.0.1:16384**（进程 MuMuVMMHeadless），adb = `D:\MuMu Player 12\nx_main\adb.exe` |

**部署与执行回路（已跑通）**

1. 本地 `pack.py export-pack` → `zip`（1890 文件 / 8 MB，含 image/）→ `scp` 到 `D:/project/_xfer/`
2. `scp maa_runner.exe` → `D:/project/maaproject/maa-mcp/build/`
3. 远端 `Expand-Archive` 解包，然后：
   `maa_runner.exe --pack D:\project\_xfer\pack --probe --framework-dir D:\project\maaproject\runtime\bin --resource D:\project\_xfer\pack\tools\alas2maa\out --device 127.0.0.1:16384 --adb-path "D:\MuMu Player 12\nx_main\adb.exe" --save-shot D:\project\_xfer\shot.png`

**probe 结果（exit 0）**：`framework_loaded=true`、`connected=true`、`screenshot_ok=true`、截图 1280x720x3；
画面 = 碧蓝航线**演习页**，赛季剩 1天02:07，**演习次数 5/10**，02:07:50 后 +1，无弹窗。

→ 设备侧链路（框架加载 / adb 控制器 / 截屏）全部打通；**唯一未验的是 `plan_runner::run` 真跑单元**，因为那会消耗演习次数（5→4），需要明确授权。

## 7.6 第一次真跑：被门禁拦住（0 次消耗）

2026-11-28 远端真跑 `unit=EXERCISE`，结果 **exit 5，未碰设备**：

```
unit EXERCISE 的 ref=TASK_EXERCISE_RUN 未编译（alas_nav_tasks.json 共 32 个任务里没有它）
相近已编译任务: TASK_EXERCISE_OPEN, TASK_EXERCISE_PREPARE
```

**根因**：`master.json`（2026-11-26 手写）把 EXERCISE 指向 `TASK_EXERCISE_RUN`，但编译产物里只有
`TASK_EXERCISE_OPEN` / `TASK_EXERCISE_PREPARE`。→ 呼应 §7.3 的待办：**`units[]` 与编译产物没对齐**。

**已修**：把门禁从 `plan_runner` 内部前移到 runner 选单元阶段（`kExitNotCompiled = 5`），
报错带"相近已编译任务"，且**在连接设备之前**返回。

## 8. 风险

1. **判定层鲁棒性 > 架构**。给普通人用的第一原则是**失败即停 + 说人话**，不允许"尽力而为"。33/53 的覆盖率意味着 20 个页面会走"未知页"分支，必须有明确出口而不是空转。
2. **包里不能有任何账号/凭据**，只有流程产物。一次泄露就毁掉整个"白嫖分发"模型。
3. **版本漂移**：MaaFramework 头文件与 dll 不同版本会崩（`maa-mcp/README.md` 已写明），故指纹必须先于任何分发功能落地。

## 9. 依据

- `docs/coverage.md` — compiled 31 / 覆盖 33·53 / 未编译 4 / 阻断 11
- `docs/schedule-master-plan.html` §⑧ 进程模型（已定：调度在 MCP 进程内）
- `docs/固化两级-操作层合并设计.md` — L2 `progressive.cpp:1202` 未做
- `docs/progressive-automation.md` — P1–P4 原则、JIT 语义
- `maa-alas/task_queue/master.json` — 包契约的现状（schema 1）
- `maa-mcp/include/maa_mcp/task_queue.hpp` — 队列内核（796 行，0 调用点）
- 配图：`docs/架构-双发行物-Studio与Runtime.drawio` / `.png`
