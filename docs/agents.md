# Agent 名册（总控维护）

> **2026-11-20 拆分**：本文件只留**跨项目**内容（名册 / 派活纪律 / 额度阶梯 / 外部评审 / MAA 工程）。
> 各工程自己的进度与批次记录已分到各自仓库：
>
> | 工程 | 名册位置 |
> |---|---|
> | FPS | `F:\Project\game\FPSGame\docs\agents.md` |
> | 反编译（Arknights） | `F:\Project\decompilation\Arknights\docs\agents.md` |
> | MAA / 工具链 / 跨项目 | 本文件 |
>
> **写名册的规矩**：工程内的事写工程自己的 agents.md，只有「跨项目」的才写这里。
> 单条记录不超过 60 行；超过就拆成独立文档，名册只留一行指针。

| 写哪里 | 写什么 |
|---|---|
| `FPSGame/docs/agents.md` | Unity 资产、配置表、UI、音效、存档、图标、武器 prefab —— 一切 FPS 工程内的事 |
| `decompilation/docs/agents.md` | il2cpp 生成器、六轴指标、v13/v14/v15 树、`this` 偏移、CS0115 —— 一切反编译的事 |
| 本文件 | 会话名册、派活纪律、额度阶梯、外部资料评审、MAA 工程的代码与指标 |

## 0. 结构基线（初始提示词必带，2026-11-22 冻结）

> 本项目任何会话开工前先看这张图；讨论架构、加路线、改内核之前，先确认改动落在哪一层。
> 可视版：`docs/结构图.html`（15 节点，单文件，双击打开，不依赖网络）。
> **不要用截图代替**：截图是二进制、会静默过期、改一个字就失效；HTML 是文本，可 diff、可 grep、可随代码一起评审。

```text
执行链（自上而下）

[进程内 Agent]   [CLI Agent]   [TUI Agent]            [外部 Agent]
        └──────────────┼──────────────┘                    │
                       ▼                                   ▼
              [Agent Loop · 冷路径]                 [MCP 协议 · stdio]
                       │                                   │
                       └───────────► [mcp_tools ×34] ◄─────┘
                                            │
                                            ▼
                                     [Progressive] ──trace 落盘──► [产物库]
                                            │
                                            ▼
                                        [Session]
                                            │
                              [MaaFramework.dll · Resource bundle]
                                            │
                                            ▼
                                  [Controller] ──► [游戏]

JIT 固化环（离线编译，运行时只读索引）

  [Progressive] ──trace 落盘──► [产物库] ──► [归纳 + 编译] ──► [固化索引 / 缓存]
        ▲                                                            │
        └──────────────────────────── 命中 ──────────────────────────┘
```

（`[Progressive]` / `[产物库]` 在两段里各出现一次，是同一节点；不重复合计 15 个）

**开发顺序（1 → 1.5 → 2，不可并行跳过）**

| 期 | 内容 | 状态 |
|---|---|---|
| **1 期** | MCP 协议 + `mcp_tools` ×34 + Progressive + 固化（**task 级**命中）+ trace 落盘 | 已实现 |
| **1.5 期** | **Agent Loop（冷路径）**，进程内 / CLI / TUI 三个宿主共用它 | 未开始 |
| **2 期** | **状态级 JIT 派发**（当前页面 → 已编译边）、TUI 交互完善、跨游戏契约 | 未开始 |

**JIT 命中的两层定义（按图走）**

- **L-A 任务级（已实现）**：`task_index` 按 task id 命中已编译节点链
  （`progressive.cpp:1744-1802`，sha256 校验 + 10 分钟缓存），命中即机械执行，**跳过重新规划**。
- **L-B 状态级（2 期）**：按「当前页面/状态 → 已编译边」命中，命中即跳过该步判页与决策。
  图上的 `固化索引 → Progressive` 只有在 L-B 落地后才是完整语义；**当前只有 L-A，每步仍要 classify**。

**节点清单（15）**：进程内 Agent · CLI Agent · TUI Agent · 外部 Agent · Agent Loop · MCP 协议 · mcp_tools ×34 · Progressive · 产物库 · 归纳+编译 · 固化索引 · Session · MaaFramework.dll · Controller · 游戏

**四条不可破的约束**

1. **唯一执行入口**：所有路线最终只能落到 `mcp_tools`。任何宿主里出现「自己判页 / 自己点」，即设计错误。
2. **路线只做三件事**：参数解码、结果编码、错误翻译。决策逻辑一律在内核或 Agent Loop；
   **规则型决策器**（`plan_runner` 的 on_fail/once_per_day、`watch_policy` 的轮询策略）属内核侧，不算路线。
3. **JIT 环方向固定**：`Progressive → 产物库 → 归纳+编译 → 固化索引 → Progressive(命中)`。
   编译在离线（`compile.py`），运行时只读索引；**不写第二套固化编译器**。
4. **guard 必须在核心里**：安全闸门不允许放在路线层，否则未接入的路线就是漏洞。
   ⚠️ **现状不满足**：黑名单只在 `compile.py`（编译期排除）与 `plan_runner`（计划执行前）生效，
   `Progressive::task` 无校验 → `maa_task` 可跑任何已编译 id。**1.5 期开工前必须补**。

**图与文档一致性检查**（改图必须同步改本节）

```powershell
python tools/check_structure_md.py     # 期望 PASS n=15
```




> **2026-11-20 23:30 分工升级（工程师制）**：三个工程会话不再只是「里程碑会话」，
> 而是**工程师**——自己读、自己写、自己跑验收、自己留证据。
> 总控只做三件事：定里程碑与验收口径、拆跨项目依赖、抽样核验；**不再直接改任何工程的代码**。
> 完整边界与纪律见 `docs/分工结构v2-工程师制.md`。

每个专员会话用 `/api/experimental/session/{id}/instructions/entries/charter`
挂一条职责边界，新任务按边界派发。

## 工程师（原「工程主会话」，现已升级为动手角色）
| 会话 | id | 目录 |
|---|---|---|
| **反编译工程师** | ses_e6566ed86ffe5WHQvcnvrOI46r | F:/Project/decompilation |
| **MAA 工程师** | ses_e2b99b166ffePMCml7Ln521KGY | F:/Project/maaproject |
| **FPS 工程师** | ses_e24e472afffeRSfFXRDmXH3lje | F:/Project/game/FPSGame |
| FPS 资产台账 | ses_e3b0cf4e2ffeo3W315jjHWDgex | F:/Project/game/FPSGame |
| FPS 美术生成 | ses_e36379347ffe103PhPmITrXsmJ | F:/Project/game/FPSGame |

## MAA 工程师制 · P0 收尾 + P1 起点（2026-11-21 00:20）

> 工程师自写自验，总控只提口径。命令与数字如下，均可复现。

- **P0-1 热/冷表**：新增 `maa-alas/hotcold.py` → `maa-alas/usage/hot-cold.json`。
  `hot=5 warm=12 cold=2 blocked=1`；provenance 带 `episodes=414 / task_calls=1276 / source_sha256`。
  校验：`python maa-alas/hotcold.py --check` → `fresh`。
- **P0-2 DoD 可执行化**：新增 `docs/MAA阶段DoD.md`，P0–P7 每阶段给可粘贴命令（通用门禁 + 分阶段）。
- **P0-3 A/B 骨架**：新增 `maa-mcp/tests/bench_trust_ab.py`，无设备干跑输出
  「TASK_EXERCISE_PREPARE steps=4 / 可复用 3 次」（上限估算，不等于收益）。
- **P0-4 命名**：代码里 `L1/L2/L3` 指代分层/缓存的用法已清零
  （`progressive.cpp` 5→0、`progressive.hpp` 2→0、`mcp_tools.cpp` 3→0、`maa_api.hpp`/`recovery.hpp`/`route_cache.hpp` 各 1→0）；
  历史文档保留原文，按 `docs/AGENTS.md` 的映射表读作 C1/C2/C3。
- **P1 D 层基线（实测）**：`python maa-mcp/tests/d_layer_bench.py -n 300`
  → `p50=0.0387 ms / p90=0.0717 / p99=0.1456`；请求 116 B / 响应 450 B。
- **P1 识别成本（真框架实测）**：`python maa-mcp/tests/recognize_cost_probe.py`
  → 53 页单次全量 **183.1 ms**（单页均值 3.45 ms，p90 4.10）。
  这裁决了 20.35 ms（cv2 微基准）与 705 ms（回归斜率）之争：**两边都不对**，
  真框架下单页有固定开销（模板解码 + ROI + detail JSON），不是纯 matchTemplate。
- **P1 四段计时**：`capture_ms/classify_ms/probe_ms/click_ms` 已写入 trace（step 级 + task 汇总），
  `maa_page` 返回体也带 `capture_ms/classify_ms`；统计器 `maa-mcp/tests/phase_stats.py`。
  当前 `含四段字段的步 = 0 / 1048`——**历史 trace 没有这些字段，p50/p90 必须等新样本**，不用估算填表。
- **卡点**：`MaaDbgControllerCreate` 在本机运行时不可用（缺 `MaaDbgControlUnit.dll`），
  所以 `phase_probe_dbg.py` 走不通；识别成本改用 `recognize_cost_probe.py`（ctypes 直连真 DLL，无 controller）绕开。

## MAA 演习全自动 · 经验教训（2026-11-28）

> 详情见 `docs/_经验教训_演习全自动.md`（14 节 / 593 行，每条都带实测证据）。
> 下次动演习链路**先读那一页**。这里只留必须立刻记住的结论。

**三条不可违反的原则**

1. **改了 C++ 必须校验远端 exe 里含新字符串**（不是看时间戳、不是看 scp 成功）。
   本次 90% 的无效分析都源于「远端跑的是 11/27 旧 exe」这一个疏漏。
   校验：读 exe 字节、搜 `retreat_verified` / `absent_nodes` / `absent_require_seen`。
2. **结算页只是「这场结束了，退出到下一步」的标记**，不参与输赢判定（用户口径）。
3. **防输只有血条一条路**：血量 ≤0.4 立刻撤退，撤退后必须验证战斗真的结束。

**关键实测数字**

```
结算模板唯一可用            BATTLE_STATUS_S  （真 S 0.935，其它帧 ≤0.50）
EXP_INFO_C/D              13px 竖条过拟合，任何画面 0.84~0.95 → 纯噪声
EXP_INFO_S                真 S 帧只有 0.471（UI 已改版，模板过期）
战斗结束真信号             PAUSE_New 消失（战斗中 1.000 / 结算 0.355，分差 0.50）
血条 reverse=true 才是真的  rev=0.2791 vs fwd=0.9969（取 max 会把血量永远吃成 99.7%）
撤退模板                    ALAS 原生 QUIT_New 只有 0.806（探不到）→ 必须从真机帧重裁
poll 周期                   ≈3 秒（proposal 里 poll_ms=300 是期望值，不是实测值）
```

**工具链三个坑**

| 坑 | 正确做法 |
|---|---|
| PowerShell `-replace \| Set-Content` 毁 Python 续行缩进 | 用 Python 读-替换-写 + `ast.parse` 校验后再落盘 |
| SSH + PowerShell 引号/`&`/花括号被吞 | 写 `.ps1` 文件、scp 过去、`-Bypass -File` 执行 |
| 远端普通 python 无 cv2 | 只有 `AzurLaneAutoScript\toolkit\python.exe` 有 cv2 4.5.3 |

**流程纪律**

- 离线证据齐 → 单测绿 → dry_run → 部署校验 → **才允许真机跑 1 局**。
  本次违反此序，用户原话「还在输还在输，谁叫你输的」——明知模板全废、撤退是假撤退还跑真机，
  每把都在输且每次扣次数。
- **「watch 返回 done」不等于「做对了」**：必须核对 trace 的 `hit_node` 是可解释的真信号。
- **模板阈值必须在当前 UI 版本的真实帧上重测**：`EXP_INFO_S` 在旧截图上 0.935，
  在今晚 5 张真帧上全 0.471。
- **合成图测不出通道顺序/ROI 错位**：血条夹具必须是真机帧裁出的 `.h`。

## MAA 工程师自派记录（2026-11-21 01:05）

| # | 执行者 | 任务 | 产出 | 验收 |
|---|---|---|---|---|
| 1 | Trae（DeepSeek-V4.1-Flash，`trae_send_locked.py --owner=maa-engineer`） | 只读审计：重复截图/重复分类点 + O(N) 风险 + 合并清单，要求「文件:行」 | `docs/_审计_重复截图与重复分类.md`（136 行 / 12,029 B） | **通过**：`tools/verify_refs.py` → `TOTAL OK=69 BAD=0`；产物行数/字节已回读 |

自派纪律执行情况：
- 任务书 >500 字，已落盘 `docs/_任务书_Trae_重复截图表.md`，命令里只传路径；
- 用 `trae_send_locked.py`（单实例锁），`--owner=maa-engineer`，返回 exit 0、`typed: 1682 / left in box: 0`；
- 本批未同时派 CodeBuddy（避免同批双派）；
- 引用核验由我自己跑（`verify_refs.py` 为本轮新增工具），未外包回去；
- 新增工具：`tools/verify_refs.py`（逐条回读「文件:行」，短路径按 basename 唯一定位，输出 `TOTAL OK/BAD`，BAD≠0 退出 1）。

**同轮真机 A/B（trust_prev_page，TASK_EXERCISE_PREPARE，各 1 轮，均 `ok=true / 4 步 / reached`）**
- `trust=false`：`ep_20261121_011625`，capture_count=4，capture_ms=[69,85,85,85]，classify_ms=[51,84,82,95]，probe_ms≈[423,445,440,410]，click_ms≈[430,409,413,425]，cost 合计 4897 ms
- `trust=true`：`ep_20261121_011652`，**capture_count=1，reused=3**，capture_ms=[84,0,0,0]，classify_ms=[62,45,44,54]，cost 合计 5052 ms
- 结论：**截图次数硬证据 4→1（省 3 次，每步约 80 ms，任务级约 240 ms ≈ 4.9%）**；
  但总步耗 4897→5052（+3.2%）落在逐轮噪声带内（同任务两步间波动 ±150 ms 量级），
  **不能声称端到端有收益**。要判定收益需 ≥5 轮取中位，或用固定帧回放消除场景差异。

## 专员（只干一件事）
| 专员 | id | 归属 |
|---|---|---|
| 反编译验收 | ses_e0db7fdeaffeGXa2DNt0DULrCZ | 反编译 |
| MAA 安全闸门 | ses_e0db7fe05ffe9fPPijeDpfvxk5 | MAA |
| MAA 任务层 | ses_e0db7fdfcffe7TCJDTOB7ydZ99 | MAA |
| 外包调度 | ses_e0db7fdf3ffeOBjoGGYr6CUCBk | MAA |
| FPS 背包与装备 | ses_e0db7fe3dffekI91wfGmIep3R5 | FPS |
| FPS 交付与回归 | ses_e0db7fe2cffe833hw1eEpyZ3bv | FPS |
| FPS 剧情与任务 | ses_e0db6e535ffeIvSN3Caruyq8T0 | FPS |
| FPS 音频与特效 | ses_e0db6e524ffeI0mQEsv9h63oER | FPS |
| FPS 性能守门 | ses_e0db6e516ffekQWUsZPm73i4cM | FPS |
| FPS 美术接入 | ses_e0dbdf393ffeDOZd0733IqDfPX | FPS |
| OpenCode 基建 | ses_e0db7fdd4ffen0R2ni5PJfBTbq | 工具链 |
| 交接与周报 | ses_e0db6e509ffe853mSEEIWBYrYw | 总控 |

## 外包（Trae / CodeBuddy）

外部额度产线。**2026-11-21 起三个工程师（MAA / 反编译 / FPS）也可直接派发**，不必经外包调度；
Trae 必须走带锁入口 `trae_send_locked.py`（单实例，裸调会交错），CodeBuddy 只派 ≤5 文件的机械活。
派完由派出方自己验收，记进各自工程的 agents.md。

| 执行者 | 入口 | 额度 | 用途 |
|---|---|---|---|
| Trae CN IDE | `--remote-debugging-port=9223` + `trae_send.py` | IDE 账号积分（DeepSeek-V4.1-Flash） | 需要 IDE 上下文的多文件盘点/生成 |
| CodeBuddy CLI | `codebuddy -p --model hy4free` | 免费模型的 `costUSD: 0` | 自包含的机械改写/脚本生成 |

### 已派任务

| # | 执行者 | 任务 | 派发 | 产出 | 验收 |
|---|---|---|---|---|---|
| 1 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 美术接入清单：只读盘点 `Logs/art_demo` → `Assets/FPS/Art/Textures` 对照表 + 不执行的拷贝脚本 | 2026-11-19 17:24 | `F:\Project\game\FPSGame\docs\美术接入清单.md`（173 行）、`docs\copy_art.ps1`（86 行） | **通过**（附口径偏差说明） |
| 2 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 性能审计：只读扫 `Assets/FPS/Scripts/`，四类问题（Job/Burst 违规、主线程热点、GC、结构）清单 | 2026-11-19 18:05 | `F:\Project\game\FPSGame\docs\性能审计清单.md`（60 行，表格 27 条数据行，涉及 21 个文件） | **通过（附范围缺口说明）** |
| 3 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 音频/特效资源缺口盘点：脚本引用 ↔ `Audio/`、`Art/VFX/` 实物比对 | 2026-11-19 18:28（首次无产出，18:36 重发后成功） | `F:\Project\game\FPSGame\docs\音频特效缺口.md`（80 行，主表 36 条数据行） | **通过（1 条 .prefab 引用已按 GUID 复核）** |
| 4 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame ECS/Job/Burst 审计：补扫 `Assets/FPS/ECS/` 四类（Burst 不兼容、容器生命周期、同步点、结构） | 2026-11-19 18:44（耗时约 8 分钟） | `F:\Project\game\FPSGame\docs\ECS审计清单.md`（48 行，主表 19 条数据行，涉及 8 个文件） | **通过**（19/19 条可对上，统计 1/3/6/9 = 19 自洽） |
| 5 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 配置一致性审计：CSV ↔ 生成代码字段比对、零引用配置项、硬编码冲突 | 2026-11-19 | `F:\Project\game\FPSGame\docs\配置一致性审计.md`（107 行；一节 8 行、二节 13 行、三节 27 行） | **通过**（42/42 处「文件:行」可对上，三节 22「否」+5「是」= 27 自洽） |
| 7 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 场景索引与启动链路审计：代码场景名常量 ↔ 实际 `.unity` 文件比对、启动链路逐步追踪 | 2026-11-19 | `F:\Project\game\FPSGame\docs\场景索引审计.md`（142 行） | **通过（43/43 引用复核）** |
| 9 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 预制体绑定核对：脚本 ↔ 预制体挂载、GetComponent 依赖、UI 事件绑定 | 2026-11-19 | `F:\Project\game\FPSGame\docs\预制体绑定核对.md`（106 行） | **通过**（15/15 引用复核；结论「静态验不了」经委托方独立验证成立） |
| 10 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 音效包选型：33 条音频/特效缺口 ↔ 开源包映射 + 许可证合规 | 2026-11-19 | `F:\Project\game\FPSGame\docs\音效包选型.md`（217 行，33 条全覆盖） | **通过**（核实后纠正了任务书前提：需下载量 33 → 8） |
| 13 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 存档字段覆盖核对：SQLite KV 存储结构盘点、运行时状态 ↔ 存档字段对照 | 2026-11-20 | `F:\Project\game\FPSGame\docs\存档覆盖核对.md`（99 行） | **通过**（36/38 条可对上；2 条裸文件名 `Health.cs:20/:31` 已按同名文件判定） |
| 14 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame UI 事件绑定核对：137 个文本预制体的 Button/Toggle/Slider/Dropdown/EventTrigger 绑定 | 2026-11-20 | `F:\Project\game\FPSGame\docs\UI事件绑定核对.md`（94 行） | **通过**（7/7 引用可对上；0 交互组件为真实负结果） |
| 15 | Trae（DeepSeek-V4.1-Flash，完全访问） | FPSGame 存档补全方案：9 项未存状态逐项定级 + 最小可行改动 | 2026-11-20 | `F:\Project\game\FPSGame\docs\存档补全方案.md`（95 行 / 10,320 字节） | **通过**（9 项判断齐全；第三节为单一可验证改动） |

## 已知任务书缺陷

记录已发生的任务书（非执行方）问题，派活前对照，避免重犯。

| # | 任务书 | 缺陷 | 后果 | 修正方式 |
|---|---|---|---|---|
| 1 | 任务 3 音频特效缺口 | 指定扫 `Assets\FPS\Art\VFX\`，该目录并不存在（真实位置 `Assets\FPS\Prefabs\VFX\`、纹理在 `Assets\FPS\Art\Textures\VFX\`） | 执行方需自行改判路径；若照抄不纠，整个特效类会报「全部缺失」的假结果 | 派审计类任务前先用 `Test-Path` 核对任务书写死的目录，只写已验证存在的路径 |
| 2 | 任务 3 / 任务 4 验收脚本 | 校验脚本默认只按 `.cs` 查「文件:行」，但引用位置可能是 `.prefab` / `.asset` / `.unity` | 会把正确条目误判为「对不上」（任务 3 的 `VFX_Explosion.prefab:19556` 就是这样被误报的） | 校验时按引用行给出的扩展名分别处理：`.cs` 查行号，`.prefab/.asset/.unity` 查 YAML 行并优先用 `guid` 反查真身 |
| 3 | 任务 2 性能审计 → 任务 4 补扫 | 范围没显式列出目录：只写「扫 `Assets\FPS\Scripts\`」，未列 `Assets\FPS\ECS\`。`Scripts/` 与 `ECS/` 是两套独立代码，只写一个就等于漏一半 | 「Job/Burst 违规」类在任务 2 里 0 覆盖，等于该类完全没审计，只能靠任务 4 补 | 审计类任务书必须显式逐条列出全部待扫目录（`Assets/FPS/Scripts/`、`Assets/FPS/ECS/`、`Assets/FPS/Audio/`、`Assets/FPS/Prefabs/` 等），不写模糊主语；验收时逐目录核对覆盖情况 |
| 4 | 任务 5 配置一致性验收 | 产物里的路径可能只写文件名不写全路径（如 `WeaponData.cs:160`、`MonsterSO.cs:75`、`ClueRow.cs:10`，全在 `Assets/FPS/Scripts/` 不同子目录下），直接拼 `Assets/` + 路径会找不到 | 机械校验会把正确条目误判为「对不上」（本次 42 处引用中有 15 处是短路径） | 复核时先按 basename 建全项目文件索引，再匹配短路径；只有 basename 唯一时才可用于定行。派活时在任务书里要求「路径一律写成从 `Assets/` 起的全路径」 |
| 5 | 任务 10 音效包选型 | 任务书直接把猜测当成事实：写「33 条全都要下载音效」，实际 24 条素材已在库里、只需绑定，真需下载的仅 8 条 | 若执行方照着错前提硬做，会白下载 24 条音效、引入不必要的第三方素材和许可证负担 | 任务书里凡是未经核实的判断，必须显式标注「**这是假设/猜测，请先核实**」；核实结论与假设不符时，以核实结果为准并说明出入 |
| 6 | 任务 13 存档覆盖核对 | 产物里的引用可能只写裸文件名（`Health.cs:20`、`Health.cs:31`），而工程里有 2 个同名 `Health.cs`（`Assets/Easy Weapons/Scripts/Health.cs` 73 行、`Assets/FPS/Scripts/Game/Shared/Health.cs` 95 行） | 按 basename 建索引时会出现多候选，若不确认指的是哪一个，可能核到错文件后误判「行号不存在」 | 复核时必须：① 按 basename 建全项目索引；② 同名文件多于一个时，用「引用上下文语义 + 行内容」确认指向哪份（本例 `CurrentHealth`/`Start` 只在后者的 :20/:31，判定成立）；③ 派活时要求全路径 |

## 派活纪律（由本轮验收教训固化）

- **发现任务书前提错误时，必须先纠正再执行，不要照着错前提硬做。** 任务 10 是正面样板：它先核实了「33 条里哪些素材其实已在库里」，把需下载量从 33 压到 8，再基于更正后的前提做选型。这种行为要鼓励，不视为偏离任务书。
- **验不了就说验不了，不许凑数。** 任务 9 是正面样板：能静态确认的组合为 0 条，它如实报 0 并写清三条硬限制，没有为满足「至少 5 条」的验收要求编造条目。
- 两条合起来的意思是：**执行方对任务书的依赖程度要被压到最低，对事实的依赖要被抬到最高。**

任务 12 验收记录（预制体组件导出工具，产物 `Assets\FPS\Editor\Tools\PrefabComponentExporter.cs` 295 行 / 11,275 字节。结论由委托方复核给出）：

- 委托方静态检查全过：`using UnityEditor;` 有、namespace `FPS.EditorTools` 有、`[MenuItem]` 2 处（第 41、135 行）、`AssetDatabase.FindAssets("t:Prefab", ...)` 在第 44 行、`DisplayProgressBar`/`ClearProgressBar` 有 try/finally 保护、输出路径常量在第 17/18 行、`[Serializable]` 2 个（`PrefabEntry`、`ExportData`）、UTF8 无 BOM 写入（`new UTF8Encoding(false)`）。
- 菜单项：`FPS/审计/导出预制体组件清单`、`FPS/审计/检查组件依赖缺口`。
- 它自己加了一处任务书没要求的严谨性：`EditorUtility.ClearProgressBar()` 放在 `finally` 里（`PrefabComponentExporter.cs:71-74`），预制体加载抛异常时进度条不会卡住。
- 调度侧复验补充：剥掉字符串与注释后大括号 41/41、圆括号 139/139 完全配平（原始字符计数为 59/62 是因字符串里含 `{` `}`，不是语法问题）；`Assets\FPS\Editor\FPS.Editor.asmdef` 存在且 `includePlatforms: ["Editor"]`，菜单有宿主程序集；两个产物 `Logs/prefab_components.json`、`Logs/component_gaps.txt` 当前均不存在，说明工具尚未运行过。
- 结论：静态通过，但要真跑一次才算数——已写入「需要用户手动执行」一节。

任务 13 验收记录（存档覆盖核对，产物 `docs\存档覆盖核对.md` 99 行。结论由委托方复核给出）：

- 引用复核：委托方 36/38 处可对上；2 处是 `Health.cs:20` / `:31` 写成裸文件名，工程里有 2 个同名文件，它指的是 `Assets/FPS/Scripts/Game/Shared/Health.cs`，内容核对无误 → **判为通过**（写法不规范，不是错报）。调度侧按「语义 + 行内容」复核同一判断：该文件 95 行，`:20` 为 `public float CurrentHealth { get; set; }`、`:31` 为 `Start()` 里的 `CurrentHealth = MaxHealth;`，与报告语境完全一致；另一份 `Assets/Easy Weapons/Scripts/Health.cs` 仅 73 行且无这两个成员。
- 结论硬点：存档系统**存在**（SQLite KV，`SaveGame` + `MissionSaveStore`），但只覆盖**剧情 + 任务最终状态**；13 项对照里 9 项运行时状态全部没存。
- 最严重两条抓准了：① 任务子目标进度只在完成/失败时落盘（`MissionManager.cs:175/186`），中途退出必丢；② 已拾取物无记录（`Pickup._HasBeenPicked` 仅内存），重启后可无限刷枪/补给。
- 另有「存了但不读」2 项：`MissionSaveData.Version`、`SavedAtIso8601` 读取次数 0。

任务 14 验收记录（UI 事件绑定核对，产物 `docs\UI事件绑定核对.md` 94 行。结论由委托方复核给出）：

- 引用复核 7/7 全对（调度侧复跑一致）。
- 结论：137 个文本预制体里 Button/Toggle/Slider/Dropdown 一共 **0 个**，EventTrigger 也是 0；96 个二进制预制体（含 UI 目录 15 个）跳过。这是**真实的负结果**，不是漏查。
- 处置正确：它如实报 0 并说明「UI 交互组件全在二进制预制体里，静态查不了」，没有为凑数编条目。同时补了代码侧 `AddListener` 的 6 处接管证据，说明即使预制体侧为空也不会「点了没反应」。
- 调度侧实测：`Assets/FPS/Prefabs` 共 233 个 prefab（文本 137 / 二进制 96），`Prefabs/UI` 共 16 个（文本 1 / 二进制 15），与报告口径完全一致。

任务 15 验收记录（存档补全方案，产物 `docs\存档补全方案.md` 95 行 / 10,320 字节。结论由委托方复核给出）：

- 对 9 项逐个给出判断：必须存 3（子目标进度、任务计时、已拾取物）/ 建议存 3（背包、武器、波次）/ 不该存 3（弹药、血量、位置），每项都写了理由与「存了会有什么副作用」。
- 第三节给的是**单个可验证改动**（任务进度改「脏标记 + 0.5s 节流 + 暂停/退出兜底」），不是一堆并列任务；附 5 步验收（中途退出 → 直查 SQLite → 重进看 HUD → 完成任务回归 → 静止验证无空转写盘）。
- 引用复核 7/7 可对上（调度侧复跑一致），关键代码位置（`MissionManager.cs:175/186`、`MissionSaveStore.cs:81-97`、`Pickup.cs:58`）均成立。

## MAA 会话撞车排查（2026-11-20 03:55 实测）

**结论：没有撞车。子会话从未写过 `maa-mcp/src`。**

之前我提过「`ses_e0c67eb6`（MAA 键鼠封装与 MCP 命令，164 条消息）不是我建的，要确认有没有撞车」。现已查实：

| 项目 | 子会话 `ses_e0c67eb6` | 主线 `ses_e2b99b16` |
|---|---|---|
| 创建时间 | 11-19 19:36 | — |
| 最后活动 | 11-19 21:46 | 持续 |
| `edit`/`write` 文件总数 | **20** | 162 |
| 其中 `maa-mcp/src/**` | **0** | 4（`emulator.cpp` / `maa_api.cpp` / `mcp_tools.cpp` / `progressive.cpp`） |
| shell 里写 `maa-mcp/src` 的命令 | **0** | 24 |

子会话的 20 个写入全部落在 `C:\Users\frostnova\AppData\Local\Temp\opencode\` 下的临时分析脚本
（`check_inbox.py`、`read_tools.py`、`ops_map.py` 等）——它是**纯只读调查**，
产出的是一份分析结论（在 `21:42` 的回复里）。

它的实际贡献（对主线有用，已记录）：
- 查明「MCP 客户端」这条 agent 机制**已完整接入**（20 个 agent 控制工具 + episode→induct→compile 闭环）
- 查明 **MaaFramework 的 Agent 协议（ZeroMQ 子进程 Agent）完全没有接入**：
  头文件和 DLL 都在（`MaaAgentClient.dll` 2.2MB / `MaaAgentServer.dll` 1.3MB），
  但 `maa_api.cpp:53-70` 的 `MAA_API_FN` 白名单里**零条 Agent 函数**
- 查明输入层的缺口根因：符号表是手写白名单，框架有的函数不手工加两行就永远用不到（`maa_api.cpp:53-70`）

**冲突判定：交集为空集，无需任何回滚或合并。**

## 外部资料评审：C++ Agent 框架选型（2026-11-20 10:40）

用户给了一份 DeepSeek 对话存档（561 行 / 73,511 B），让我转给 MAA 侧评判。
原文已复制到 `docs/外部评审-C++Agent框架选型.md`。

### 文档在争什么

一个开发者想「基于 MuMu 模拟器做游戏操作 Agent」，和 DeepSeek 绕了六轮：

| 轮次 | 讨论内容 |
|---|---|
| 1 | C++ Agent 框架有哪些（GAIA C++ / Agents-SDK / mini-agent / mozilla agent.cpp） |
| 2 | Intel 平台能不能用 AMD 的 GAIA（结论：能，但吃不到 NPU） |
| 3 | Agno（7.5）vs GAIA C++（6.5）打分 |
| 4 | 换成 MAA 框架会怎样 |
| 5 | 用户自己的构想：**「宿主直接设为 MAA 二改版，省去 MCP 和 Agent 依赖的宿主开销，用 JIT 固化随时间加快」** |
| 6 | DeepSeek 最终建议：**「选 MAI 作为起点，把 JIT 固化实现为 `CustomAction` 内部的缓存层，不要引入外部 Agent 框架」** |

### 我先把关键事实量出来了（这是评判的地基）

**① 单步耗时实测**：`maa-alas/episodes/` 6 个真机 episode、24 步，每步都有 `cost_ms`：

```
min=3844 ms  max=4696 ms  avg=4288 ms  中位=4311 ms
```

**② 这 4.3 秒花在哪**（读 `src/progressive.cpp`）：

```
classify(before)      :905   PAGE_CLASSIFY（:636 run_task，超时 8000ms）
click                 ——    真机点击
sleep(settle_ms=350)  :1060  默认 350ms
classify(after)       :1066  再跑一次 PAGE_CLASSIFY
```

`classify()`（`:620-652`）每次 = 一次截图 + **53 页模板匹配**。
所以 4.3s ≈ 2×(截图+53页匹配) + 1 次点击 + 350ms settle。

**③ 用这个数评判文章的论点**

文章说「Agno 每步 40ms 框架开销会在挂机时累积，C++ 趋近于零」。代入实测：

```
40 ms / 4288 ms = 0.93%
```

**「Agno vs C++」这场争论在本仓库真实链路上影响不到 1%。** 大头是那两次 53 页模板匹配。

### 我另外核实的三条硬事实（供 MAA 侧对照）

| # | 事实 | 我查到的 |
|---|---|---|
| 1 | `MAA_API_FN` 白名单里 Agent 函数几个 | **0 个**（120 个 `fn_` 里零 Agent） |
| 2 | 是否 fork 了 MaaFramework 源码 | **没有**。`third_party/MaaFramework` 只有 `include/`（93 个头文件），**0 个 `.cpp`**；运行时 `LoadLibraryA("MaaFramework.dll")`（`maa_api.cpp:273`） |
| 3 | 仓库有没有 JIT 层 | **有**。`jit_stats.hpp`（JIT-4）、`node_cache.hpp`（JIT-3）、`disk_cache.hpp`（JIT-1/5）、`task_index.hpp`（JIT-1）、`route_cache.hpp`（JIT-2）、`usage_view.hpp`（JIT-6）、`guard.hpp`（JIT-9） |
| 4 | 固化链路在不在 | **在**。`maa-alas/compile.py`（413 行），注释写明「L1 图 → L2 pipeline：把可机械执行的边编译成 MAA 节点」，且有晋升闸门 `TASK_PROMOTE_SUPPORT = 3` |

**第 4 条最关键**：文章把「JIT 固化：AI 操作 → 机械性操作的沉淀」当作**未来要做的事**，
而这个仓库的 `compile.py` 已经在做——episode 攒够 3 个成功样本就编译成 pipeline 节点。
这一点值得在评判里正面指出。

### 已派发

给 MAA 工程会话（`ses_e2b99b166ffePMCml7Ln521KGY`）发了两条：
1. 评审任务（五节：事实主张逐条对照 / 三条路径增量价值 / 用户构想的三个分句 / 最该补的一件事）
2. 补充数据（上面那 4.3s 实测 + 一个追加问题：53 页全量匹配能不能用 RouteCache 邻居优先缩到 5~10 页）

**待它交付 `docs/外部评审-C++Agent框架选型.评判.md` 后，我逐条核验引用再写结论。**

## 模型路由全量切换 + 额度阶梯（2026-11-20 11:30）

### 一、切换结果（实测）

- **全局默认**：`opendesign/deepseek-v4.1-flash-eco` → **`tokereview/deepseek-v4.1-flash`**
  备份 `~/.config/opencode/opencode.jsonc.bak-before-tokereview-*`
- **会话**：269 个全部切到 `tokereview/deepseek-v4.1-flash`（含 9 个原本在
  `og-space-bunny-free` / `og-step-5-preview-free` 的，一并统一）

**切换用对了一个坑**：`PATCH /api/session/{id}` 返回 **204 但不生效**；
真正生效的是 `POST /api/session/{id}/model`，body 为
`{"model":{"id":"deepseek-v4.1-flash","providerID":"tokereview","variant":"medium"}}`。
第一次用 PATCH 切了 219 个，全 204 全没生效，后来复查模型才发现，改用 POST 后 218/218 成功。

### 二、relay 计费实测（这条影响决策，必须记）

tokereview **不是免费通道**：

```json
"usage": { "cost": 0,
  "opencode": { "allowance": 1.134e-05, "billing_source": "go", "list_cost": 1.89e-05 } }
```

`billing_source: "go"` —— 扣的是 **go 额度**，`cost: 0` 只是被 go 套餐先付了。
`allowance / list_cost ≈ 0.6`，也就是走 go 打了 6 折，但仍在同一个付费池。

**所以「全切 tokereview」不等于「省下 opencode-go」**，只是换了个入口。
唯一 `billing_source: null`（真不计费）的是 `or-dots-3-note`，但该通道未验证能力。

### 三、额度阶梯（已写进 `docs/模型额度阶梯与派活结构.md`）

| 层 | 执行者 | 干什么 | 花谁的额度 |
|---|---|---|---|
| **L0** | CodeBuddy `hy4free` / `hy3` | 批量只读审计、文档起草、机械重构、跑测试贴输出 | **免费**（`costUSD: 0`，日额度） |
| **L1** | Trae CN | 大块审计（要 `文件:行`）、方案、编辑器工具 | 账号积分（与 OpenCode 无关） |
| **L2** | tokereview（OpenCode 会话） | 核验、决策、落库 | go 额度（付费池） |
| **L3** | opencode-go 直连 / opendesign / pipixia | 兜底 | 各自付费 |

**规则一句话**：能让 CodeBuddy 干的别派 Trae，能让 Trae 干的别留 OpenCode。
OpenCode 会话只做「核验 + 决策 + 落库」。

**依据**：CodeBuddy `hy4free` 实测可用且 `costUSD: 0`；
Trae 第 8~36 批已证明能产出可核验的审计；OpenCode 会话的不可替代性是「有验证权」（能跑
`compile_check.ps1`、能读真实 diff、能驳回错结论），不是「打字快」。

### 四、`deepseek-v4.1-flash` 是不是 1017 版本：**查不出来，也不该猜**

做了四种探测，全部无法确定：

| 探测 | 结果 |
|---|---|
| `GET /v1/models` / `/v1/models/{id}` | 只回 `id` / `object` / `created` / `owned_by`，**无 build tag** |
| `/healthz` | 只回 `addr` / `defaultRoute` / `models` 列表 |
| `/admin` `/channels` `/station` `/info` `/version` | **全部落回同一个 endpoints 清单**（relay 只暴露 3 个端点） |
| 问模型自己「你的构建/版本号」 | 回 `{"build_or_version_tag":"unknown","is_1017":"unknown"}` —— 模型不自知 |
| 试 `#1017` `-1017` `@1017` `:1017` 等变体 id | **全部 400**（relay 只认 `/v1/models` 里的 12 个 id） |

**结论：relay 不暴露上游构建标识，无法从客户端判定。**
要确认只能问「`deepseek-v4.1-flash` 这条上游通道的提供方」（go 站），或在上游控制台看渠道备注。
**不要用「问模型自己」当证据——它答 unknown，任何声称知道的都是编的。**

## 事故与更正：给 MAA 会话推的消息变成一堆问号（2026-11-20 12:20）

### 一、事故

我在 11:01 和 12:09 给 MAA 工程会话推了两条长任务书（2909 字 / 1632 字），
**中文全部变成 `?`**：

```
seq=23477  11:01:54  字数=2909  问号=1293   ← 44% 是问号
seq=23555  12:09:39  字数=1632  问号=466
```

**根因**：PowerShell 管道往 node 的 stdin 写数据时用的是控制台代码页（GBK），
而 `team.mjs` 按 UTF-8 解码 → 中文全丢。`--stdin` 这条路在 PowerShell 下**必然坏**。

对照证据（同一份内容走两条路）：

| 路径 | 结果 |
|---|---|
| `Get-Content -Raw \| node team.mjs say --stdin` | 2909 字 → **1293 个问号** |
| `node team.mjs say --file msg.txt` | 5059 字 → **1 个问号**（正文里本来就有的那个） |

### 二、损害评估：**没有写坏文件**

查了乱码之后（`seq > 23477`）它的全部写类操作，**0 处 `write` / `edit` / `patch`**，
`shell` 命中「写入型」关键字的 5 条经逐条查看均为**只读**（`glob`、`Select-String`、
`python -c` 读文件统计）。它甚至自己在用乱码消息里幸存下来的数字重算 episode 的 `cost_ms`。

**结论：只是白跑一轮，没有污染仓库。**

### 三、修复

1. 把正确任务书**落盘进仓库**：`docs/_评审任务书.md`（8757 B，UTF-8）
2. 用 `--file` 推一条 296 字的短消息 + `--interrupt`：
   > 上两条全部作废（编码事故），任务书在 `docs/_评审任务书.md`，去读它并执行
3. 验证落地干净：`seq=23597  字数=5059  问号=1` ✅

### 四、把教训固化（防止再犯）

改了两处：

| 文件 | 改动 |
|---|---|
| `skills/opencode-external/SKILL.md` §6 排错表 | 新增一行：「给会话推中文消息，对方收到一堆 `?`」→ **`team.mjs say` 一律用 `--file`**；长任务书更稳的做法是**写进仓库只推一句「去读这个文件」** |
| `skills/opencode-external/scripts/team.mjs` 头部用法注释 | `--stdin` 示例改成 `--file` 并注明原因 |

**新规矩**：
- 给任何会话推中文 → 只用 `--file`
- 任务书超过 500 字 → 写进仓库 `docs/_任务书.md`，消息里只放路径
- 推完必须回读 DB 确认「问号数 / 字数」正常，再当成已送达

## MAA 三路并行派发（2026-11-20 12:35）

按额度阶梯把 MAA 侧的活拆成三份互不撞车的任务，同时开工：

| # | 执行者 | 额度 | 产出文件（唯一） | 核心问题 |
|---|---|---|---|---|
| 1 | **CodeBuddy hy4free** | 免费 | `docs/mcp参数校验审计.md` | 34 个 MCP 工具里还有几个「静默默认」风险 |
| 2 | **CodeBuddy hy4free** | 免费 | `docs/任务晋升现状.md` | 37 个 proposal 有几个能过 `TASK_PROMOTE_SUPPORT=3` 闸门 |
| 3 | **Trae CN** | 账号积分 | `docs/PAGE分类器性能分析.md` | 53 页全量匹配能否用「邻居优先」缩到 5~10 页 |
| 4 | MAA 工程会话 | tokereview | `docs/外部评审-C++Agent框架选型.评判.md` | 那份 DeepSeek 存档的逐条对照 |

**四份产出文件名互不重叠，改的都是 docs/ 下不同文件，不会撞车。**

### 我给它们的实测底数（省得各自重算）

```
34 个 MCP 工具；require_int ×20 / require_text ×2 / arg_int ×7 / arg_string ×25 / arg_bool ×5
maa-alas/tasks/proposals/ 37 个文件
maa-alas/graph/pages.json 24,681 B / edges.json 95,654 B / failed_clicks 1,572,864 B
maa-alas/compile.py 413 行；TASK_PROMOTE_SUPPORT = 3；TASK_ALLOWED_CONTRADICT = 0
单步 cost_ms 平均 4288 ms（24 步实测），其中约 4 秒是两次 53 页全量匹配
```

### 同时把核验工具固化了

以前每批都临时写一个 Python 脚本核验引用，这次抽成常驻工具：

```
skills/opencode-external/scripts/verify_refs.py
```

用法与判定规则写进了 `SKILL.md §6.1`。**关键规则：同名文件多于 1 个时按「未命中」算**
（这是第 34 批踩过的坑——`WeaponSystem.cs` 有两个同名文件，机械索引容易张冠李戴）。

自测：对第 37 批的 `M1911端到端验证清单.md` 跑一遍 →

```
文件:行    ok=49  bad=0
TOTAL BAD = 0
```

## 六路并行 + 两处自我纠错（2026-11-20 12:45）

### 一、并行派发（MAA 3 路 + 反编译 3 路）

| 线 | 执行者 | 产出 | 状态 |
|---|---|---|---|
| MAA-1 | CodeBuddy hy4free | `docs/mcp参数校验审计.md` | **挂死**（900s 无输出）→ 改派 Trae |
| MAA-2 | CodeBuddy hy4free | `docs/任务晋升现状.md` | **挂死** → 改派 Trae |
| MAA-3 | Trae | `docs/PAGE分类器性能分析.md` | ✅ 199 行 / 13,201 B |
| MAA-4 | MAA 工程会话 | `docs/外部评审-C++Agent框架选型.评判.md` | ✅ 149 行 / 10,672 B |
| 反编译-1 | CodeBuddy hy4free | `docs/reports/p53_this_offset_gaps.md` | **挂死** → 改派 Trae |
| 反编译-2 | Trae | `docs/reports/p54_progress_axes_audit.md` | 进行中 |
| 反编译-3 | CodeBuddy hy4free | `docs/reports/p55_cs0115_ghost_fields.md` | **挂死** → 改派 Trae |

### 二、操作教训：CodeBuddy `hy4free` 扛不住「大范围多文件审计」

**4 个 CodeBuddy 长任务全部 900 秒超时、输出文件 0 字节、stdout 全空。**

同一账号同一时刻的对照实验：

| 任务 | 规模 | 结果 |
|---|---|---|
| M1911 清单（1 个模块、5 节） | 中 | ✅ 约 15 分钟交付 102 行 |
| MCP 34 工具审计 | 大 | ❌ 900s 无输出 |
| 37 个 proposal 盘点 | 大 | ❌ 900s 无输出 |
| p53 / p55 反编译审计 | 大 | ❌ 各 900s 无输出 |
| 探测 ping（「回复 OK」） | 极小 | ✅ 15.4 秒 |

**结论：`hy4free` 适合「单一模块、单文档、边界清楚」的活；一旦要给 34 个工具逐个建矩阵、
或扫 39,162 个 cs 文件，它会卡住不出字。** 这不是额度 429（没有报错），是任务规模问题。

**新规矩**：CodeBuddy 任务书里必须写明「目标文件 ≤ 5 个、产出 1 个文档、不要求逐项穷举」；
超出的部分拆成多批，或直接给 Trae。

### 三、自我纠错 1：我给 MAA 的「4.3 秒/步」是抽样偏差

我原来给 MAA 的数据是「6 个 episode、24 步、avg 4288 ms」——那 6 个来自 `maa-alas/episodes/`，
是个小且偏慢的样本。

重算**顶层** `episodes/`（440 个 trace.jsonl）：

```
含 cost_ms 的步数: 1024
平均 2352 ms / 中位 1250 ms / min 1050 / max 18924
p10=1092  p25=1115  p50=1250  p75=2245  p90=4684
```

**中位 1250 ms，不是 4288 ms。** 已发更正给 MAA，要求把「40ms 占 0.93%」改成 1.7%~3.2%，
并撤回「53 页匹配是大头」这个前提。

MAA 的评判文档里其实**自己就用 1024 步的 median 1248 ms 复核过**（它比我先发现）。

### 四、自我纠错 2：我的 `MAA_API_FN` 计数是错的

我之前说「白名单 120 个 `fn_`、Agent 0 个」。MAA 的评判里写的是
「`MAA_API_FN` 声明 **79** 个、`MAA_RESOLVE` **61** 个、含 Agent 的 **0** 个」。

我用行首正则精确复算：

```
MAA_API_FN  行首统计: 79      ← 它是对的
MAA_RESOLVE 行首统计: 61      ← 它是对的
含 Agent 的 API_FN / RESOLVE: []   ← 0，也是对的
mock 里 Agent 符号: 0
引用 MaaAgent* 的源码文件: 无
```

**我原来的 120 是「`fn_Maa...` 字符串出现次数」（含声明+使用+重复），不是宏声明数。**
计数口径错了，结论（0 个 Agent）仍然成立。已记入名册。

### 五、两路审计的冲突：53 页匹配到底多少毫秒

| 来源 | 方法 | 结论 |
|---|---|---|
| Trae | 874 步回归 `cost_ms ≈ 1312 + 22.46 × 位次和` | 匹配成本 ≈ **705 ms**（位次和 31.37 时） |
| MAA 会话 | cv2 对真实 1280×720 截图**直接跑** 53 个模板 + 各自 ROI | **20.35 ms 全量**，0.384 ms/模板 |

**相差 35 倍。我采信 MAA 的直接测量**，理由：

1. 它是**直接测**（拿真图跑 cv2），Trae 是**相关性回归**
2. 回归斜率存在混淆变量：位次靠后往往对应「发生了页面跳转」，跳转本身会带来动画/稳定等待，
   这部分被误记到「位次」头上
3. 20.35 ms 与「53 页 × 0.384 ms」自洽，且与 `DirectHit 命中即停` 的结构相容

**结论：这 4.3s / 1.25s 的大头是截图与等页面，不是模板匹配。**
这也是 MAA 评判第四节选「把 `cost_ms` 拆成四段计时」的原因——**先能分解，才谈得上优化**。

### 六、MAA 评判文档的引用核验结果（16/16 有效）

`docs/外部评审-C++Agent框架选型.评判.md` 149 行。用 `verify_refs.py` 核验：

| 轮次 | 结果 | 说明 |
|---|---|---|
| 以 `F:\Project\maaproject` 为根 | ok=8 / bad=8 | 8 处是**裸文件名**（`maa_api.cpp:434` 等），仓库里有两个同名文件 |
| 以 `F:\Project\maaproject\maa-mcp` 为根 | ok=12 / bad=4 | 剩 `compile.py` / `MaaResource.h` 同名 |
| 逐个手工核对那 4 处 | **全部正确** | 见下 |

手工核对（全部命中）：

| 引用 | 真实内容 |
|---|---|
| `compile.py:2` | `L1 图 -> L2 pipeline：把可机械执行的边编译成 MAA 节点` |
| `compile.py:216` | `def build_tasks(proposals, reserved_names, safety=None, ...)` |
| `compile.py:30` | `TASK_PROMOTE_SUPPORT = 3` |
| `MaaResource.h:40` | `MaaResourceRegisterCustomAction(...)` |

**16 处引用全部有效，0 处编造。** 被判「未解析」不是它写错，而是存在 DEPRECATED 副本树：

```
F:\Project\maaproject\maa-mcp\src\maa_api.cpp                        ← 现行
F:\Project\maaproject\MaaFramework\tools\MaaMcpServer\src\maa_api.cpp ← DEPRECATED 副本
```

**这个副本（`MaaFramework/tools/MaaMcpServer/src/`）会让所有裸文件名引用变成二义。**
它已挂 `DEPRECATED.md`、exe 已删，但 `src/` 还在。建议：引用一律写 `maa-mcp/src/xxx.cpp:NN`，
不动历史目录。已写进 `SKILL.md` 核验纪律。

### 七、MAA 评判的核心结论（供后续决策）

| 文章主张 | MAA 的判定 | 依据 |
|---|---|---|
| Agent Server 的 Issue #1118 会拖慢 | **不适用** | 79 个 `MAA_API_FN` 里 Agent 名 0 个；`MaaAgentServerAPI.h` 全仓无引用 |
| MuMu `EmulatorExtras` | **部分支持** | `maa_api.cpp:434-445` 拼 `{"extras":{"mumu":{...}}}`；`mcp_tools.cpp:126-127` 映射 `emulator_extras`；默认走 `Default`（`:450`），未真机验证 |
| MAA 没有内置 JIT | **对 MAA 成立、对本仓库不成立** | 本仓库 9 个 JIT 组件 + `compile.py` 编译期固化 |
| 必须把固化放进 `CustomAction` | **不必要且有反效果** | pipeline 里 `"Custom"` 0 次；搬进回调 = 把编译期固化降级成每次重算，且离线不可测 |
| 换 Agent 框架能加速 | **不成立** | `tools/call` 往返 0.04 ms（同进程），占单步 0.001% |

**它选的「最该补的一件事」：把 `cost_ms` 拆成四段计时（截图 / 识别 / 点击 / 等待）。**

这个建议比「换框架」「优化 53 页」都实在——本轮两路审计对「53 页匹配多少毫秒」
给出相差 35 倍的结论（20.35 ms vs 705 ms），**恰好证明现在没人能分解这段耗时**。

### 八、Trae 补位交付（CodeBuddy 挂死后改派）

| 文件 | 大小 | 时间 |
|---|---:|---|
| `docs/mcp参数校验审计.md` | 13,723 B | 12:54 |
| `docs/任务晋升现状.md` | 14,176 B | 12:57 |
| `docs/reports/p54_progress_axes_audit.md` | 8,252 B | 12:45 |

**同样的任务书，CodeBuddy 900 秒 0 输出，Trae 20~25 分钟交付。**
这坐实了「大范围多文件审计给 Trae、小范围单文档给 CodeBuddy」的分工。

### 九、六路并行审计的实质结论（2026-11-20 13:05）

#### ① MAA · `mcp参数校验审计.md`（147 行 / 13,723 B，引用 **66/66** 有效）

- 审计对象 `mcp_tools.cpp:253-1223` 的 **34 个工具**
- **12 个设备操作工具**（`maa_click` / `maa_long_press` / `maa_scroll` / `maa_drag` / `maa_swipe` /
  `maa_input_text` / `maa_key` 等）的必填参数缺失时，**都能在发出任何设备事件之前返回 `isError`**
- 两处静默默认已清干净：`duration` 不再默认 500（`:882-886`）、`keycode` 不再按 0（`:935`）
- **唯一例外**：`maa_task` 的 `dry_run` 路径——缺必填参数时不是 `isError`
- 两个 `emulator` 工具没有必填参数，缺省即操作默认实例（设计如此，已标注）

#### ② MAA · `任务晋升现状.md`（137 行 / 14,299 B，引用 **14/14** 有效）

**这条结论很重要，推翻了「闸门从来没跑出成果」的默认印象：**

```
现有 6 个 episode（maa-alas/episodes/），全部 intent="演习"、steps=4、shots=8、全 ok
→ 能让 TASK_EXERCISE_PREPARE 过闸门（6 个成功样本 ≥ TASK_PROMOTE_SUPPORT=3，contradict=0）
```

也就是说：**「AI 操作 → 机械性固化」这条链在本仓库已经真的跑通过一次**，
不是纸面设计。另外 `plan.py:134-137` / `:371-375` 对计划引用的 TASK 用同一套闸门，
未过闸门的 task 即使在 proposal 里也不能被 plan 执行。

#### ③ 反编译 · `p54_progress_axes_audit.md`（92 行 / 8,252 B，引用 **8/8** 有效）

**它抓到一个实质性的指标虚高：**

```
六轴加权复算 = 98.0735 → 98.07   （算术本身没错）
但轴 6「枚举值覆盖」报 100% 是钳位产物：
  HANDOFF 自己写的原始计数是 22,546 / 24,607 = 91.62%
→ 用真实值修正后总分 = 97.24%（若用独立匹配口径 92.51% 则为 97.33%）
```

**结论：`HANDOFF.md` 的 98.07% 虚高 0.84 个百分点，真实约 97.24%。**
这不是算错，是某个轴的百分比被「钳到 100%」后没有回写原始计数。

这条比数字本身重要：**如果继续拿 98.07% 当基线，后续每次改动都会被这 0.84pp 的假底数误导。**

## 「固化」的两级拆解（2026-11-20 13:20）

用户给了固化的具体例子：

```
AI 探索态：打开 → 扫描 → 是这个页面 → 点击 → 扫描 → 成功 → 关闭 → 回到界面
固化后：  快速打开 → 点击 → 扫描（成功）→ 关闭 → 回到界面
```

我把这个例子逐句映射到 `src/progressive.cpp`，结论：**固化的两级，L1 已做，L2 没做。**

### 一、先纠正一个可能的误解

`proposals/TASK_EXERCISE_PREPARE.json`（已过闸门 support 10 / contradict 0）的 4 个 step
**每个都写了 `expect`**。所以「成功了吗」这一问**已经是一次扫描**，不是两次。

**真正冗余的是「点击前那次扫描」。**

### 二、每步在代码里的实际动作

| 顺序 | 动作 | 代码 | 成本 |
|---|---|---|---|
| 1 | `classify(before)` | **`:1202`（无条件）** | 1 截图 + 53 页匹配 |
| 2 | `probe_node(node)` 找点击框 | `:1221` | 1 截图 + 1 模板 |
| 3 | 点击 | `:1390` | 快 |
| 4 | `sleep(settle_ms)` 默认 350ms | `:1395` | 350ms |
| 5 | `wait_for_page(expect)` | `:1412` | 1 截图 + 匹配 |
| 6 | 无 expect 时兜底 `classify(after)` | `:1452` | 仅在 step 没写 expect 时才走 |

**step N 的 `after`（第 5 步）与 step N+1 的 `before`（第 1 步）是同一个事实，中间没有动作。**
所以第 1 步是重复劳动。

### 三、两级界定

| 级别 | 内容 | 状态 | 证据 |
|---|---|---|---|
| **L1 决策固化** | AI 探索 → episode → 归纳 → 编译成 pipeline 节点 | ✅ 已做 | `compile.py:2`；`TASK_EXERCISE_PREPARE` support=10 已过 `TASK_PROMOTE_SUPPORT=3` |
| **L2 操作合并** | 省掉每步点击前那次冗余的全页分类 | ❌ 没做 | `:1202` 无条件执行 |

**用户要的是 L2。L1 只解决了「不用再问 AI 下一步做什么」，没解决「每步还要重新确认在哪个页」。**

### 四、已交付的设计 + 已派发

`docs/固化两级-操作层合并设计.md`（7,095 B）给了三种省法与推荐顺序 **A → C → B**：

- **A（先做，最保守）**：复用上一步的 `after_shot`，用同一张图分类，不重新截图
- **C**：知道期望页时只 `probe_node(该页 PAGE_ 节点)`，不跑 53 页
- **B（最后，收益最大风险最高）**：直接把上一步 `PageHit` 传下来，完全不分类

**已派给 MAA 工程会话**，要求顺序执行：

1. **先加四段计时**（`t_capture` / `t_classify` / `t_probe` / `t_click`）
   —— 理由：本轮两路审计对「53 页匹配多少毫秒」给出 **20.35ms vs 705ms** 两个相差 35 倍的结论，
   没有分段计时，优化了多少都说不清
2. 实现方案 A，新增 `trust_prev_page`（默认 false），只在 `TASK_EXERCISE_PREPARE` 上先打开
3. 单测必须证明「capture 调用次数比改造前少 1 次」——**这是唯一的硬验收证据**

### 五、粗估收益（明确标注是估算）

用中位步耗 1250ms、settle 350ms、假设两次截图各 ~300ms：

```
每步可省 ≈ 300ms
4 步任务可省 ≈ 0.9s（第一步的 before 是入口校验，不能省）
→ 单任务降幅约 18%
```

**这个数在上线前必须用四段计时验证，不能当结论用。**

## 阻塞项（需人工决策）

以下问题调度侧无权自决，需委托方拍板后才能继续派活。

| # | 阻塞项 | 冲突内容 | 两种选择的代价 |
|---|---|---|---|
| 1 | `EnemyEntityPool` 硬编码 vs `MonsterConf.csv`，先以哪个为准 | `EnemyEntityPool.cs:476-494` 的 `PrefabDefaults.Fallback()` 是一整套"第二真值"，与 `MonsterConf.csv` 的 `MON_ZOMBIE_BASIC` 多处不一致：MaxHealth 100 vs 80、MoveSpeed 3.5 vs 2.5、AttackDamage 10 vs 12、AttackRange 2 vs 1.8、Acceleration 8 vs 6、ForgetTime 4 vs 5（`AttackCooldown` 1.5、`AngularSpeed` 120、`DetectionRange` 20、`SightAngle` 180 一致）。报告另列的 DropRate 1 vs 0.6、DeathDelay 0 vs 5 来自 `MonsterConfig.cs:62/63`，不在这个 Fallback 里。prefab 缺失或配置未加载时走这套值，**改表不生效** | **改代码去读表**：现有手感（敌人更肉、更快）会变，需重调平衡；**改表去适配代码**：可能偏离设计意图（表里的 80/2.5 更像原始设计）。建议先确认哪一套是设计意图再动手 |
| 2 | `EnemyVfxBridge` 四个方法空实现 + 33 条音频缺失，要不要先补占位音效 | ECS 敌人的受击/死亡目前完全无音画反馈；29 个音频剪辑里 23 个零引用，接上就有声音可用 | **补占位**：几分钟就能让敌人有反馈，但会掩盖真正的接线缺失，占位音可能留在正式版本里；**等完整接线**：效果正确但要先做完 `EnemyVfxBridge` 实现 + prefab 绑定，工期长且期间无反馈 |

## 派发规则
1. 一条消息只派给一个专员，写明：目标、文件边界、验收命令、回报格式。
2. 专员不收跨项目任务；跨项目一律回总控。
3. 两个专员不许同时改同一文件；FPS 工程主会话只做里程碑，不与专员并行改代码。
4. 验收不过不回退给用户，回总控重新拆分。

# MAA 二改版默认方向（2026-11-20 定，P0–P7）

> 本节是**默认执行方向**。除非委托方明确改口，否则按此推进；与历史 M0–M31、L1/L2/L3 无关，勿混用编号。
> 一句话：先止血（O(N)），再量准（三层口径），只优化能证明的那一层；固化复用 `compile.py`，不引外部 Agent 框架。

## 0. 语言：C++（强制，不得默认 Python）

**运行时一律 C++20。** 宿主、MCP server、热路径工具、固化派发、状态机、与 MaaFramework 的所有交互，全部用 C++ 实现。

- 构建基线已定：`maa-mcp/CMakeLists.txt:3` 为 `LANGUAGES CXX`，`:5` 为 `CMAKE_CXX_STANDARD 20`。
- 与 MaaFramework 的关系：只 include 头文件 + `LoadLibraryA("MaaFramework.dll")`，**不 fork 源码**（`maa_api.cpp` 现状）。
- 新增功能**默认 C++**。想用 Python 必须先证明它属于下面三类之一，否则直接打回。

**Python 只允许出现在这三处，且都不许进运行时进程：**

| 允许 | 范围 | 理由 |
|---|---|---|
| 离线工具 | `maa-alas/*.py` 的归纳 / 编译 / 覆盖率（`compile.py`、`induct.py`、`import_pages.py`、`coverage.py` 等） | 不参与在线执行，产物是 JSON |
| 测试与只读审计 | `maa-mcp/tests/*.py`、`tools/` 下的检查脚本 | 驱动 exe 或只读，不在链路里 |
| 隔离 worker（P4b） | 只有需要包 Python 生态库（RAG / ML）时才允许 | **必须**独立进程 + RPC，宿主零 Python 依赖 |

**明确的反例（不允许）：**

- 在 C++ 宿主里嵌 CPython / 用 pybind11 跑热路径；
- 把决策循环写成 Python 再桥接回 C++；
- 以「Python 好写」为由把新工具先写成 Python 再「以后再迁」。

一句话：**C++ 是唯一运行时语言，Python 是离线工具与被隔离 worker 的语言。**

## 1. 命名约定（强制）

| 旧叫法 | 新叫法 | 说明 |
|---|---|---|
| M0–M7（本方案） | **P0–P7** | 避免与 `docs/progressive-automation.md` 里已完成的 M0–M31 撞车 |
| L1 / L2 / L3（缓存分层） | **C1 / C2 / C3** | 本仓库 L1 = graph、L2 = pipeline，不可复用 |
| L1 图 / L2 pipeline | 保持原义 | 仅指 `docs/progressive-automation.md` §3 的三层架构 |

## 2. 三层度量口径（强制，禁止跨层套用门禁）

| 口径 | 定义 | 现状 |
|---|---|---|
| **E2E** 端到端 | 一个完整动作步：截图 → 决策 → 动作 → 验证 | 实测 avg **4288 ms**（6 episode / 24 步）；大头是两次 `PAGE_CLASSIFY`（每次截图 + 53 页模板匹配）+ 350 ms settle |
| **D** 派发层 | 一次工具调用的宿主开销（MCP stdio 往返 / JSON 编解码 / 进程边界），**不含**截图、识别、动作、settle | 未实测（P1 出数）；外部文章给的 40 ms 只是代理值 |
| **K** 决策层 | 冷路径一次决策耗时（LLM / 规划），**不含**识别与动作 | 未实测 |

关键推论（写死，避免再犯）：

- **P2 只动 D，天花板 = D 占 E2E 的比例（约 1%，待 P1 实测）。** 因此 **P2 不得用 E2E 降幅当门禁**；它的门禁在 D 上。之前草案里的「E2E ≥15%」与「D 只占 1%」自相矛盾，作废。
- **P3 只动 K 与步骤数，不动 D。** 门禁放在决策耗时 / 往返次数上，不放整步耗时。
- **E2E 的大头是识别侧（2 次 53 页匹配）。** 想真降 E2E，只能改识别：路由缓存、邻居优先、减少 classify 次数。这部分不属于本表任何阶段，单独立项，别塞进 P2/P3。

## 3. 里程碑表

| 阶段 | 名称 | 核心目标 | 预计 | 退出判据（必须可测） | 前置 |
|---|---|---|---|---|---|
| **P0** | 口径冻结 | 用 `maa-alas/usage/frequent-tasks.json` 出一版热/冷分类表；统一 P/C 命名；补真机 A/B 基准骨架（无设备可干跑） | 0.5–1 天 | 分类表落盘并标注数据来源；每阶段 DoD 写死；基准命令可直接执行 | 无 |
| **P1** | O(N) 止血 + 长跑基线 | 复现 AgentServer 的 `get_task_detail()` O(N) 退化；≥1 h soak 测回调 p50/p99 vs 节点数；定修复方案 | 2–3 天 | 曲线**平坦**（增长 <10%）；修复方案选定并落最小改动；同轮实测定出 D 的基线值 | P0 |
| **P2** | 热路径进程内下沉 + 混合路由 | 最高频工具从 MCP 下沉为 C++ 进程内；崩溃/超时隔离策略；两实现等价 | 2–3 天 | **D 层 p50 ≤ 基线 20%**（≥80% 削减）；**E2E 不退化**（\|Δ\| ≤ 3% 噪声带）；`port_parity` 100%；隔离策略可演示 | P1 |
| **P2.5** | 跨游戏契约 spike | 第二款游戏**单个任务**垂直切片，只写声明式配置、不改代码 | 2–3 天 | 切片零代码跑通；或产出契约缺陷清单并回改契约 | P2 |
| **P3** | 固化派发 + 失效回滚 | **复用** `maa-alas/compile.py`（L1→L2，`TASK_PROMOTE_SUPPORT=3`）；新增「状态→已编译节点」派发缓存；补降级 | 3–5 天 | 决策耗时与命中率留档；**正确率不降**；人为破坏一条固化路径 → K 步内自动回退并留证据 | P2 |
| **P4a** | 冷路径画像 | 统计冷路径占比与失败原因分布（无证据 / 识别失败 / 有证据未用上），纯只读 | 1–2 天 | 出数据，明确「知识缺失是否为主因」 | P2 |
| **P4b** | 隔离 worker 层（含 Python） | 重依赖（含 RAG）关进独立进程，宿主只走 RPC；此为 §0 允许的唯一非 C++ 运行时进程 | 2–3 天 | 宿主零 Python 依赖；RPC 稳定；**不重新引入 O(N)** | P1, P4a |
| **P4c** | RAG（门禁项） | 仅当 P4a 证明知识缺失为主因才做 | 3–5 天 | 冷路径成功率提升（对照 P4a 基线） | P4a, P4b |
| **P5** | 知识固化 | 知识结论沉淀为热路径规则 | 2–4 天 | RAG 次数与单位任务成本双降 **且** 正确率不降 **且** P3 降级测试复跑通过 | P4c |
| **P6** | 全量第二款游戏 | 复用契约与固化核心，接入第二款游戏 | 1–2 周 | 第二款游戏 top-3 任务**零代码**接入 | P2.5, P3 |
| **P7** | GAIA C++（默认不做） | 量化 kill criterion，达标才评估 | 按需 | 未达阈值即关闭 | P3, P4b |

**并行关系**：P1 → P2 串行；P2.5 与 P4a 可并行；P6 只被 P2.5 / P3 阻塞，不被 P4/P5 阻塞；P7 独立。

## 4. 门禁规则（由本轮教训固化）

1. **没数字不进下一阶段。**「拿到对比数据」「跑通」都是动作，不是验收。
2. **只在对应口径上设门禁。** D 的门禁不能写成 E2E 的百分比，反之亦然。
3. **退化即停。** E2E 或正确率退化超出噪声带（3%）就回滚该阶段，不靠后续阶段补救。
4. **默认不做优先。** P4c / P7 这类「按需」项，先写死进入阈值；没有数据支撑就不做。

## 5. 复用清单（禁止重复建设）

| 已有资产 | 位置 | 在本方案里的用途 |
|---|---|---|
| 固化编译器 | `maa-alas/compile.py`（L1→L2，晋升闸门 3） | P3 **直接复用**，只加派发缓存，不写第二套编译器 |
| 双实现等价性 | `maa-mcp/tests/port_parity_report.py` | P2 的 MCP ↔ 进程内 parity |
| 真实使用频次 | `maa-alas/usage/frequent-tasks.json`（JIT-6） | P0 的热/冷分类依据，不靠猜 |
| 缓存统计 | `maa_cache stats.jit`（JIT-4） | P3 命中率留档 |
| 回归脚本 | `maa-mcp/tests/*_check.py`、`*_test.cpp`、`scripts/build.ps1` | 每阶段回归 |
| 现有 bench | `maa-mcp/tests/jit_bench.py` 等 | **仅** device-free 解析基准；不能用来证明 E2E 加速（需另补真机 A/B） |

## 6. 禁止事项

- 不把 Python 作为运行时 / 热路径的实现语言（例外仅限 §0 的三类）。
- 不引入外部 Agent 框架（Agno / GAIA C++）作为起点；JIT 固化就落在扩展点内部的缓存层。
- 不在 P4a 出数据前上 RAG。
- 不新建第二套固化编译器、不重写 `compile.py` 的晋升/降级逻辑。
- 不用 L1/L2/L3 指代缓存层；不用 M0–M31 编号命名新里程碑。
- 不把「少查 RAG」当成功指标，必须与正确率成对验收。
