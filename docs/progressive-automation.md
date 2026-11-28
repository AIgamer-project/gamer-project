# 渐进式自动化：AI 探索 → 数据沉淀 → 机械执行

> 适用范围：`maa-mcp`（MCP Server）+ `tools/alas2maa`（ALAS 资源转换器）
> 状态：M0~M3 已完成（M3 于 2026-11-13 收口：规范标注集 113/113、`maa_page` 53 ms）；
> M4 于 2026-11-13 以 `TASK_EXERCISE_PREPARE` 收口（10/10）；邮件领取因船坞满标记为阻塞，不作为验收项；
> M5 于 2026-11-14 收口：任务层扩到 4 个可编译任务（4 = 3 个新增 commission / dorm / daily + M4 的 `TASK_EXERCISE_PREPARE`，新增各 3/3 真机通过）；
> M6 接入任务步骤恢复；M7 加证据时间窗，`TASK_ISLAND_PHONE` 重新入编，可编译任务 5 个；
> M8 加意图配置层（plan.json → 校验 → 顺序执行），不改既有机械化操作；
> M9 把 plan 升到 v2（expect_outcome / repeat / once_per_day + 台账），v1 计划照常编译执行；
> M29 加离线计划模拟（`--simulate`，source-only，不连设备），用图 + 已编译任务期望预测每步落点；
> M30 加 `maa_task` 步骤前守卫（config-gated；页面已知但被弹框盖住时自动关弹框），与 M27 共用 `recovery.dismiss_nodes`，见 §6.4.2；
> JIT-1 加任务扁平索引（`alas_nav_tasks_index.json`），缓存命中省掉重复解析 proposals，见 §7.1；
> JIT-1 实测无收益（-3.7%），不做默认路径；JIT-2 改做 `plan_route` 的 (start,target) 路由缓存，见 §7.2；
> JIT-3 缓存 `load_pipeline_nodes` 的节点名集合（48 文件 / 886 KB / 2231 节点），单次 dry-run 19 ms → 2.9 ms（-84%），见 §7.3；
> JIT-4 给三个 JIT 缓存加统一的 命中/未命中/淘汰 计数并汇到 `maa_cache stats.jit`（只加计数、不改缓存语义、不连设备），见 §7.4；
> JIT-5 把节点名集合连带 `PipelineStamp` 落盘做**跨进程**复用，专治新进程首次 dry_run 的冷启动全价，见 §7.5；
> JIT-6 把「平时最高频的用法」从 L0 trace 统计成自解释数据文件 `maa-alas/usage/frequent-tasks.json`（不是缓存，是调用前的速查），见 §7.6；
> JIT-7 把这份速查表在运行时加载进 `JsonCache` 常驻内存，暴露成只读工具 `maa_usage`（TTL 10 分钟 / `maa_cache clear` 卸载），agent 一次调用即可拿到「平时最常跑什么、怎么调」，见 §7.7；
> JIT-8 实测全局 JSON 常驻的内存曲线：磁盘 1037 KB → RSS +2.2 MB（2.2x），1500 轮后仍有界、clear 可回落 1.0–1.5 MB，见 §7.8；
> JIT-9 给这些常驻表加「内存权威副本 + 退出时校验/修复」：退出时四类判定，只修复 missing/corrupt，drifted（合法改写）绝不覆盖，见 §7.9；
> M31 把「哪些不能动」从硬编码收敛到可配置的 `maa-alas/config/safety.json`（唯一真相，带 why 注释，fail-closed），四个模块同源读取，见 §7.10；
> PORT-A/B/C 把常用路径搬到 C++：`maa_safety`（安全清单 + lint）、`maa_report`（coverage/usage 只读 + `--compare`）、`maa_status`（状态面板 + local 同步），并清掉 `plan_schema.hpp` 里残留的硬编码，见 §8.1；
> P1 补齐「手动操作」输入原语：绑定 `MaaControllerSetOption/TouchDown/TouchMove/TouchUp/Scroll`，新增 `maa_long_press`/`maa_scroll`/`maa_drag`，去掉静默默认（缺参一律 isError），并把截图缩放目标显式钉成 short_side=720 + 断言宽高比，见 §8.2
> 更新：2026-11-20

## 0. 一句话

新游戏不写脚本：先让 AI 在受限原语里跑，每次执行留下结构化证据；证据累积到阈值后由编译器固化成 pipeline 节点，AI 退出该路径；游戏改版则自动降级回 AI。

这是 JIT：AI 是解释器，pipeline 是编译产物，`evidence` 是 profile 数据。

## 1. 设计原则

| # | 原则 | 违反后果 |
| --- | --- | --- |
| P1 | **AI 只产出证据，编译器产出规则** | AI 的误判被固化成机械规则，错误被自动化且无人发现 |
| P2 | **AI 的动作必须落在有限原语里**（`click(node)` 而非 `click(x,y)`） | 每次坐标都不同，trace 无法归纳出"边" |
| P3 | **晋升要慢，降级要快**（成功 5 次编译，失败 2 次撤回） | 晋升太快固化噪声，降级太慢长期空转 |
| P4 | **歧义不消除，只隔离** | 静态链路在游戏换活动后静默走错页 |

## 2. 现状基线

已有资产，不重复建设：

| 资产 | 位置 | 规模 |
| --- | --- | --- |
| ALAS 元素库（已转换） | `tools/alas2maa/out/pipeline/*.json` | 2018 节点 / 45 文件（历史基线记作 8.4 MB；实测非 nav JSON 约 0.72 MiB） |
| ALAS 模板图（已裁剪） | `tools/alas2maa/out/image/alas/` | 1819 张 |
| 转换器 | `tools/alas2maa/convert.py` | 支持 `--server cn/en/jp/tw` |
| 加载校验器 | `tools/alas2maa/validate_maa.cpp` | 实测 2018 节点 `loaded=1` |
| MCP Server | `maa-mcp/` | 25 工具，含截图/识别/点击/跑 pipeline/任务执行 |
| 页面图源码 | `alas/module/ui/page.py` | 历史基线约 52 页 / 95 边；当前已转换 54 页 / 123 边 |

上表是 2026-11-12 的**基线快照**，规模与工具数已变化；当前状态见 §9 M3 / M4。
当时的差距只有两处：页面图（Page/link）还没变成数据；MCP 没有"按节点名操作"和"记录 trace"的能力。

## 3. 三层架构

```text
L0 episode   AI 执行轨迹（只追加，唯一真相）
             episodes/ep_*/shots/*.jpg + trace.jsonl
                  │ induct.py（确定性统计）
                  ▼
L1 graph     页面 / 边 / 歧义 / 证据（可随时重建）
             graph/pages.json + graph/edges.json
                  │ compile.py（确定性编译）
                  ▼
L2 pipeline  机械节点（纯派生物，删了能重生成）
             out/pipeline/alas_nav_*.json
```

三条写入边界，代码层面强制：

- `L0` 只由 MCP 运行时追加，`induct.py` 只读；
- `L1` 只由 `import_pages.py` / `induct.py` 生成，人或 AI 只能改 `note` / `priority`；
- `L2` 只由 `compile.py` 生成，手改下次编译即被覆盖。

唯一例外是 `graph/negatives.jsonl`：运行时只追加"落点错误"这一条**证据**（不写 `status`），
`import_pages.py` 读它并折算成 `evidence.contradict`，同一 `(from, button)` 累计 2 次才标
`suspect` 退出可执行集。证据可以随时删掉重来，规则仍然只由编译器产出。
`graph/failed_clicks/*.png` 同理，只是识别/落点失败时的现场截图，不参与任何规则生成。

## 4. 数据模型

### 4.1 L0：episode

```text
episodes/
└── ep_20261113_113904/
    ├── meta.json
    ├── trace.jsonl
    └── shots/000.png, 001.png, ...
```

`meta.json`（实现现状；episode 目录名只拼时间戳与可选 device，不含服）：

```json
{
  "id": "ep_20261113_113904",
  "started_at": "2026-11-13T11:39:04.538",
  "server": "cn",
  "account": "default",
  "resolution_w": 1280,
  "resolution_h": 720,
  "intent": "goto page_island",
  "tool": "maa-mcp",
  "ended_at": "2026-11-13T11:39:22.517",
  "steps": 2,
  "shots": 3
}
```

截图一律是 `.png`，没有 `_hit` 文件；失败截图另写 `graph/failed_clicks/`。
`resource` / `mcp_version` / `resolution` 数组都是设计稿字段，当前 recorder 不写。

`trace.jsonl` 一行一步（下例为 2026-11-12 真机产出的实际字段）：

```json
{
  "step": 1,
  "t": "2026-11-12T17:01:13.030",
  "intent": "主界面点出击",
  "action": { "op": "click", "node": "ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE", "box": [1132, 529, 55, 28] },
  "shot_before": "shots/000.png",
  "before": { "page": "page_main_white", "node": "PAGE_page_main_white", "score": 0.943297 },
  "after":  { "page": "page_campaign_menu", "node": "PAGE_page_campaign_menu", "score": 0.996139 },
  "ok": true,
  "cost_ms": 4597,
  "shot": "shots/001.png",
  "box_vs_target": [-33, 35]
}
```

字段约定：

- `action.box` 是**识别框**（模板命中位置），用于比较同一节点历次匹配的漂移；
- `action.click_box` 是**本次实际点击的框**：模板命中框与节点 `target` 重合时用命中框中心
  （吃掉布局小偏移），两者相距很远时（模板只是状态图标）用 `target`；两者都空则报错不点。
  旧记录没有该字段时视同 `box`；
- `shot_before` / `shot` 是点击前 / 到达后两张全图，文件名即采集序号；
- `box_vs_target` 可选，是「识别框中心 − 标称 target 中心」的结构偏移，
  `DirectHit` 步没有识别框故省略；它不是运行时漂移；
- `before` / `after` 只记分类器判定结果，AI 补判的步在 M1 用 `need_ai` 的原始截图回溯，不写进这里。

| 字段 | 必需 | 说明 |
| --- | --- | --- |
| `action.op` | 是 | 当前只写 `click`（`maa_task` 步骤为 `op:"task"`）；`swipe` / `wait` / `input` / `key` / `observe` / `goto` 是预留值 |
| `action.node` | `click` 时必需 | ALAS 节点名，必须是已加载节点 |
| `action.box` | 否 | 识别框（漂移依据） |
| `action.click_box` | 否 | 实际点击框；缺省等于 `box` |
| `before.page` / `after.page` | 是 | 允许 `null`（未识别）；task 步骤大量为 `null`，以节点校验为准 |
| `before.node` / `after.node` | 否 | 命中的 `PAGE_*` 分类节点名 |
| `ok` | 是 | 由落点/节点校验判定，不用模型自评 |
| `box_vs_target` | 否 | 「识别框中心 − 标称 target 中心」的结构偏移 |

`before.source` / `after.source`（`mech` / `ai` / `none`）与顶层 `mech` 字段是设计稿，
recorder **当前都不写**，因此 trace 无法按来源区分机械/AI 步；不要按文档里的 `source`
去下游读取。

### 4.2 L1：pages.json

```json
{
  "schema": 1,
  "server": "cn",
  "pages": {
    "page_main_white": {
      "check": ["PAGE_page_main_white"],
      "check_element": "ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE",
      "family": "main", "priority": 0, "source": "page.py:23",
      "evidence": { "support": 0, "contradict": 0, "first_seen": null, "last_ok": null }
    },
    "page_exercise_prepare": {
      "check": ["PAGE_page_exercise_prepare"],
      "check_element": "PAGE_page_exercise_prepare",
      "family": "exercise", "priority": 6, "source": "trace",
      "evidence": { "support": 15, "contradict": 0, "first_seen": null, "last_ok": null }
    },
    "page_unknown": { "check": [], "family": "unknown", "priority": 9999 }
  }
}
```

| 字段 | 说明 |
| --- | --- |
| `check` | 分类链里的 `PAGE_<page>` 节点名（不是 ALAS 元素名） |
| `check_element` | 该页 check 模板的来源：静态页是 bundle 里的 `ALAS_*` 节点；trace 补出的页是 `PAGE_*` 分类器节点名，由 `local/nodes.json` 提供模板/roi/threshold |
| `family` | 合并"入口相同、目的不同"的页（`main` / `campaign` / `event` / `island`） |
| `priority` | 全局探测顺序。真机验证过的 7 页固定在前，其余按 `page.py` 声明顺序（ALAS 的 `Page.iter_pages()` 就是这个顺序），`page_main_white`(0) 排在 `page_main`(1) 之前 |
| `alias_of` | 同屏共用标题的页（`page_munitions` / `page_supply_pack` → `page_shop`，`page_main` → `page_main_white`）。三个别名页各有独立 `PAGE_*` 模板且都在链里、排在代表页之后；导航落点与目标在同一别名组即算到达 |
| `evidence` | `import_pages.py` 把静态页 `support` 置 0，仅 trace 补出的页带命中数；`contradict` 只在存在 `negatives.jsonl` 时按条累加（当前无该文件故为 0），不是恒 0 |

`page_unknown.check` 为空：不能被识别，只能作为边的目标（对齐 ALAS 的 `Page(None)`）。

`page_main` 与 `page_main_white` 是新旧两套主界面，`check` 与 `links` 都不同，必须并存。

### 4.3 L1：edges.json

```json
{
  "schema": 1,
  "server": "cn",
  "edges": [
    {
      "from": "page_main",
      "button": "ALAS_UI_MAIN_GOTO_SHOP",
      "to": ["page_shop"],
      "ambiguous": false,
      "evidence": { "support": 31, "contradict": 0, "last_ok": "2026-11-12" },
      "status": "mechanized",
      "mech": { "node": "NAV_STEP_page_main_to_shop", "runs": 31, "fails": 0,
                "since": "2026-11-12", "drift": { "dx": 2.4, "dy": -1.1, "n": 31 } },
      "source": "alas/module/ui/page.py:90"
    },
    {
      "from": "page_campaign_menu",
      "button": "ALAS_UI_CAMPAIGN_MENU_GOTO_EVENT",
      "to": ["page_event", "page_sp", "page_raid", "page_coalition", "page_rpg_stage", "page_hospital"],
      "ambiguous": true,
      "evidence": { "support": 14, "contradict": 0,
                    "dist": { "page_raid": 9, "page_sp": 5 }, "last_ok": "2026-11-12" },
      "status": "mechanized",
      "mech": { "node": "NAV_CLICK_CAMPAIGN_GOTO_EVENT", "runs": 14, "fails": 0, "since": "2026-11-12" },
      "source": "alas/module/ui/page.py:126,133,169,236,392,406"
    }
  ]
}
```

- `to` 永远是数组，`ambiguous:false` 时长度 1；
- `ambiguous:true` 的 `dist` 记录实际落点分布，是判断"按钮现在通到哪"的唯一依据；
- `evidence.episodes` 由 `induct.py` 从 L0 反查填出，`source`（ALAS 源码行号）留空——归纳产出的边没有源码出处，只有证据出处；
- **`page.py` 的 `links` 是 `{destination: button}`，同一目标只留一条边**；转 edges 时必须按 `(from, button)` 聚合，否则丢掉多义性。
- `mech.node` 由 `compile.py` 回填，`induct.py` 不生成（L1 不该知道 L2 的节点名）。

### 4.4 状态机

```text
首次观测 → observed ─(support≥3, contradict=0)→ confirmed
                   ─(support≥5, contradict=0)→ mechanized → 编译出节点
mechanized ─(连续失败≥2)→ degraded ─→ 回 confirmed，AI 重新介入
```

阈值写死在 `compile.py` 顶部，**不做成配置项**：

```python
PROMOTE_CONFIRMED   = 3
PROMOTE_MECHANIZED  = 5
DEMOTE_AFTER_FAILS  = 2
DRIFT_WARN          = 3.0   # px
DRIFT_INVALIDATE    = 15.0  # px
```

理由是架构常数而非调参项：一旦可配，每次现场出问题就会有人去放宽它，最终退化成"失败一次就降标准"。

## 5. 关键技术决策

### 5.1 页面分类器用 `next` 候选链，不要逐个 recognize

`maa_recognize` 一次只测一个模板，52 页逐个探测约 2~3 秒，无法每步都跑。

正确做法：生成 `PAGE_CLASSIFY` 任务，用 Maa 的 `next` 优先级候选一次跑完：

```json
"PAGE_CLASSIFY": { "recognition": "DirectHit",
  "next": ["PAGE_page_main_white", "PAGE_page_main", "PAGE_page_shop", "...", "PAGE_UNKNOWN"] },
"PAGE_page_shop": { "recognition": "TemplateMatch",
  "template": ["alas/ui/SHOP_CHECK.png"], "roi": [0, 0, 1372, 720], "threshold": 0.85,
  "action": "DoNothing", "next": [] }
```

Maa 按 `next` 顺序逐个识别，**第一个命中的生效，其余不再尝试**——等价 `if/elif` 链，单次 `post_task` 约 100~200 ms。

两条硬约束：

1. `next` 末尾必须放 `PAGE_UNKNOWN`（`DirectHit`），否则全未命中时任务直接失败、拿不到任何信息；
2. **顺序即优先级**，`page_main_white` 必须排在 `page_main` 之前（白色 UI 的按钮是新 UI 独有，旧 UI 不会误命中）。

分类器现在包含全部 53 页（纯数据拼装，不需要采样）；耗时与页数无关，见 M3 的性能记录。

**2026-11-13 修正：探测顺序回到声明顺序。** 旧实现把 `PAGE_CLASSIFY.next` 当
`priority` 来源，而分类器本身又是从 `pages.json` 生成的，形成环：第一次的字母序被永久
固化。结果 `page_munitions`（商店左侧菜单图标）排在 `page_shop`（商店标题）前面，从主界面
进商店会被判成补给商店。现在 `import_pages.py` 固定 7 页真机链路在最前，其余按 `page.py`
声明顺序——ALAS 自己就是按 `Page.iter_pages()` 的声明顺序判页的。

**分类和点击都必须补回 ALAS 的 `offset`。** ALAS 的 `appear` / `ui_click` 默认
`offset=(30,30)`，转换器把它丢了，导致 roi 只差 3~5 px 就整块匹配不到（实测
`RESHMENU_GOTO_META` 的卡片差 3 px）。现在：

- `build_classify.py` 生成 `PAGE_*` 时把 roi 向外扩 30 px；
- `maa_click_node` 按节点自身的 roi 外扩 30 px 再识别（可用 `roi_margin` 覆盖）。

外扩只放宽"在哪找"，不放宽阈值；模板过期（文字从“前往”改成“完成”、从“每日任务”改成
“每日挑战”）仍然匹配不到，按失败交回 AI，这是预期行为，不是 roi 问题。

### 5.2 歧义边必须闭环，不能开环展开

`page_campaign_menu` 有 6 条边共用 `CAMPAIGN_MENU_GOTO_EVENT`（`page.py:126,133,169,236,392,406`）。点下去进哪页取决于当期活动，ALAS 自己也不知道。

```json
"NAV_CLICK_CAMPAIGN_GOTO_EVENT": { "recognition": "TemplateMatch",
  "template": ["alas/ui/CAMPAIGN_MENU_GOTO_EVENT.png"], "threshold": 0.85,
  "action": "Click", "next": ["ROUTE_AFTER_CAMPAIGN_GOTO"] },
"ROUTE_AFTER_CAMPAIGN_GOTO": { "recognition": "DirectHit",
  "next": ["PAGE_page_raid", "PAGE_page_sp", "PAGE_page_event", "PAGE_page_hospital", "PAGE_UNKNOWN"] }
```

点击机械固化（按钮位置稳定），落点运行时重判（游戏决定）。`ambiguous:true` 的边**禁止**生成 `NAV_STEP_*_to_<单页>` 形态，`compile.py` 里加断言。

### 5.3 漂移自愈

对标 ALAS 的 `_button_offset`（命中后按实际匹配框平移点击区）。机械节点执行完，把"实际命中框中心 − 标称 target 中心"记入 `drift` 滚动平均：

| `|drift|` | 动作 |
| --- | --- |
| < 3 px | 忽略 |
| 3 ~ 15 px | 下次 `pipeline_override` 时按 drift 预偏 `target` |
| ≥ 15 px | 该边降 `observed`，全量重验证，drift 清零 |

第二档纯优化不需人工；第三档是布局变更信号，必须走降级流程。

### 5.4 截图存储

720p PNG 约 1 MB，50 步就是 50 MB，不可接受。

- 全图存 JPEG q75（约 120 KB）；
- `after` 与预期不符时额外存 `*_hit.jpg`（命中框裁剪），这是重训模板的素材，优先级高于全图；
- `ok:true` 且 `source:mech` 的步，在 `--prune-mech-shots` 下只保留最近 20 张；
- episode 总量超 `max_episode_bytes`（默认 300 MB）按最旧先删。

### 5.5 循环与超时

Maa 的 `next` 是 DFS，回环节点必须显式 `max_hit`：

| 场景 | 上限 |
| --- | --- |
| 导航单步 `NAV_*` | `max_hit: 12` |
| 任务主体 `TASK_*` | `max_hit: 50` + MCP 侧 `timeout_ms` |

`max_hit` 用尽时 Maa **不报错**，只是该节点不再进入、任务自然结束。所以 MCP 侧必须检查 `after.page` 是否符合预期，**不能只看任务是否成功返回**。

## 6. MCP 工具面扩展

### 6.1 M0：核心工具，够录一个 episode

| 工具 | 参数 | 返回 | 作用 |
| --- | --- | --- | --- |
| `maa_page` | 无（`(void)args`，传参会被忽略） | `page` / `node` / `score` / `box` / `source` / `need_ai` / `probes`（有 episode 时加 `episode`） | 页面分类。内部跑 `PAGE_CLASSIFY`，未命中时 `page:null` + `need_ai:true` 交 AI 判断 |
| `maa_click_node` | `node`、`expect_page`、`intent`、`timeout_ms`（默认 15000）、`settle_ms`、`roi_margin`（默认 30） | `hit` / `score` / `box` / `click_box` / `box_vs_target` / `page_after` / `ok` / `step` | 按节点名点击，自动记录落点与 step |
| `maa_goto` | `target`、`intent`、`max_steps`、`timeout_ms`（默认 15000）、`graph` | `ok` / `page` / `steps` / `trail` / `failed_edge` / `degraded` | 读 L1 图机械导航，`declared` 与 `mechanized` 边都可走，失败即降级交回 AI |
| `maa_task` | `id`、`intent`、`dir`、`timeout_ms`（默认 12000） | `ok` / `page` / `steps` / `outcome` / `failed_step` / `degraded` / `hint` | 按 `tasks/proposals/<id>.json` 执行线性节点链，失败可 `maa_goto` 续跑 |
| `maa_trace` | `action`（`begin` / `end` / `note`）、`intent`、`server`、`account`、`device`、`dir`、`text` | `episode` / `path` / `steps` | 会话录制开关 |

共 25 个注册工具；`maa_graph` / `maa_compile` / `maa_shadow` 是设计稿，**未实现**，
编译仍靠命令行 `python maa-alas/compile.py`。

`maa_click_node` 的行为固定为五步：

```text
1. 用节点自身的 roi（外扩 30 px）与 threshold 识别模板
2. 未命中 → 返回 hit:false，不点（不猜坐标）
3. 命中 → 计算点击框：命中框与 target 重合时用命中框中心，否则用 target；
   识别框为空（DirectHit）时用节点定义的 action.param.target
4. 轮询 expect_page（用 PAGE_CLASSIFY 判定）直到命中或超时
5. 追加一行 trace.jsonl（action.box=识别框，action.click_box=实际点击框）
```

点击框不是无条件取识别框：`REWARD_GOTO_MAIN` 的模板会命中食堂图标，而按钮在别处，
只有 `target` 是对的；反过来 `REWARD_GOTO_TACTICAL` 的“前往”会随布局平移十几像素，
命中框中心更准。判据是命中框中心是否落在 `target` 外扩 30 px 的范围内。

**`maa_click_node` 不接受坐标参数。** 坐标入口仍只有旧的 `maa_click`；它只调
`session.click`，**完全不写 trace**。`induct.py` 里按 `op:"click"` 无 `node` 排除自由点击的
逻辑是预留口径，当前不会因此产生样本。

### 6.2 M1：有样本之后

| 工具 | 作用 |
| --- | --- |
| `maa_goto` | 按 L1 图导航到目标页：循环 `maa_page` → 查边 → `maa_click_node`，超限后把控制权交回 AI |
| `maa_graph` | **未实现**（设计稿：读 L1；`patch` 只允许改 `note` 与 `priority`） |
| `maa_task` | 按 proposal 执行线性节点链，见 §7 / §9 M4 |

`maa_goto` 的循环放在 MCP 里而不是 pipeline 里：需要支持 `ui_additional` 那 20 多个弹窗分支（`module/ui/ui.py:470`），用 pipeline 表达会组合爆炸。

### 6.3 M2：编译与影子对照

| 工具 | 作用 |
| --- | --- |
| `maa_compile` | **未实现**（设计稿：跑 `compile.py`，返回本次晋升/降级的边清单） |
| `maa_shadow` | **未实现**（设计稿：AI 与机械并行判定，只记录不执行） |

编译仍由命令行 `python maa-alas/compile.py` 完成（见 §7）。

### 6.4 maa_goto 的 PAGE_UNKNOWN / doze 有界恢复（2026-11-14）

游戏静置会进入装饰性时钟 / doze 界面，此时 `PAGE_CLASSIFY` 只命中 `PAGE_UNKNOWN`，
`maa_page` 返回 `page:null`，`maa_goto` 因没有起点页无法规划路径而卡住。为此在
`goto_page`（`maa-mcp/src/progressive.cpp`）加了**有界、纯原语**的恢复，不改 L1/L2 数据：

- **触发两处**：① 起始 `classify` 为空页；② 某个 hop 落点 `page=null`。
- **有界**：每次 `maa_goto` 调用共享一个预算，`max_attempts = 3`，两个触发点合计最多 3 次，
  不会循环。策略常量写死在 `maa-mcp/include/maa_mcp/recovery.hpp`，不是配置项。
- **每次尝试**：一次恢复调用里第 1 次只点固定中性点，第 2、3 次先发 Android 返回键
  （keycode 4）再点；中性点是 `(640, 360)`（1280×720 截图坐标，doze 界面上是立绘不是控件），
  点完等 `~500 ms` 再重新 `classify`。
- **绝不**：按名字点任何节点 / 按钮、点 `领取`/claim/购买、主动打开邮件、运行任务领取
  （`TASK_MAIL_CLAIM_ALL`）。恢复点击是中性唤醒，不写 trace、不归纳成边，因此
  「新游戏没有硬编码名字」时该恢复依然成立（不依赖任何命名约定）。
- **成功**：起始触发用恢复到的页作为 `start` 重新 `plan_route`。hop 触发（Trigger B）**不再**
  把该段判成功：恢复只证明“重新认出了页面”，不证明这条按钮点对了（`click_node` 可能在点击前
  就识别失败）。因此返回 `ok:false`、`page:<恢复页>`、`recovered:true`、`replan_required:true`，
  由调用方从恢复页重新规划；恢复过的 hop 不写 `negatives.jsonl`。
- **固定点防护（deny-list）**：点击固定中性点前，先对图里名字含 `claim`/`confirm`/`purchase`/
  `buy`/`receive` 的节点做一次识别；若任一命中且其命中框覆盖 `(640,360)`，则**跳过点击**并返回
  `ok:false`、`blocked_by:<节点名>`、`reason:"recovery neutral tap blocked by dangerous node: ..."`，
  绝不在未知界面压到领取/确认/购买控件上。当前图里没有这类节点，所以守卫是空转（未来加节点即生效）。
- **失败（3 次仍未知）**：返回 `ok:false`、`page:""`、`degraded:true`、
  `reason:"page unknown after 3 recovery attempts"`、`recovery_attempts:3`、`steps:0`，
  并带 `shot`（绝对路径，`graph/failed_clicks/` 现场截图，经 `save_failure_shot`），
  直接返回、不循环。

不改 `pages.json` / `edges.json`，不改 M3 导航判定（单义边 `expect`、歧义边 `to` 集合、
别名页、连续失败降级口径保持原样），不碰邮件 / 任务提议。

**可重复测试**：
- `maa-mcp/tests/recovery_decision_test.cpp`：纯决策单测（`recovery_step` 的
  Recovered / Retry / GiveUp，及整段 replay 证明「恰好 3 次、停在首张已识别页、不越界」），
  由 `build.ps1` 编成 `build/recovery_decision_test.exe`，不依赖设备。
- `python maa-mcp/tests/goto_check.py dbg_recovery`：用 `build.ps1` 产出的 mock
  `MaaFramework.dll`（`--framework-dir`）驱动「永远判不出页」的控制器，端到端验证失败路径
  返回 degraded + 截图 + 不循环。官方 release 运行时**不含** `MaaDbgControlUnit.dll`，
  真实 dbg 图像回放控制器在本机无法创建，故用 mock 代替。

**真机复现（2026-11-14，MuMu 实例 0）**：设备当时正停在 doze 界面（`page:null`，
`03:01 AM` 时钟 + 秘书立绘，画面无领取 / 邮件 / 购买控件）。直接 `maa_goto page_main_white`
触发恢复，3 次尝试后恢复到 `page_main_white`（score 0.943358），返回
`ok:true, degraded:false, recovery_attempts:3`；收尾截图确认是正常主界面、无弹窗。
普通 `goto`（含 `main→fleet→main` 单义边往返）不受影响。

**边界与残留风险**：固定中性点假设 `(640,360)` 不是领取 / 购买控件（doze 界面实测成立，
其它未知态未逐一验证）；本次真机 doze 用满 3 次尝试才恢复（受 500 ms settle 与唤醒动画影响），
唤醒更慢会走到 degraded；BACK 键理论上可能唤出退出确认框（本次未观察到）。mid-nav 恢复
成功后仍沿用**预先算好的** route，不重新规划，下一段按钮可能不适用于恢复落点（按普通失败
交回 AI，不循环）。

**2026-11-14 风险审计补充（pipixia）与加固结果**：

- ~~固定点点击前没有 deny-list~~ → **已加固**：`recovery_tap_blocked()` 在点击前探测名称含
  claim/confirm/purchase/buy/receive 的节点，命中框覆盖 `(640,360)` 时跳过点击并返回 `blocked_by`。
  当前图无此类节点，行为与加固前一致；未来加节点自动生效。
- ~~Trigger B 恢复后无条件置 `clicked/clicked_ok=true`~~ → **已修**：恢复成功后返回
  `ok:false / recovered:true / replan_required:true`，由调用方从恢复页重新规划，不再声称该段成功。
- 仍缺测试：Trigger B 的成功分支、BACK 唤出退出确认框、慢唤醒超时（`dbg_recovery` 仍只覆盖
  Trigger A 的 3 次耗尽失败路径；`recovery_decision_test` 覆盖纯决策边界与 deny-list 的
  `tap_hits_box` 几何：框内/左上角命中、右侧/底部半开边界不命中、零尺寸框不命中、全屏框命中）。

#### 6.4.1 模态框关闭（可选，M27，2026-11-16）

**动机**：`page_os` 返回会弹「需要暂时离开大型作战么？取消/确定」，`go_home` 与
`recover_unknown_page` 都不认识这类「已知安全」的模态框，只能靠 proposal 的 `exit`
步骤绕过（见 §M16「OS 模态框修复」）。希望恢复逻辑本身能按需关掉这类弹框，但**绝不能
让恢复去点购买 / 领取 / 确定**。

**机制**：`RecoveryPolicy` 增加 `dismiss_nodes`（`std::vector<std::string>`，**默认空**），
由 `config/mcp.local.json` 的 `recovery.dismiss_nodes`（字符串数组）读取，经
`main.cpp → register_maa_tools → Progressive::set_dismiss_nodes` 注入。**默认不启用**：
`mcp.local.json` 不带该字段即为空列表，恢复与 §6.4 原有描述完全一致。策略常量仍写死在
`recovery.hpp`，只有这个允许列表是可配的。

`recover_unknown_page` 在「页面未知」的每次尝试里：

1. 若 `dismiss_nodes` 非空，**按顺序** probe 列表里的名字，收集当前可见节点集合；
2. 纯决策 `recovery_decision(dismiss_nodes, visible, attempts_used, max_attempts)`
   给出 `dismiss / retry / giveup`（`maa-mcp/include/maa_mcp/recovery.hpp`，无设备依赖）：
   - 命中 → `Dismiss`，**只点列表里的那个名字**（优先节点 `target`，否则命中框中心），
     然后 `classify`；该次不再按 BACK / 中性点；
   - 未命中 / 预算耗尽 → 走 §6.4 原有的 BACK + 中性点 + `classify` 流程；
3. `classify` 后仍由 `recovery_step` 判定 Recovered / Retry / GiveUp，预算跨触发点共享，
   最多 3 次。决策与回放都是纯逻辑单测（`recovery_decision_test.cpp` 扩展：假 probe =
   可见集合、假时钟 = 尝试计数，覆盖 dismiss / retry / giveup、允许列表顺序、默认关闭、
   有界性），不连设备。

**配置示例**（`config/mcp.local.json`，留空即关闭）：

```json
{
  "recovery": {
    "dismiss_nodes": []
  }
}
```

按需启用时，由操作者按实际资源包**显式**填入已知安全的「取消 / 关闭」节点名（此处为占位，
不是可用值）：

```json
"recovery": { "dismiss_nodes": ["<已知安全的取消/关闭按钮节点名>"] }
```

**安全边界**：`dismiss_nodes` **只接受配置显式给出的名字**；代码里**不内置**
`ALAS_HANDLER_POPUP_CONFIRM`（或任何节点名）作为默认，`recovery_decision` 只会返回
允许列表里的名字，列表外的可见节点（含 `confirm` / `purchase` / `claim` 之类）一律忽略。
**配置错误可能点到确认框，默认关闭**：若误把「确定」按钮写进列表，恢复会真的去点确定；
因此只应填已知安全的关闭节点，空列表时该功能完全不生效。恢复层仍保留
`recovery_tap_blocked` 的 deny-list（针对中性点 `(640,360)`），二者互不替代。

**与 OS `exit` 步骤的关系**：proposal 里的 `exit` 步骤（`ALAS_UI_BACK_ARROW` →
`ALAS_HANDLER_POPUP_CONFIRM` → 回 `page_campaign_menu`，见 §M16）是处理该模态框的
**首选 / 权威**路径——它走正常任务流程、带 `expect` 期望页校验。
`recovery.dismiss_nodes` 只是恢复层的**可选兜底**，仅在恢复落到 PAGE_UNKNOWN 且该可见
节点出现时触发。**二者可共存，`exit` 步骤优先**：exit 步骤显式声明了完整链路与落点，
`dismiss_nodes` 不替代、不重排 exit 步骤，也不改 `pages.json` / `edges.json` /
proposals。M27 不改 `pages` / `edges` / `proposals`，不连设备，不改默认行为
（`dismiss_nodes` 为空时与现在完全一致）。

**验证方式**：执行 `scripts/build.ps1`（应 exit 0），它编译 `maa_mcp_server.exe` 并运行
`recovery_decision_test` / `json_cache_test` / `plan_schema_test` / `watch_policy_test`
共 4 个设备无关单测（应 PASS）。

#### 6.4.2 任务步骤前守卫（可选，M30，2026-11-16，不连设备）

**真机证据（2026-11-16）**：主界面反复弹出系统提示框
「大舰队作战中有新的事件可以派遣，请前往确认。」（灰色「我知道了」+ 蓝色「立即前往」
+ 右上 X）。它**不完全遮住**主界面：`PAGE_page_main_white` 仍命中（score ≥ 0.94），
因此 `maa_goto` 不进入 `PAGE_UNKNOWN` 恢复分支，§6.4.1 的 `recovery.dismiss_nodes`
也**从不触发**；结果 `maa_task` 的 step 点击被弹框吃掉，表现为
「`goto page_island` 成功但 `node not found` / 点击无效」。已用 `local/` 覆盖层做出
可识别节点 `ALAS_HANDLER_MISSION_POPUP_ACK`（模板 `local/info_popup_ack.png`、
roi `[404,434,232,66]`、阈值 `0.85`、真机匹配 `1.0`），需要让它在前台被自动关掉，
而不是靠人工点。

**与 M27 的关系（可共存，共用同一份 `dismiss_nodes`）**：

| | M27 `recover_unknown_page`（§6.4.1） | M30 步骤前守卫（本节） |
| --- | --- | --- |
| 触发条件 | 页面**未知**（`page` 为空 / doze） | 页面**已知但被弹框盖住** |
| 入口 | `maa_goto` / `maa_task` 的 PAGE_UNKNOWN 恢复 | `maa_task` 的 step 循环 |
| 预算 | `max_attempts = 3`（整次 goto 调用共享） | `max_dismiss_per_step = 3`（每步独立） |

M27 只在恢复落到 PAGE_UNKNOWN 时尝试关弹框；本例里页面始终被分类为 `page_main_white`，
M27 **永远不会被触发**，所以必须有独立的 M30 守卫。两份配置都用
`recovery.dismiss_nodes` 这一个显式允许列表，互不替代、不重排 `exit` 步骤。

**机制**：`maa_task` 的 step 循环（含 `exit` 步）在**每个 step 执行前**调用
`Progressive::dismiss_step_modals`（`maa-mcp/src/progressive.cpp`）。`maa_plan` 对
`expect_outcome` 不符的步重试时重新进入 `maa_task`，守卫随步骤重跑，因此「expect
校验失败后重试前」同样被覆盖。

1. `dismiss_nodes` 为空 → 守卫是**纯 no-op**：不多 probe、不多截图、不多日志、
   不按名字点击，`maa_task` 输出与改动前**逐字节一致**（不新增 `dismissed` /
   `dismissed_nodes` 键）；
2. 非空 → **按顺序** probe 列表里的名字（代码**不内置**任何默认节点名），收集可见集合；
3. 纯决策 `step_guard_decision(dismiss_nodes, visible, dismissed, max_dismiss_per_step)`
   （`maa-mcp/include/maa_mcp/recovery.hpp`，无设备依赖）给出 `Proceed / Dismiss / Exhausted`：
   - 命中 → `Dismiss`，**只点列表里那个名字**（复用 `node_click_center`：优先节点
     `target`，否则命中框中心），`classify` 重新分类（**不消耗 step**），再 probe 一轮
     确认弹框是否还在；
   - 未命中 → `Proceed`，本步按原逻辑继续执行；
   - `dismissed >= max_dismiss_per_step` → `Exhausted`，停止 dismiss，本步按**原逻辑失败**
     （弹框仍在时会像以前一样 `node not found`），绝不死循环；
4. `maa_task` 返回的 `out` 里记录 `dismissed`（计数）与 `dismissed_nodes`（**仅名字**，
   不含截图）——仅当真的关掉过弹框才写，默认配置下这两个键根本不出现。

`max_dismiss_per_step` 由 `config/mcp.local.json` 的 `recovery.max_dismiss_per_step`
读取（缺省 3），经 `main.cpp → register_maa_tools → Progressive::set_max_dismiss_per_step`
注入。预算**每步独立**（`guard_step` 每步传一个新的 `step_hits`），不跨步累加。

**配置**（`config/mcp.local.json`，本机**已由操作者加上 `dismiss_nodes`，不要改这个文件**，
这里只说明）：

```json
{
  "recovery": {
    "dismiss_nodes": ["ALAS_HANDLER_MISSION_POPUP_ACK"],
    "max_dismiss_per_step": 3
  }
}
```

`dismiss_nodes: []`（或整个 `recovery` 缺省）即关闭，恢复与步骤执行保持原样；
`mcp.example.json` 里的 `dismiss_nodes: []` 就是关闭态示例。

**安全边界与风险**：守卫**只点 `dismiss_nodes` 显式列出的名字**；代码里没有内置
`ALAS_HANDLER_POPUP_CONFIRM`（或任何节点名）作为默认，`step_guard_decision` 只返回允许
列表内的名字，列表外的可见节点（含 `confirm` / `purchase` / `claim` / `receive` 之类）
一律忽略。**但配置错误可能点到确认框**：若误把「立即前往 / 确定 / 购买 / 领取」按钮的
节点名写进列表，守卫会真的去点它。因此只应填已知安全的「我知道了 / 取消 / 关闭 X」
节点；本机 `mcp.local.json` 已核对为 `ALAS_HANDLER_MISSION_POPUP_ACK`（灰色「我知道了」）。
M30 不改 `pages` / `edges` / `proposals`，不改路由，默认（`dismiss_nodes` 为空）行为零变化。

**验证方式**：`scripts/build.ps1`（exit 0）编译并运行设备无关单测
`step_guard_test`（假 probe：空列表 → 0 次 probe；命中 1 个 → 1 次 dismiss 后继续；
连续命中 → 达上限 `Exhausted` 返回失败；命中集合为空 → 与不配置结果一致）、
`recovery_decision_test` / `task_dry_run_test` / `route_cache_test` /
`json_cache_test` 回归；`python maa-mcp/tests/dry_run_check.py` 全任务 dry-run 32/32。
本轮不连设备，守卫的**设备端行为未做真机验证**（真机弹框关闭效果待下一轮联调确认）。

## 7. 编译器 `compile.py`

从 `maa-alas/` 目录执行（两个参数的相对路径都以此为准）：

```powershell
cd maa-alas
python compile.py --graph graph --out ../tools/alas2maa/out
# 或直接用默认值：python compile.py
```

`status` 为 `declared`（源码声明）和 `mechanized`（真机验证）的边都会编译；`observed` /
`confirmed` / `suspect` 跳过。`declared` 是 M3 的默认状态——静态导入的边没有真机证据，
但先把机械路径铺开，失败时由 `maa_goto` 交回 AI，再用 `negatives.jsonl` / trace 收缩。
服信息（`server`）已经写在图里，不需要额外参数。

输出三个文件（分类器由 `build_classify.py` 单独生成）：

```text
out/
├── alas_nav_tasks_index.json    # JIT-1 扁平任务索引（见 §7.1），纯派生加速产物；绝不进 pipeline/
└── pipeline/
    ├── alas_nav_classify.json   # PAGE_* 分类器，53 页 + 入口/UNKNOWN
    ├── alas_nav_edges.json      # NAV_STEP_* / NAV_CLICK_* + ROUTE_*，约 125 节点
    └── alas_nav_tasks.json      # TASK_* 节点（attach 里放 steps/evidence）
```

`--check` 只校验不写盘；`--tasks <dir>` 指向别的提议目录；`--name` 改 edges 产物名。
清理/校验脚本要把 `alas_nav_tasks.json` 与 `alas_nav_tasks_index.json` 一起算进去。
索引固定写在 `out/` 根（不在 `pipeline/` 内），原因见 §7.1「为什么不能放进 pipeline」。

五条断言，任一失败即报错退出：

1. 每条可编译边（`declared` / `mechanized`）的 `button` 必须能在该服资源里找到对应节点；
2. `ambiguous:true` 的边不得生成单目标 STEP 节点；
3. `PAGE_CLASSIFY.next` 末尾必须是 `PAGE_UNKNOWN`；
4. 所有节点名全局唯一；
5. 同样输入两次编译字节级一致（遍历顺序固定为 `edges.json` 数组顺序）。

`TASK_*` 不自动生成。任务主体（"邮件一键领取"这类）是**提议**，由 AI 写入 `tasks/proposals/*.json`，经 trace 验证 ≥3 次才被编译器接纳：

```json
{
  "id": "TASK_MAIL_CLAIM_ALL",
  "entry": "page_mail",
  "steps": [
    { "node": "ALAS_MAIL_CLAIM_ALL", "expect": "page_mail" },
    { "node": "ALAS_UI_GOTO_MAIN",   "expect": "page_main" }
  ],
  "evidence": { "support": 0, "last_ok": null },
  "status": "observed"
}
```

实际提议（`maa-alas/tasks/proposals/TASK_EXERCISE_PREPARE.json`，
以及被阻塞保留的 `TASK_MAIL_CLAIM_ALL.json`）在示例之外还用到：

| 字段 | 作用 |
| --- | --- |
| `success_outcome` | 成功时的 outcome 标签（导航任务用 `reached`，领取任务用 `claimed`） |
| `exit` | 成功/失败/空邮箱都要走的收尾步骤（回主界面） |
| `empty_check` / `empty_reason` | 空分支探测节点；命中直接返回 `ok:true, reason:"already empty"` |
| step `mode` | `click`（默认）/ `click_if_present` / `ensure_checked`（toggle）/ `key` |
| `expect_node` / `expect_any` | 弹窗场景，分类器判不出页，只能按节点校验 |
| `goal` + `reject_if_node` | 目标步；失败时若该节点可见，说明游戏给了明确答复（业务拒绝），不算机械失败 |
| `optional` / `when_node` / `timeout_ms` | 可选步 / 条件步 / 单步超时 |
| `empty_if_missing` | 步级（默认 false）。目标节点未命中（`probe.hit==false`）时直接让整任务以 `outcome=empty`、`ok=true` 干净结束，不点击、不继续后续步、不计 support；字段缺省时仍按失败/矛盾处理 |

`evidence` 不由人写：`induct_tasks.py` 从 episode 的 task summary 统计后回填；
`support` 只算 `claimed` / `empty` / `reached`，`rejected` 只进 `outcomes`，不涨 support。
`compile.py` 只按 `support/contradict` 决定是否接纳。

### 7.1 JIT-1：任务索引（编译期预索引，运行期只读加速）

> 源码级优化，不连设备。把「每次 `maa_task` 都读并解析 `tasks/proposals/<id>.json`」
> 的固定开销，换成「编译期抽一张扁平表 + 运行期缓存命中」。

**目的**

`maa_task`（含 `dry_run`）每次调用都 `ifstream` 打开 `tasks/proposals/<id>.json` 并
`mjson::parse`。同一批任务反复校验 / 执行时，这部分是固定 IO+解析成本。JIT-1 让
`compile.py` 额外产出 `alas_nav_tasks_index.json`，把每个已编译 `TASK_*` 节点的
`attach` 预抽成 `{id: attach}` 扁平表；`maa_task` 先查这张表（走现有 JSON 缓存），
命中就跳过读盘与解析。索引**只是加速**：不改 `proposals` / `pages` / `edges` 语义，
不改任务默认行为正确性；任何异常都 fail-safe 回退到原 proposal 读取路径。

**文件**

| 文件 | 作用 |
| --- | --- |
| `maa-alas/compile.py` | `build_index()` 产出 `alas_nav_tasks_index.json`（写到 `out/` 根）；两次生成字节一致断言；`load_bundle` 跳过索引文件；编译时清理 `out/pipeline/` 下的旧索引残留 |
| `out/alas_nav_tasks_index.json` | 产物：`{schema:1, source_sha256, tasks:{id:attach}}`；`source_sha256 = sha256(alas_nav_tasks.json 落盘字节)`；位于 `out/` 根，**不**在 `pipeline/` 内 |
| `maa-mcp/include/maa_mcp/task_index.hpp` | 纯函数（无设备 / 无文件依赖）：`sha256_hex` / `validate` / `lookup`；`kIndexFile` 注释写明索引只能在 out 根 |
| `maa-mcp/src/progressive.cpp` | `task()` 与 `task_dry_run()` 的加载顺序：索引优先、fail-safe 回退、记日志；`task_from_index` 只在 `out/` 根找索引（不再进 `pipeline/`）；`load_pipeline_nodes` 跳过索引文件 |
| `maa-mcp/tests/task_index_test.cpp` | 设备无关单测：SHA-256 已知向量 + validate/lookup 分支；`build.ps1` 自动编译运行 |
| `maa-mcp/tests/jit_bench.py` | 基准：`maa_task dry_run` 连续 20 次 × 3 任务，对比「索引存在 / 临时改名强制回退」；断言索引不在 `pipeline/` 内 |
| `maa-mcp/tests/task_index_bundle_test.py` | 回归：断言「索引在 out 根时 bundle 可加载 / 放进 pipeline 则加载失败」，device-free / CI 可跑 |

**为什么不能放进 `pipeline/`（实测踩过的坑）**

MaaFramework 会把 `out/pipeline/` 下**每个** `*.json` 当节点文件加载。JIT-1 索引是
`{schema, source_sha256, tasks}` 文档，顶层 `schema`（整数）/`source_sha256`（字符串）
不是节点定义，属于非节点文件；把它放进 `pipeline/` 会让**整个资源包加载失败**
（`maa_connect` 报 `failed to load resource bundle`），所有依赖 `maa_connect` 的工具
随之全挂——实测把索引移到 `out/` 根即恢复，移回 `pipeline/` 立刻复现。这与「plans
文档不能进 `pipeline/`」是同一条规则。因此索引固定写在 `out/` 根：`compile.py`
编译时清理 `out/pipeline/alas_nav_tasks_index.json` 旧残留；`task_from_index` 只在
`out/` 根找索引（显式 `resource_path`，否则仓库根 `tools/alas2maa/out`），不再进
`pipeline/` 子目录；`file_stamp` 配对仍用 `out/pipeline/alas_nav_tasks.json`。
`load_bundle` / `load_pipeline_nodes` 仍按文件名跳过索引，作为遗留防御。

索引内容等于 `alas_nav_tasks.json` 里各 `TASK_*` 的 `attach`（`entry` /
`success_outcome` / `steps` / `exit` / `empty_check` / …），按 id 排序、复用
`serialise()`，确定性。运行期 `lookup()` 把 id 注入为 `proposal.id`，使下游
`task_validation::validate` 与直接读 proposal 得到**逐字节相同**的结果——这是
「索引只是加速」的关键。

**失效规则**

取索引前逐级判定，任一步不过就回退读 `tasks/proposals/<id>.json`：

1. `dir` 非默认 `maa-alas/tasks/proposals`（fixture / 别的提议集）→ 直接回退；
2. `out/` 根找不到索引文件（含基准的临时改名；显式 `resource_path` 与仓库根都没有）→ 静默回退；
3. 缓存键绑定索引与 `alas_nav_tasks.json` 的 `size + mtime`：任一被重编译 / 篡改
   即视为新键，强制重新加载并复算摘要；
4. 重新加载时：`schema != 1`、`source_sha256` 缺失或不等于当前
   `alas_nav_tasks.json` 的 SHA-256、索引解析失败、源文件读不到 →
   **记日志并用 proposals（fail-safe）**；
5. 索引里没有该 `id`（未编译提议）→ 正常回退，不记日志。

命中后走现有 `JsonCache`（默认 TTL 10 分钟，空闲由 `sweep_cache()` 卸载），
不额外常驻；命中期间不重复读盘、不重复解析。`source_sha256` 用
`alas_nav_tasks.json` 的**落盘字节**计算（`compile.py` 以 `write_bytes` 写、C++ 以
二进制读），避开 Windows 文本模式 CRLF 转换导致摘要不一致。

**基准结果**

```powershell
python maa-mcp/tests/jit_bench.py
```

每个场景用独立 server 进程（隔离缓存），预热后连续调用 `maa_task dry_run` 20 次
（按 3 个已编译任务轮转），记录 `total_ms` / `mean_ms`（附 min/median/max 抗噪声），
输出两场景对比：A「索引存在」对 B「临时改名 `alas_nav_tasks_index.json` 强制回退」。
脚本同时用 `maa_cache stats` 证明 A 真把索引加载进缓存、B 没有，并断言两场景逐次
返回的 dry-run JSON 完全一致（正确性不变）。

注意：单次 `maa_task dry_run` 里 `load_pipeline_nodes`（遍历全部 `pipeline/*.json`）
是两场景共有的主要开销，且单个 proposal 很小，因此 A/B 耗时差可能只有百分之几。
基准如实打印数据、不对显著性做断言；PASS 只取决于「A 命中索引 / B 未命中 /
结果一致」三条不变量。数字由脚本运行时产出（`total` / `mean` / `delta` 三行），
不写死在文档里。

### 7.2 JIT-2：`plan_route` 路由缓存（source-only，不连设备）

> 源码级优化。**JIT-1 实测无收益（-3.7%）**，不做默认路径；JIT-2 改为给
> `plan_route` 的重大 BFS 加 `(start,target)` 结果缓存：同一对页面反复规划时，
> 命中缓存直接返回已算好的 `vector<NavHop>`，不再每次重建邻接表 + 跑 BFS。

**目的**

`maa_goto` / `nav_check` 每次都调 `plan_route`：`plan_route` 先遍历全部
`nav_edges_` 重建 `outgoing` 邻接表（O(E)），再跑一次 BFS。JIT-2 把这段 BFS
**逐字**提取成 `plan_route_bfs(edges, start, target)`（行为完全不变），并在其上
叠一层 `RouteCache`。缓存只跳过「重算同一个结果」，不改变任何路径判定。

**文件**

| 文件 | 作用 |
| --- | --- |
| `maa-mcp/include/maa_mcp/route_cache.hpp` | 纯逻辑、设备无关：`NavEdge` / `NavHop`（从 `progressive.hpp` 迁入）、`plan_route_bfs` 逐字提取的 BFS、`RouteCache`（`(start,target)` 键 + 代数失效）、`resolve_route`（组合 BFS 与缓存） |
| `maa-mcp/include/maa_mcp/progressive.hpp` / `src/progressive.cpp` | `plan_route` 改为委托 `plan_route_bfs`；新增 `route()` 工具方法、`invalidate_routes()` 与成员 `route_cache_` / `graph_generation_`；在四处失效点调用 |
| `maa-mcp/src/mcp_tools.cpp` | 注册 `maa_route`（工具数 28 → 29） |
| `maa-mcp/tests/route_cache_test.cpp` | 设备无关单测：假邻接表构造 BFS，验证命中/失效/不同 key 不串/no_cache 与 cached 一致；`build.ps1` 自动编译运行 |
| `maa-mcp/tests/jit_bench_route.py` | 基准：同一 `(from,to)` 调 30 次，对比 `no_cache` vs `cached` 的均值与总量，给出 delta |

**缓存设计**

- key = `(start, target)`，两者都先经 `canonical_page(page_alias_, …)` 归一
  （别名页与代表页共用同一条缓存）；value = `vector<NavHop>`。
- `resolve_route(edges, cache, generation, start, target, no_cache)` 纯函数：
  `no_cache=true` 时**不读也不写**缓存、直接 `plan_route_bfs`（可作确定性基线）；
  否则先 `get`，未命中再算并 `put`。因此 `cached` 与 `no_cache` 返回的
  `route` / `steps` 必然逐字节相同——这是「不改变路由结果」的保证。
- 缓存有效性绑定一个由 `Progressive` 持有的 `graph_generation_` 代数计数器。
  `RouteCache::get/put` 发现传入代数与条目所属代数不同，就丢弃全部旧条目再处理。

**失效规则**（三处，均调用 `invalidate_routes()` = `route_cache_.clear()` + `++graph_generation_`）

1. `ensure_graph` 重新加载图（或 `maa_cache clear` / `sweep_cache` 卸载图表导致
   派生结构清空）时清缓存；
2. `record_negative` 成功后清缓存——负证据会把 `declared` 边踢出可执行集，
   从而改变 BFS 的可走边与路径；
3. 图版本变化用**加载代数 counter**（而非 edges 文件 mtime）判定：每重新加载
   一次 `++graph_generation_`，该代数的旧路由全部作废。选 counter 是为了保持
   设备无关、可单测、不受文件系统时间戳精度影响。

**新工具 `maa_route`**

参数 `{from, to, no_cache?}`；离线可用（`require_connected=false`，只读 graph，
不连设备/不点击）。返回
`{ok, from, to, reachable, steps, route:[{button,to[]}], cached}`。
`no_cache=true` 绕过缓存直接算，专供基准对比 `cached` 与 `no_cache` 的一致性。

**单测与基准**

`route_cache_test.cpp` 用一张假邻接表（`A→B→C→D`、`A→E→D`、`X→Y`）验证：
首调 miss / 再调 hit、命中值等于纯 BFS；`(A,D)`/`(A,C)`/`(B,D)`/`(X,Y)`
四个 key 互不串；`clear()` 与代数 +1 都使缓存失效；`no_cache` == `cached`
== `plan_route_bfs`（含不可达 / 起点==终点 的空路线）。

`jit_bench_route.py` 用两个独立 server 进程（隔离进程内缓存），预热后对同一
`(from,to)` 各调 30 次，输出 `total` / `mean`（附 min/median/max）与 delta。
PASS 只取决于三条不变量：逐次结果（去掉 `cached`）完全一致、`no_cache` 恒
`cached=false` / `cached` 恒 `cached=true`、目标可达；**不对提速做断言**。
JIT-1 的教训是 BFS 只是整次 MCP 调用里很小的一部分（stdio 往返 / JSON 序列化 /
`ensure_graph` 是两场景共有主开销），delta 可能只有百分之几甚至因噪声为负——
脚本如实打印数据与「未提速」提示，不粉饰。

**约束**：不改变路由结果（`cached` 与 `no_cache` 必须返回完全相同的步骤）；
不改 `pages.json` / `edges.json`。

### 7.3 JIT-3：`load_pipeline_nodes` 节点名集合缓存（source-only，不连设备）

> JIT-1（-3.7%）与 JIT-2（-56.8%）都撞在同一堵墙：**每次 `maa_task` 调用都要把
> `tools/alas2maa/out/pipeline/` 下全部 JSON 重新 scan+parse**。基准脚本里那句
> 「`load_pipeline_nodes` 是两场景共有的主要开销」指的就是它。JIT-3 直接缓存这份
> 「节点名集合」，命中即跳过全部读盘与解析。

**目的**

`Progressive::task_dry_run()` 与 `task()` 的校验路径都要构造
`task_validation::Context`，其中 `nodes` 来自 `load_pipeline_nodes(pipeline_dir)`：
遍历目录、逐个 `mjson::parse`、再按 `recognition/action/template/roi/target/next`
筛出节点名。当前规模是 **48 个 JSON / 约 886 KB / 2231 个节点**，这份集合在一次
server 进程生命周期里几乎不变，重复计算纯属浪费。

**文件**

| 文件 | 作用 |
| --- | --- |
| `maa-mcp/include/maa_mcp/node_cache.hpp` | 纯逻辑、设备无关：`PipelineStamp{files,total_bytes,max_mtime}`、`NodeSet{names}`、`NodeCache`（key=目录字符串，两级失效） |
| `maa-mcp/include/maa_mcp/progressive.hpp` | 新增 `pipeline_nodes(dir, note)` 与成员 `node_cache_` / `pipeline_dir_`；`invalidate_nodes()` |
| `maa-mcp/src/progressive.cpp` | 新增 `pipeline_stamp()`（`std::error_code` 版 stat，任一失败即判 stamp 不可信）；`pipeline_nodes()` 命中复用、未命中才 `load_pipeline_nodes`；`cache_clear()` 与 `sweep_cache()` 卸载图表时同步 `invalidate_nodes()`；`cache_stats_json()` 增加 `node_cache` 诊断块 |
| `maa-mcp/tests/node_cache_test.cpp` | 设备无关单测：命中/stamp 三要素各自失效/目录不串/clear/代数递增/snapshot 只报 live 条目/空集合仍算命中；`build.ps1` 自动编译运行 |
| `maa-mcp/tests/jit_bench_nodes.py` | 基准：两个独立 server 进程，A=缓存生效、B=每次调用前 `maa_cache clear` 强制冷启动 |
| `maa-mcp/tests/node_cache_bench.md` | 三个 JIT 的基准方法学差异与「共同开销下限」说明 |

**失效规则**（两级，与 RouteCache 同风格）

1. **stamp 失效**：`files` / `total_bytes` / `max_mtime` 任一变化即未命中
   （重编译、增删节点文件、改节点都会改变三者之一）；
2. **代数失效**：`invalidate_nodes()` = `clear()` + `bump_generation()`，
   由 `maa_cache clear` 与 `sweep_cache()` 卸载图表时调用；旧代条目即使 stamp
   相同也不再命中（惰性清除，不额外遍历）。

**fail-safe**：`pipeline_stamp()` 用 `std::error_code` 版本 stat，任何一次失败
（目录不存在、权限、迭代中途出错）都直接判 stamp 不可信 → **返回 fresh 结果且不写
缓存**。也就是说缓存只可能「少加速」，绝不会改变返回的节点集；`13` 个
`local/nodes.json` 覆盖名仍由调用方 `task_dry_run` 在返回后插入，与未命中路径
走的是同一段逻辑。

**基准结果**（`python maa-mcp/tests/jit_bench_nodes.py`，20 次 × 3 任务）

```text
A 缓存生效 : total  57.989 ms  mean  2.8994 ms  median  2.9007 ms
B 强制冷启 : total 381.790 ms  mean 19.0895 ms  median 18.9844 ms
delta      : +323.801 ms (+658.4%, B/A = 6.58x)
正确性     : A/B 返回 JSON 逐字节相同 → True
缓存证据   : maa_cache stats 的 node_cache.dirs 报 files=48 / total_bytes=886300 / names=2231
```

这是三个 JIT 里**第一个有实质收益且量级明显**的：单次 dry-run 从约 19 ms 降到约
2.9 ms。原因很直接——它省掉的是「48 个文件的读盘 + JSON 解析」，而不是 JIT-1/2
那种「一次很小查询里的一个子步骤」。

**约束**：不改 `proposals` / `pages` / `edges` 语义；缓存只加速、缺失即回退；
默认正确性不变（`dry_run_check` 33/33、八项单测全 PASS）。

**四个 JIT 横向对比**（同一台机器、同一批已编译任务、同为 device-free）

| JIT | 缓存对象 | 失效键 | 实测 delta | 结论 |
| --- | --- | --- | --- | --- |
| JIT-1 | 任务扁平索引 `alas_nav_tasks_index.json` | 路径 + size/mtime + source_sha256 | **-4.2%**（A 反而略慢） | 无收益，保留但不走默认路径 |
| JIT-2 | `(start,target)` 路由 BFS 结果 | 图加载代数（reload / 负证据 / clear） | **-53.7%**（0.136 → 0.063 ms） | 有收益，但绝对值太小 |
| JIT-3 | pipeline 节点名集合（48 JSON / 886 KB / 2231 节点） | `PipelineStamp`（files + bytes + max_mtime） | **-84.8%**（19.09 → 2.90 ms，进程内） | 量级明显，走默认路径 |
| JIT-5 | 同一份节点名集合（跨进程） | 同一个 `PipelineStamp` | **-65%**（27.3 → 9.5 ms，新进程首次调用） | 量级明显，走默认路径 |

JIT-3 有实质收益而 JIT-1/2 没有，原因在「被省掉的绝对工作量」：节点集合是
48 次读盘 + 48 次 JSON 解析（Python 端实测约 409 ms，C++ 侧约 16 ms），而路由 BFS
在内存图上是微秒级、单任务索引只是一个几百字节的小 JSON。这也是这类「重复固定
开销」缓存的通用判据：**先量清被缓存那一步的真实耗时，再决定值不值得缓存**。

JIT-3 与 JIT-5 缓存的是**同一份数据**，只是作用域不同：JIT-3 管进程内重复调用
（19.09 → 2.90 ms），JIT-5 管跨进程的首次调用（27.3 → 9.5 ms）。两者叠加后的完整
分层是「内存 → 磁盘 → 老实算」（见 §7.5）。

> JIT-3 的命中率现在可由 `maa_cache stats.jit.node_set` 直接观察（见 §7.4），不必再靠基准脚本间接推断。

### 7.4 JIT-4：三个 JIT 缓存的统一可观测性（source-only，不连设备）

> 补齐诊断。JIT-1 / JIT-2 / JIT-3 都已落地，但此前只有 JIT-3 在 `maa_cache stats`
> 里有 `node_cache` 诊断块；JIT-1（任务索引）与 JIT-2（路由缓存）的命中率完全不可见，
> 无法判断线上到底有没有用。JIT-4 **不新增缓存、不改任何缓存命中判定、不改既有返回
> 字段形状**，只给三个缓存加统一的「命中 / 未命中 / 淘汰」计数，并汇到一处可观测。

**目的**

- 让「这个缓存到底命中了没」变成一条可查询的数字，而不是靠基准脚本间接推断；
- 三个缓存用同一套口径（hit / miss / eviction），便于横向比较「值不值得缓存」；
- 计数只增不减，唯一重置入口是 `maa_cache clear`——「计数」与「缓存语义」彻底隔离，
  计数绝不参与任何晋升 / 降级 / 命中判定。

**文件**

| 文件 | 作用 |
| --- | --- |
| `maa-mcp/include/maa_mcp/jit_stats.hpp` | 纯逻辑、头文件实现、设备无关：`Counter{hits,misses,evictions}`（均为 `uint64_t`）、`JitStats`（`bump_hit/bump_miss/bump_eviction/snapshot/reset`）；四个固定常量键 `task_index / route / node_set / json_cache`，不做动态字符串拼接；无锁（与 `Progressive` 其它状态一致，工具调用串行处理） |
| `maa-mcp/include/maa_mcp/progressive.hpp` / `src/progressive.cpp` | `Progressive` 持有 `JitStats jit_stats_`；在五个计数点埋点；`cache_stats_json()` 增加顶层 `jit` 对象；`cache_clear()` 末尾 `reset()` |
| `maa-mcp/tests/jit_stats_test.cpp` | 设备无关单测（初始全 0 / hit-miss 各自累加 / 不同 key 不串 / eviction 独立 / reset 归零 / snapshot 返回副本），`build.ps1` 自动编译运行 |
| `maa-mcp/tests/jit_stats_check.py` | 端到端可观测验收：mock MaaFramework 起一个 server，连调 5 次 `maa_task dry_run` 后读 `maa_cache stats.jit`，再 `maa_cache clear` 读 stats 断言归零；退出码 0/1/2（缺 exe 为 2） |

**计数点**（全部在既有代码路径里，不改变任何逻辑分支 / 缓存命中判定，只做 `+1`）

| key | 命中 hit | 未命中 miss | 淘汰 eviction |
| --- | --- | --- | --- |
| `task_index`（JIT-1） | `task_from_index()` 成功返回索引（`lookup` 命中） | `task_from_index()` 任一 `return false` 回退（含 custom dir / 索引缺失 / 校验被拒 / 无该 id 的**全部 fail-safe 分支**） | —（索引走现有 `JsonCache` 的 TTL，不产生独立失效事件） |
| `route`（JIT-2） | `route()` 调 `resolve_route()` 后 `result.cached == true` | `result.cached == false`（含 `no_cache=true` 的绕过，本就不算命中） | 每调用一次 `invalidate_routes()` = +1（按「一次失效」计，不按条目数；发生在图重载 / 记负证据 / sweep 卸载 / `maa_cache clear`） |
| `node_set`（JIT-3） | `pipeline_nodes()` 里 `node_cache_.get()` 命中 | 未命中或 stamp 不可信的 fail-safe 走 scan+parse | 每调用一次 `invalidate_nodes()` = +1（`maa_cache clear` / sweep 卸载图表） |
| `json_cache` | — | — | — |

`json_cache` 是预留的固定常量键，**不从 `JitStats` 侧累加**：它的命中 / 加载情况沿用
现有 `JsonCache` 统计口径，即 `maa_cache stats` 的 `loaded`（已加载表的 `{path, age_ms}`）
与 `ttl_ms`；本次**不改 `json_cache.hpp`**。

**字段形状**

`maa_cache stats`（`op=stats`，默认）新增顶层 `jit` 对象（既有 `loaded` / `ttl_ms` /
`node_cache` 字段**形状完全不变**，向后兼容）：

```json
{
  "loaded": [ { "path": "...", "age_ms": 0 } ],
  "ttl_ms": 600000,
  "node_cache": { "entries": 1, "generation": 0, "pipeline_dir": "...", "dirs": [ "..." ] },
  "jit": {
    "task_index": { "hits": 12, "misses": 3, "evictions": 0 },
    "route":      { "hits": 8,  "misses": 2, "evictions": 1 },
    "node_set":   { "hits": 11, "misses": 1, "evictions": 0 }
  }
}
```

- `node_cache` 块在 JIT-5（§7.5）里只**追加**三个只读诊断字段，既有字段形状不变：`disk_path`（磁盘快照绝对路径）、`disk_hit_last`（bool，最近一次 `pipeline_nodes` 是否由磁盘快照命中返回）、`disk_status`（磁盘层最近一次结果：`loaded / absent / invalid / write_failed / disabled`）。
- `jit` 正好三个子对象，对应三个 JIT 缓存；每个都是 `{hits, misses, evictions}` 三个计数器。
- `evictions` 记「失效事件次数」而非被清掉的条目数（一次 `invalidate_*()` = +1）。
- `op=clear` 时先作废路由 / 节点缓存（各 +eviction），再 `reset()` 把全部计数归零——
  `maa_cache clear` 是**全量重置**，clear 之后读 stats 看到的 `jit.*` 应全为 0。

**如何解读命中率**

读取：`maa_cache {"op":"stats"}`，看 `jit.<key>`。命中率 ≈ `hits / (hits + misses)`：

- 比率接近 1：同一批页面 / 任务反复跑，缓存稳定复用（JIT-3 典型：5 次同任务 dry_run
  约 1 miss + 4 hit ≈ 80%）；
- `hits` 恒为 0、`misses` 一直涨：缓存从未生效——要么调用模式根本不重复，要么失效太频繁
  （看 `evictions`：每次图重载 / 负证据 / `maa_cache clear` 都会清一次）。JIT-1 实测 -4.2%
  属于「命中了但省下的绝对工作量太小」，现在可直接用 `jit.task_index` 复核，不必再跑基准；
- `hits + misses == 0`：该缓存路径本次启动以来完全没被走到（例如只跑 `maa_task` 时
  `route` 恒为 0，因为 `resolve_route` 只在 `maa_route` 里调用）；
- 三个数字只是**诊断**，不参与任何晋升 / 降级 / 缓存命中判定。

**约束**：不改 `proposals` / `pages` / `edges`；不改任何缓存命中判定逻辑（只加计数）；
不改既有返回字段形状；`reset()` 只由 `maa_cache clear` 触发。

### 7.5 JIT-5：节点名集合的跨进程磁盘快照（冷启动加速，source-only，不连设备）

> JIT-3 的 `NodeCache` 是**进程内**内存缓存：同一 server 进程里重复 `maa_task dry_run`
> 命中后约 2.9 ms（§7.3），但测试脚本 / 每次重连都是**新进程**，第一次调用仍要付
> 全价。实测（mock 环境，可复现）：启动 + initialize 仅约 14 ms，**而新进程首次
> `maa_task dry_run` 要 26.1 ms**，之后 4.1 / 3.7 / 4.0 ms（JIT-3 内存命中）；其中
> 单次 scan+parse 48 个 pipeline JSON 约 16 ms、stamp 的 stat 约 2.2 ms。JIT-5 把
> 节点名集合 `NodeSet` 连同 `PipelineStamp` 落盘，用 stamp 当键做**跨进程**复用，
> 让冷启动也从「48 次读盘 + 解析」降为「一次 stat + 读一个小快照」。

**目的**

- 补上 JIT-3 覆盖不到的「新进程首次调用」：缓存改为分层复用，跨进程不再重复 scan+parse；
- 磁盘快照是纯派生数据，卸载 / 篡改 / 写失败都只退化成「不加速」，返回的节点集与未改动前逐字节相同；
- 与 JIT-3 共用同一个 `PipelineStamp`，失效口径一致，不引入第二套时间戳逻辑。

**文件**

| 文件 | 作用 |
| --- | --- |
| `maa-mcp/include/maa_mcp/disk_cache.hpp` | 纯逻辑、设备无关、**无文件 IO**：`dump(stamp,dir,names)` / `parse(text,out)` 序列化 `NodeSet + PipelineStamp`；`names_sha256` 复用 `task_index.hpp::sha256_hex`（不新写 SHA） |
| `maa-mcp/src/progressive.cpp` | `Progressive::pipeline_nodes` 在内存缓存之前接入磁盘层；`disk_cache_path()` 定位、读/写快照；`cache_stats_json()` 追加 `disk_*` 诊断；`cache_clear()` 删除磁盘快照 |
| `maa-mcp/include/maa_mcp/progressive.hpp` | 新增 `disk_path_` / `disk_hit_last_` / `disk_status_` 三个只读诊断成员 |
| `maa-mcp/tests/disk_cache_test.cpp` | 设备无关单测（往返 / 篡改 names / schema≠1 / 缺字段 / max_mtime 字符串 / names 乱序 / 确定性），`build.ps1` 自动编译运行 |

**磁盘布局与「为什么不能放 `pipeline/`」**

- 快照落在仓库根 **`maa-mcp/.cache/pipeline_nodes.json`**：由 `find_repo_root()` 定位（与 dry-run 找源数据同口径），目录不存在先 `create_directories`；定位不到仓库根即静默禁用磁盘层。路径与工作目录无关，保证不同进程写的是同一个文件。
- **绝不落进 `pipeline/`**：MaaFramework 把 `pipeline/*.json` 全当节点文件加载，这份 `{schema, …}` 快照不是节点文件，放进 `pipeline/` 会让**整个资源包加载失败**（JIT-1 教训，见 `task_index.hpp` 头注 / §7.3）。`.cache/` 与资源包 `pipeline/` 平级、且不在任何 `pipeline/` 目录内，不会被当节点加载。

**序列化格式**（单行 JSON + 一个末尾换行，字段顺序固定）

```json
{ "schema": 1, "dir": <pipeline 目录>, "files": <n>, "total_bytes": <n>,
  "max_mtime": <n>, "names": [...], "names_sha256": <hex> }
```

- `dump(stamp, dir, names)`：`names` 排序、字段顺序固定、末尾单个换行 → 确定性；相同输入两次 dump 字节相同，不同顺序的同一集合也相同。
- `parse(text, out)` 校验：`schema == 1`、字段齐全、`max_mtime` 为整数、`names` 为字符串数组且有序、`names_sha256` 与 names 重算一致；任一不过返回 false，且 `out` 不被改写（fail-safe）。

**失效规则**

- 键就是 `PipelineStamp`：目录 `dir` / 文件数 `files` / 累计字节 `total_bytes` / 最大 `max_mtime` 任一变化，读到的快照 `dir` 或 stamp 不匹配 → 自动 scan+parse 并重算重写；
- `maa_cache clear` 删除该磁盘快照（删不掉也不报错）；
- 内存层的代数失效仍由 JIT-3 的 `invalidate_nodes()` 管，磁盘快照自身只用 stamp 判定，两套失效互不干扰。

**fail-safe**

- 任何磁盘失败（读不到 / 解析失败 / 摘要不符 / 写不进 / 定位不到仓库根 / 目录创建失败）一律**静默降级**：结果与改动前逐字节相同，只是不加速；**不向 stdout/stderr 打日志**（会污染 MCP stdio 客户端），最多把结果写进 `maa_cache stats.node_cache` 的 `disk_*` 字段。
- 缓存只加速：不改 `proposals` / `pages` / `edges`，不改任何任务 / 路由语义；节点集合命中任何一层返回的都是同一份 `std::set`。

**与 JIT-3 的分层关系**（都在 `Progressive::pipeline_nodes` 内）

```text
内存 NodeCache 命中 ─────────────► 直接返回（JIT-3，进程内，hot path）
        │ miss
        ▼
磁盘快照 parse 且 dir/stamp 都匹配 ► 填内存缓存(put)后返回（JIT-5，跨进程）
        │ 读不到 / 解析失败 / 摘要不符 / dir 或 stamp 不匹配 / 写不进
        ▼
scan+parse 48 个 pipeline JSON ──► 同时写内存缓存 + 磁盘快照（供下次冷启动复用）
```

三层只是「先查快表、再查慢表、最后老实算」，命中任一层返回的节点集逐字节相同。磁盘层**只在内存未命中后**才查询，进程内重复调用仍由内存层兜住；JIT-4 的 `jit.node_set` 计数口径（只描述内存 `NodeCache` 命中/未命中）保持不变。

**诊断**（`maa_cache stats.node_cache`，只读追加，不改既有字段形状）

`disk_path` / `disk_hit_last` / `disk_status`（`loaded / absent / invalid / write_failed / disabled`）。

**实测（mock 环境，可复现；每次都是新进程）**

```text
冷启动（删快照）      : 首次 dry_run 26.1 ms   → disk_status=absent（随后写出快照）
后续进程（快照有效）  : 首次 dry_run  9.2 / 8.3 ms → disk_status=loaded, disk_hit_last=true
同进程第二次          : 3.5 ms（JIT-3 内存命中，磁盘层不再查询）
快照体积             : 79.7 KB / 2198 个节点名
```

冷启动的 26.1 → 9.2 ms 里，省掉的是「48 次读盘 + 48 次 JSON 解析」（约 16 ms），
剩下的 2.2 ms 是 stamp 的 stat、其余是 stdio 往返与 JSON 序列化——这就是「共同开销
下限」在 JIT-5 上的体现。

**一个真实 bug（已修）**：`pipeline_stamp()` 最初用 `mtime.time_since_epoch()` 取毫秒。
Windows 下 `file_clock` 以 **1601** 为原点、原生 rep 为负值，`max_mtime` 因此**恒为 0**
（只是初始值），mtime 这一维完全失效：实测「只 touch 一个 pipeline JSON、字节不变」
时 `disk_status` 仍是 `loaded`（本该 invalid）。现改为经
`file_time_type::clock::to_sys()` 转到 1970 原点后再取毫秒。修复后同一实验得到
`disk_status=invalid` → 重算重写快照 → 下一个进程重新 `loaded`。
`jit5_disk_check.py` 把「`max_mtime > 0`」以及 mtime-only / 内容两种失效都固化成断言，
防止这个 bug 回归。

**约束**：不改 `proposals` / `pages` / `edges`；不改任何任务 / 路由语义；缓存只加速；盘中产物不得落在 `pipeline/` 内；不向 stdout/stderr 打印缓存日志。

### 7.6 JIT-6：高频用法速查数据文件（JIT 的另一种表达，source-only，不连设备）

> §7.1–7.5 的五个 JIT 都是「加速缓存」：缓存任务索引 / 路由 BFS 结果 / pipeline 节点名集合，
> 省的是运行期重复的 CPU + IO，用 `PipelineStamp`（files + bytes + max_mtime）判失效，
> 产物是纯派生的加速件。JIT-6 **不是缓存**——它是「JIT」这个词的另一种表达：
> **把平时最高频的用法直接固化成一份自解释的数据文件**，在文件头/字段名里写清频次与用途，
> 人和 agent 打开就能照抄调用。详见 `docs/operator-guide.md` §10。

用户的原始表述是：「JIT 的另一种表达不是『加速缓存』，而是『把平时的高频用法直接写成一个
数据文件，并在文件头或文件名里说明频次与用途，这样调用时非常直观』」。这一层落地的就是
`maa-alas/usage.py` 生成的 `maa-alas/usage/frequent-tasks.json`：

- 数据来自 **L0 证据**：`episodes/ep_*/trace.jsonl` 中 `action.op=="task"` 的
  `action.task`（不是 `action.id`、也不是 `d.id`），**一条 trace 行算一次**，按真实调用
  次数排序。所以它是 profile-guided 的「速查表」，而不是规则、不是 pipeline、不是授权。
- 文件头自解释：`file_purpose`（用途）/ `how_to_call`（`maa_task {"id": ...}` 或
  `maa_plan {"plan_id": ...}`）/ `counting_rule`（统计口径）/ `safety`（`blocked=true`
  只统计展示、禁止调用）/ `source`（episodes / task_calls / distinct_tasks / first_seen /
  last_seen / top）。`entries[]` 每条给 `rank`/`count`/`share`/`purpose`/`call`/`compiled`/
  `blocked`/`blocked_reason`；`plans` 段按目录列出计划（计划没有 trace 频次）。
- 确定性、无时间戳、按 `(count 降序, id 升序)` 排序；`--check` 逐字节比对产物是否最新，
  可进 CI 当「速查表与 L0 证据一致」的守卫。产物放 `maa-alas/usage/`，**绝不**进
  `tools/alas2maa/out/pipeline/`（那里每个 JSON 都会被当节点加载，§7.1 的教训）。

**它和 §7.1–7.5（缓存类 JIT）的区别**：

| 维度 | §7.1–7.5 缓存类 JIT | §7.6 高频用法速查 |
| --- | --- | --- |
| 优化对象 | 运行期的 CPU / IO（重复 parse、重复 BFS） | 人 / agent **调用前的决策与查找**成本 |
| 是否进 hot path | 是，命中直接返回 | 否，不参与任何执行路径，只被「读」 |
| 失效判定 | `PipelineStamp` / reload 代数 / clear | L0 trace 变化 → `--check` 判定产物是否最新 |
| 产物性质 | 纯派生加速件（索引 / 快照），不改变行为 | 自解释数据文件，描述「平时怎么调」，不产生规则 |
| 阻塞项 | 无 | `blocked=true` 仍列出、但禁止调用（邮件/购买类） |
| 命中率可观测 | `maa_cache stats.jit` 的 hits/misses | 不需要；靠 `--check` 保证新鲜度 |

一句话：缓存类 JIT 让「同一件事第二次更快」，JIT-6 让「第一次要调什么」根本不用想——
在需要发起调用的那一刻，按真实频次排好、带用途注解、可直接照抄的答案已经摆在那儿。
两者都遵守「AI 只产证据不产规则」：速查表是从 L0 证据确定性派生的只读视图，
`blocked` 条目只做统计展示、绝不变成可调用授权，真正的闸门仍在 `plan.py` / `compile.py`。

**实测数据**（本机 422 个 episode / 1276 条 `task` 记录 / 46 个 distinct task，
日期覆盖 2026-11-13..2026-11-16；统计口径为 `trace.jsonl` 每行的 `action.task`）：

```
TASK_MAIL_CLAIM_ALL     238   (2026-11-13..2026-11-13)   ← 禁止项，必须标 blocked
TASK_MISSION_CLAIM      227   (2026-11-14..2026-11-16)
TASK_COMMISSION_CLAIM   226   (2026-11-14..2026-11-16)
TASK_WEEKLY_CLAIM       114
TASK_ISLAND_PHONE        75
TASK_EXERCISE_PREPARE    50
... 共 46 个 distinct task，1276 次调用
```

频次第一的 `TASK_MAIL_CLAIM_ALL` 命中 `plan.py` 的 `FORBIDDEN_TASKS`，仍照实统计展示，
但 `blocked=true`、`call` 被替换成 `（禁止调用，仅统计）`——这份数据文件只回答「平时
跑得最多的是什么」，不回答「可以跑什么」，后者由 §5 / M10 的安全边界说了算。

### 7.7 JIT-7：高频速查表的运行时只读视图（source-only，不连设备）

> **JIT-6 是磁盘上的自解释数据，JIT-7 把它变成运行时内存里的只读视图。**
> JIT-6 的产物 `maa-alas/usage/frequent-tasks.json` 已经足够直观，但人和 agent 都
> 得「去读一个文件」：路径、字段名、排序规则都得自己记。JIT-7 给 MCP Server 加一个
> 只读工具 `maa_usage`，把这个文件经现有 `JsonCache` 加载一次后**常驻内存**，一次
> `tools/call` 就把「平时最常跑什么、怎么调」结构化地交回 agent——速查表本身不改、
> 不重写、`usage.py` 与产物格式都不动。

**走同一套 `JsonCache`**（与 graph 的 pages/edges/local 表完全一致的机制，§M11）：

- 读取路径 = 仓库根 / `maa-alas/usage/frequent-tasks.json`，用 dry-run 同款
  `find_repo_root()` 定位；加载器 `load_json_file`，调用 `cache_.get(path, ...)`。
  首次加载后常驻内存，命中直接返回缓存的 `mjson::Value`，**不重复读盘 / 解析**。
- **TTL 10 分钟**：每次入口 `sweep_cache()` 按 `(now - last_used) > ttl` 卸载；
  频繁调用会刷新 `last_used`，因此一直用就一直驻留，空闲超过 10 分钟才淘汰。
- **卸载**：`maa_cache {op:"clear"}` 触发 `cache_clear()` → `cache_.clear()` 连同图表
  一起清空；TTL `sweep_cache` 也会把它淘汰。`maa_cache {op:"stats"}` 的 `loaded`
  数组里能看到该文件绝对路径（`{path, age_ms}`），这就是「已进内存」的可观测证据。
- `maa_usage {refresh:true}` 只清这一个文件的缓存条目（`JsonCache::invalidate(path)`）
  再读，不动其它常驻表——区别于 `clear()` 的全量卸载。

**工具 `maa_usage`（30 号工具）参数**：

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `top` | `10` | 返回多少条高频任务，范围 `1..100`（超出会 clamp） |
| `filter` | `all` | `all`（entries + plans 都给）/ `task`（只给 entries）/ `plan`（只给 plans） |
| `include_blocked` | `true` | 是否包含 `blocked` 条目；即便为 `true`，blocked 条目的 `call` 仍被强制替换成 `（禁止调用，仅统计）`（防御性：磁盘文件被手改也不会漏出可调用命令） |
| `refresh` | `false` | 先 invalidate 该缓存条目再读盘 |

**返回字段**：`{ ok, path, age_ms, schema, source, safety, how_to_call, counting_rule,
entries, plans, truncated, blocked_hidden }`。`source`/`safety`/`how_to_call`/
`counting_rule`/`schema` 从文件头**原样透传**；`entries[]` = `{rank,id,kind,count,share,
purpose,call,compiled,blocked,blocked_reason}`，`plans[]` = `{id,title,steps,call}`；
`truncated` 表示高频条目是否被 `top` 截断，`blocked_hidden` 是 `include_blocked=false`
时被隐藏的 blocked 条数。文件缺失 / 解析失败 → `ok:false` + `hint: 先运行 python
maa-alas/usage.py 生成速查表`，**不是 RPC 错误**（不写 `err`，否则会被
`call_tool` 判成 `isError`）。

**边界（与 JIT-6 一致，只做展示）**：绝对只读——不写文件、不连设备、不触发任何设备
动作，`require_connected=false`（控制器离线也能用）。速查表**不参与** `maa_task` /
`maa_plan` 的任何执行决策，真正的闸门仍在 `plan.py` / `compile.py`；`blocked` 条目
只用于统计展示、`call` 永远不是可照抄的调用。纯逻辑拆分在
`include/maa_mcp/usage_view.hpp`（`parse_entries` / `parse_plans` / `select_top` /
`to_json`，设备无关、无文件 IO、无 clock），`build.ps1` 跑 `usage_view_test` 覆盖
解析、缺字段跳过、`select_top` 保序/截断/blocked 过滤、blocked `call` 替换。

### 7.8 JIT 常驻内存曲线（实测，mock 框架、无设备）

> 前面几个 JIT 都在回答「快了多少」，这一节回答「占了多少内存」。三个测量脚本都在
> `maa-mcp/tests/`：`jit_mem_curve.py`（按调用顺序）、`jit_json_mem_report.py`
> （按加载哪张表）、`jit_mem_sustained.py`（按轮次判有界性）。完整报告见
> `maa-mcp/tests/jit_mem_report.md`。

**磁盘侧**（会被读进内存的 JSON，合计 **1037 KB**，其中 `pipeline/` 48 个文件占
865.5 KB = 83%）：

| 表 | 字节 | 谁加载 |
| --- | --- | --- |
| `graph/edges.json` | 95,654 | `ensure_graph`（JsonCache） |
| `graph/pages.json` | 24,681 | `ensure_graph` |
| `local/nodes.json` | 4,694 | `ensure_graph` |
| `pipeline/*.json` × 48 | 886,300 | MaaFramework 资源包 + JIT-3 节点名集合 |
| `out/alas_nav_tasks_index.json` | 39,585 | JIT-1 |
| `usage/frequent-tasks.json` | 11,422 | JIT-6 产物 / JIT-7 常驻 |

**分段曲线**（RSS，mock 框架）：

```text
S0 空进程                     4500 KB
S1 + graph 三表               5808 KB   (+1308 KB)
S2 + pipeline 节点集合         6668 KB   (+860 KB)
S3 + 任务索引                  6640 KB   (-28 KB，噪声内)
S4 + usage 速查表              6784 KB   (+144 KB)
S6 maa_cache clear            5780 KB   (-980 KB)
```

baseline 4.4 MB → peak 6.6 MB，**增长 +2.2 MB（+50.8%）**；
**内存 / 磁盘比 ≈ 2.2x** —— 典型 JSON 解析开销（字符串 + `mjson::Value` 节点 +
map/set 索引 + 分配器碎片）。按绝对值排序：graph 表 1.3 MB（`edges.json` 是大头）
> pipeline 节点集合 0.86 MB > usage 0.14 MB > 任务索引 0.03 MB（噪声内）。

**持续负载有界性**（阈值：稳态后增长 ≤ 512 KB）：

| rounds | 稳态 | last | 增长 | clear 回落 |
| --- | --- | --- | --- | --- |
| 200 | 6736 KB | 6748 KB | **+12 KB** | -1056 KB |
| 600 | 6736 KB | 7148 KB | **+412 KB** | -1380 KB |
| 1500 | 6728 KB | 7008 KB | **+280 KB** | -1540 KB |

三次全 PASS，且增长不随轮数线性上升（600 轮 +412 KB、1500 轮 +280 KB）——
属分配器波动与 RSS 采样粒度，不是泄漏。缓存条目数本身有上限（任务数 / 页面对数 /
单个节点集合 / 单张速查表），曲线是「先涨后平」。

**结论**：全局 JSON 常驻约 **2.2 MB**，其中 graph 三表与 pipeline 节点集合是必须的
（每次导航 / 每次 `maa_task` 都要用），而 JIT-1 索引（0.03 MB）与 JIT-7 速查表
（0.14 MB）是可选加速、代价可忽略。`maa_cache clear` 可回收 1.0–1.5 MB，叠加
TTL 10 分钟空闲自动卸载，长期空转不会占住内存。

### 7.9 JIT-9：内存权威副本 + 退出时校验/修复（2026-11-18，source-only，不连设备）

> 动机（用户原话「全局加载到内存 -> 关闭时候校验并保存 安全一点」）：环境不可控，
> 磁盘上的 JSON 资源可能被别的进程/工具动过。JIT-1~7 已经把 graph 三表 / 任务索引 /
> usage 速查表懒加载进 `JsonCache` 常驻内存，但只缓存了**解析后的 `mjson::Value`**，
> 没有原始字节、也没有退出校验。JIT-9 在首次加载时多读一次文件把**原始字节**（`raw`）
> 存进内存权威副本，进程退出时把磁盘现状和这份副本比对，按判定修复。
>
> **安全边界（不可削弱）：只修复「损坏」和「丢失」，绝不覆盖「合法改写」。**
> 因为会话期间的合法来源也会改文件——`compile.py` 会在 `maa_cache` 命中期间重写
> `alas_nav_tasks.json` 与任务索引，`usage.py` 会重写速查表。如果退出时无条件把内存
> 副本写回，就会把刚编译好的新内容**回滚成旧内容 = 数据破坏**。

**四类判定与动作：**

| 磁盘状态 | 判定 `kind` | `action` | 动作 |
| --- | --- | --- | --- |
| 文件不存在 | `missing` | `restore` | `restore_on_exit=true` 时写回原始字节 |
| 存在但 JSON 解析失败 | `corrupt` | `restore` | `restore_on_exit=true` 时备份为 `<name>.corrupt.<epochms>` 后写回原始字节 |
| 存在、可解析、语义与内存副本不同 | `drifted` | `report` | **绝不覆盖**，只报告（合法改写或人为编辑） |
| 存在、可解析、语义相同（字节可不同，如空白差异） | `ok` | `none` | 无动作 |

- 语义比较用「同一 parser 解析后 `dump()` 比对」，不是逐字节比对：空白 / 格式差异
  判 `ok`，改了值才判 `drifted`。判定逻辑全部在 `include/maa_mcp/guard.hpp`（纯逻辑、
  无文件 IO、无 clock、无设备），`classify(exists, parse_ok, same_semantics)` 是唯一映射。
- `digest = sha256(raw)`，复用 `task_index.hpp::sha256_hex`（不另写 SHA）。
- 写回用 `entry.raw`（**原始字节，不是重新序列化**），避免格式 churn；写文件用二进制，
  `std::error_code` 全程失败只记录（`write_failed` / `backup_failed` 列表）、绝不抛异常、
  绝不写 stderr。备份失败不中断修复。
- 只有「真正从文件加载过」的条目（有非空 `raw`）才参与校验：JIT-1 的复合缓存键
  （`index_path|stamp|stamp`，不是文件路径）与「加载时缺失」的可选表 `raw` 为空，跳过。
  `invalidate` / `clear` / `sweep` 会连同 `raw` 一起丢弃。

**为什么 drifted 永不覆盖**：`restore_on_exit` 只影响 `missing` / `corrupt` 两类。
`drifted` 是「合法但不同」——可能是 `compile.py` 刚重写、也可能是人手动编辑，二者都
不该被旧的内存副本盖掉。代码里 `guard_save` 的写分支显式排除 `Ok` 与 `Drifted`。

**退出钩子行为**（`src/main.cpp`）：`while (getline(cin, line))` 结束后（EOF / stdin 关闭 /
`error`），若 `guard.verify_on_exit`（默认 **true**）则调 `guard_save(guard.restore_on_exit)`，
把一行摘要打到 **stderr**：

```text
[maa-mcp] guard: checked=N ok=N missing=N corrupt=N drifted=N restored=N
```

**stdout 绝不输出** guard 摘要（会污染 stdio JSON-RPC 协议）。`guard_save` 自身也不写
stdout/stderr。

**配置**（与 `recovery` 同级，缺省值就是下面这两个 true；不配也生效）：

```json
"guard": {
  "verify_on_exit": true,
  "restore_on_exit": true
}
```

**工具 `maa_guard`**（`require_connected=false`，不连设备，第 31 个工具）：

| 参数 | 说明 |
| --- | --- |
| `{op:"status"}` | 只读校验，返回 `guard_verify()` 结构，**不写盘** |
| `{op:"save",restore:false}` | 只报告不写（等同 status 的副作用版） |
| `{op:"save",restore:true}` | 按上表修复 `missing` / `corrupt`；`drifted` 永不写 |

返回 `{ok, checked, entries:[{path,digest,kind,action}], missing, corrupt, drifted,
restored, write_failed, backup_failed, backups}`。`ok` 是判定为 `ok` 的条目数
（`checked = ok + missing + corrupt + drifted`），`restored` 是实际写回数。

**纯逻辑单测**：`tests/guard_test.cpp`（`classify` 四种组合含 `exists+parse_ok+!same→Drifted`、
`backup_name` 形状、`report_json` 字段与 action 映射、digest 固定向量、`evaluate`），
`build.ps1` 自动编译运行。**device-free 幂等验收**：`python maa-mcp/tests/guard_check.py`
（mock 框架、离线：起 server → `maa_task dry_run` + `maa_usage` 装载 → status 全 ok →
corrupt / drifted / missing 三场景 → 结尾断言所有仓库文件 sha256 回到初始值，连跑两次幂等，
退出码 0/1/2）。运维处置见 `docs/operator-guide.md`「资源被外部改动怎么办」。

### 7.10 M31：安全清单从硬编码改为可配置（source-only，不连设备）

> 动机（用户原话）：「不要硬编码，这种东西应该是可配置的，开始时只需让用户说明哪里不用动 /
> 网上综合的信息一般哪里不能动，然后直接作用于 json 的 disable 并注释（方便以后可能改动），
> 这样逻辑非常清晰」。
>
> 旧实现把「哪些不能动」散在三个 Python 文件的元组里：`plan.py` 的
> `FORBIDDEN_TOKENS` / `FORBIDDEN_PAGES` / `FORBIDDEN_TASKS`、`task_lint.py` 的
> `FORBIDDEN_TOKENS` / `FORBIDDEN_TASKS`，`usage.py` 再从 `plan.py` import 来做 blocked 判定。
> 改一条规则要翻源码、改完还得保证几份副本一致，而且「为什么禁」没有任何地方记录。

**唯一真相**：`maa-alas/config/safety.json`（schema=1）。四类条目 `tokens` / `pages` /
`tasks`，每条带 `value` / `disabled` / `why` / `source` / `since`；文件头有
`_README` / `_semantics` / `_how_to_change` 三个注释字段（JSON 不支持 `//`，故用字段级注释）。
初始内容等价于旧硬编码（`purchase` / `buy` / `mail`、`page_mail`、`TASK_MAIL_CLAIM_ALL`
全 `disabled=true`），**行为零变化**。`why` 必填非空，会带进各模块的报错与 blocked_reason。

**四个接入点**：

| 模块 | 改动 | 行为变化 |
| --- | --- | --- |
| `plan.py` | 删三个 `FORBIDDEN_*` 常量，改读 `Safety`；`_has_forbidden` / `_node_has_forbidden` 命中后返回 `(kind, value, why)` | 判定集合不变；错误信息多带一句「（原因：why）」 |
| `task_lint.py` | 删两份常量，改读 `Safety`；blocked 行打印 `why` | blocked 集合不变（仍 `blocked 1`）；输出多带原因 |
| `compile.py` | **补上原本缺失的安全检查**：过 evidence 闸门后再过 `Safety`，命中则跳过、绝不写进 `alas_nav_tasks.json`，并打印原因 | 重构前靠 evidence + `status` 间接挡住邮件任务，这里是显式硬闸门；当前编译数不变 |
| `usage.py` | 不再 import `plan.py` 的常量，blocked 判定读 `Safety`；`blocked_reason` 用条目的 `why` | blocked 集合不变；文案从「命中 FORBIDDEN_TASKS（精确禁止项）」变成配置里的 why |

**加载器 / CLI**：`maa-alas/safety.py` 提供 `load(path=None) -> Safety`
（`tokens` / `pages` / `tasks` 只返回 disabled=true 的 value 集合，`reason_of`、
`all_entries`、`hit` / `first_hit` 带 why），以及 `list [--json]` /
`disable --token|--page|--task X --why ...` / `enable ... --why ...` 三个子命令。
写盘确定性：`ensure_ascii=False`、`indent=2`、末尾换行、顶层键顺序固定；重复 disable
更新 why 而不新增重复项，enable 只翻 `disabled=false` 并保留条目历史；手加的 `_note`
等字段不会丢。五个工具（plan / task_lint / compile / usage / safety）都用
`Path(__file__).parent` 做模块搜索路径，从仓库根或 `maa-alas/` 目录启动均可。

**fail-closed 方向**：文件缺失 / schema≠1 / JSON 解析失败 / 条目缺 `value` → 抛 `SafetyError`，
绝不静默变成「没有限制」。这是安全边界，方向必须偏向拦——宁可命令失败让人来修清单，
也不能让禁区任务因为配置损坏而溜进编译产物。

**流程**：用户说不许动什么 → 一条 `safety.py disable --<kind> X --why '...'`（含来源 / 动机）
→ 立即作用于四个模块的判定。与 P1「AI 只产证据不产规则」一致：安全清单是人给出的边界
约束，不是 AI 从 trace 归纳出来的规则，编译器只是执行它。

**验证**（device-free）：`python -m py_compile` 五个模块 + 单测；
`python maa-alas/tests/test_safety.py`（fail-closed / 幂等 / 注释保留 / 确定性 / 端到端）；
`task_lint.py` 仍 `proposals 37 / 通过 36 / 失败 0 / blocked 1`；
`compile.py --check` 退出 0 且编译数仍 33；`usage.py --check` 退出 0 且
`TASK_MAIL_CLAIM_ALL.blocked_reason` 为配置里的 why；`test_cli_e2e.py` 6 tests OK。

### 8.1 PORT-A/B/C：常用路径的 C++ 端口（2026-11-19）

> 原则：**不常用的留 Python 当工具，常用的必须 C++**。判断标准是「每次都要跑」。
> 三个 CLI 都是「人 / CI / agent 直接调」的常用入口，不需要起 MCP 会话，所以各自
> 独立成 exe，而不是并进主 server（省内存、好调试、坏了不影响 `maa_mcp_server.exe`）。
> **写盘产物仍由 Python 生成**（proposals / pages / edges / labels / usage 表都是
> 数据文件，不是热路径）；C++ 这边是只读视图 + 一致性自检。

| 端口 | 命令 | 替代的 Python | 性质 |
| --- | --- | --- | --- |
| PORT-A | `maa_safety list/check/lint` | `safety.py`、`task_lint.py` | 纯读，输出 blocked 判定 |
| PORT-B | `maa_report coverage/usage/surface` | `coverage.py`、`usage.py --json`、`cli.py status` | 纯读，附 `--compare` |
| PORT-C | `maa_status panel/sync-local` | `project_status.py`、`sync_local.py` | panel 纯读；sync-local 只写图片 |

**一致性验收（这是我加的硬门槛，不是「代码搬完了」就算过）**

每个端口都自带 `--compare`：C++ 算完后调起对应 Python 脚本，把两边结果做语义比对
（集合相等，不比字节），输出 `match=true/false` 与差异明细。另外两个 `port_parity_*.py`
从产物侧独立复核。

实测（2026-11-19）：

```text
maa_safety check        → ok, entries: 5, warnings: 0
port_parity_safety.py   → PASS（5 条语义一致：kind/value/disabled/why）
maa_report coverage --compare → missing_task cpp=9 py=9 / unreachable 9/9 / compiled 33/33  match=true
maa_report usage --compare    → entries cpp=10 py=10 / blocked_match=true            match=true
port_parity_report.py         → PASS
maa_status panel --compare    → proposals 37/37, compiled 33/33, labels 113/113,
                                sha256 完全相同                                       match=true
```

**清掉的硬编码**：`plan_schema.hpp` 里原本写死 `("purchase","buy","mail")` /
`page_mail` / `TASK_MAIL_CLAIM_ALL`，现在改为读 `safety_policy.hpp` + `config/safety.json`，
与 Python 侧同源。`safety_policy.hpp` 的 `defaults_for_tests()` 只给单测用，
生产必须读配置文件（fail-closed：文件缺失 / schema≠1 / `disabled=true` 但 `why` 为空
一律报错，绝不退化成「没有限制」）。

**PORT-C 的一个真 bug（已修，值得记下来）**

它最初把 `local/nodes.json` 原样写成 `pipeline/alas_nav_local.json`。实测后果：

```text
该文件存在  → validate_maa: load_all_json failed  status=4000  loaded=0   ← 整个资源包加载失败
删掉它      → status=3000  loaded=1  nodes=2116                          ← 恢复
补上 recognition/action 字段 → key already exists [PAGE_page_exercise_prepare]  ← 换一种失败
```

根因：`local/nodes.json` 的键是**已由 ALAS pipeline 定义过的节点名**，MaaFramework
不允许同名节点跨文件重复定义。所以「把覆盖项写成另一个 pipeline 文件」这条路根本
不成立。正确做法（与 `sync_local.py` 一致）：**只复制图片到 `out/image/local/`**，
覆盖在运行时由 MCP 读 `local/nodes.json` 后以 `pipeline_override` 注入
（`progressive.cpp::probe_node`）。

教训：`--compare` 只能证明数字对得上，证明不了「产物不破坏 bundle」。这类问题只能靠
`validate_maa.exe <MaaFramework.dll> tools/alas2maa/out`（必须 `status=3000 loaded=1`）
抓出来，所以验收清单里把它列为必跑项。

### 8.2 P1：手动操作输入原语（2026-11-20）

> 目标不是"多几个工具"，而是把「裸转发 + 静默默认」换成「显式校验 + 可观测」。
> 之前 `maa_swipe` 漏传 duration 会替你滑 500ms、`maa_key` 漏传 keycode 会按 0——
> 调用方以为自己传对了，程序执行了别的事。

**绑定层（之前完全缺失）**

| 符号 | 之前 | 现在 |
| --- | --- | --- |
| `MaaControllerSetOption` | 0 处绑定（`MaaDef.h:225/230/236` 定义了却设不了） | `MAA_API_FN` + `MAA_RESOLVE` + `Session::set_option` |
| `PostTouchDown/Move/Up` | 0 处绑定 | 已绑定，`long_press`/`drag` 用 |
| `PostScroll` | 只有 `MAA_API_FN`/`MAA_RESOLVE`，无 wrapper（死符号） | `Session::scroll` |

**长按为什么不用 swipe**

`PostSwipe` 走 `handle_swipe`，会在 duration 内**插值出多个 move 事件**；真机上等价于
「原地小幅度划动」，不是按住不动。所以 `Session::long_press` 只用
`TouchDown → sleep(ms) → TouchUp`，与 ALAS `down().wait().up()`
（`alas/module/device/method/maatouch.py:349`）一致。`input_primitives_test` 里的
**「long_press issues ZERO touch_move」** 就是钉死这一点的断言。

**截图缩放目标显式化（选 方案 a）**

连接后设 `MaaCtrlOption_ScreenshotTargetShortSide = 720`，再用
`MaaControllerGetResolution` 读 raw 尺寸，断言「短边==720 且宽高比与原图一致」，
结果写进 `maa_connect` 与 `status` 的 `screenshot_target`：

```json
{"mode":"short_side_720","short_side":720,
 "raw":{"width":1920,"height":1080},"target":{"width":1280,"height":720},
 "aspect_ok":true}
```

**不硬编码 1280**：1280×720 只是 16:9 下的结果。2400×1080 设备上短边 720 会得到
1600×720，此时断言仍然成立（宽高比一致），而写死 1280 会误报。
也**不用 `ScreenshotUseRawSize`**：截图会随设备变尺寸，ALAS 模板（按 1280×720 标定）
在所有非 1080p 设备上都会错位。

**工具签名**

| 工具 | 参数 | 返回 |
| --- | --- | --- |
| `maa_click` | `x,y` 必填 | `{clicked,x,y,elapsed_ms}` |
| `maa_long_press` | `x,y,long_press_ms`（1..10000） | `{pressed,x,y,long_press_ms,elapsed_ms}` |
| `maa_scroll` | `dx,dy` 必填（可负） | `{scrolled,dx,dy,elapsed_ms}` |
| `maa_drag` | `x1,y1,x2,y2`、`steps` 1..500、`ms` 0..10000 | `{dragged,from_x,from_y,to_x,to_y,steps,ms,elapsed_ms}` |
| `maa_swipe` | 五参全必填，`duration` 1..60000 | `{swiped,from_x,from_y,to_x,to_y,duration_ms,elapsed_ms}` |
| `maa_key` | `keycode` 必填（>=1） | `{pressed,keycode,elapsed_ms}` |
| `maa_input_text` | `text` 必填非空 | `{input,length,elapsed_ms}` |

缺参 / 越界一律 `isError`。**长按超上限选择拒绝而不是 clamp**：clamp 会掩盖单位错误
（比如把秒当毫秒传，1000 倍），拒绝才能让调用方发现。

**验收**：`build.ps1` 全绿（18 个 C++ 测试，新增 `session_set_option_test`、
`input_primitives_test`）；`input_tools_check.py` 7 条缺参 → isError 全部成立；
`dry_run_check 33/33`；`guard_check` PASS。

**真机未验证项（只能在模拟器/手机上确认）**

1. 1000ms 的 down/up 在真实 Android 上被识别为长按而非 fling（不同 launcher 阈值可能不同）
2. MuMu 的注入通道在 down 与 up 之间是否真的保持手指静止
3. `PostScroll` 方向语义（Windows 滚轮 vs Android 手势）需在真机对照
4. `maa_drag` 的 steps/ms 组合能否稳定触发游戏内的拖拽（而非点击）
5. `screenshot_target` 在非 16:9 设备（如 2400×1080）上的实测值

## 8. 目录结构

```text
maa-alas/                    # 新增，与 maa-mcp / tools 平级
├── graph/                   # L1
│   ├── pages.json
│   ├── edges.json
│   └── failed_clicks/       # 识别/落点失败的现场截图（证据，不是规则）
├── eval/                    # 离线分类评估的标注集
│   ├── labels.jsonl
│   ├── labels_captured.jsonl
│   └── images/*.png         # capture_labels.py 采的样本
├── local/                   # 学到的模板覆盖层
│   ├── image/*.png          # 从真机截图裁的模板
│   └── nodes.json           # 节点名/PAGE_* -> template/roi/target/threshold
├── episodes/                # L0，gitignore
├── tasks/proposals/*.json   # 任务提议（含被阻塞保留的 TASK_MAIL_CLAIM_ALL）
├── tests/test_compile_tasks.py
├── paths.py                 # EPISODE_ROOTS / default_episode_roots()
├── induct.py                # L0 → L1（从 trace 归纳，与 import_pages 二选一）
├── induct_tasks.py          # L0 → tasks/proposals 的 evidence
├── import_pages.py          # page.py → L1（静态导入 + trace 补边）
├── sync_local.py            # local/ -> 资源包 out/image/local
├── capture_labels.py        # 真机采标注样本
├── eval_classify.py         # 标注集 -> 分类准确率
└── compile.py               # L1 → L2（edges + tasks）
```

```powershell
cd maa-alas
python import_pages.py --check        # 只诊断静态导入结果（不写盘）
python import_pages.py                # page.py + 三处 episodes/ -> graph/pages.json + edges.json
python sync_local.py                  # local/ 模板 -> out/image/local，并校验引用
python ../tools/alas2maa/build_classify.py   # pages.json + bundle + local/ -> PAGE_CLASSIFY
python induct_tasks.py                # episode summary -> proposal evidence（必须在 compile 之前）
python compile.py                     # L1 -> NAV_* + TASK_*（alas_nav_edges.json + alas_nav_tasks.json）
python ../maa-mcp/tests/task_check.py run TASK_EXERCISE_PREPARE 10   # 真机验收
```

`induct.py` 与 `import_pages.py` **写同一对 `graph/*.json`，二选一**：`induct.py` 只从 trace
归纳，跑完不要再跑 `import_pages.py`（后者会用 page.py 的广度覆盖它）。日常只跑
`import_pages.py`；`python induct.py --dry-run` 仅用来看 trace 统计。三个脚本的 episode 根
统一由 `maa-alas/paths.py` 的 `EPISODE_ROOTS` 提供（仓库根 `episodes/`、`maa-alas/episodes/`、
`maa-mcp/episodes/`），也可用 `--episodes <dir>` 显式指定，避免同一操作算出不同 evidence。

**任务层命令补充**（M4）：`compile.py --tasks <dir>` 可指向别的提议目录；
`--check` 同时校验边与任务且不写盘；`induct_tasks.py --dry-run` 只打印证据不写回。
`import_pages.py --check` 目前只诊断、不保证退出码（有 missing/unresolved 仍返回 0）。

`import_pages.py` 负责页面与边的**广度**（声明顺序 / 别名 / 状态），`build_classify.py`
只做纯数据拼装（静态页的 check 模板早就在 bundle 里，trace 页的 `PAGE_*` check 由
`local/nodes.json` 显式给出），`compile.py` 只认 `declared` / `mechanized`。
三者都确定性输出，可随时从 `page.py` + `episodes/` + `local/` 重建。

**`local/` 是“学到的模板”覆盖层。** ALAS 的模板过时（按钮文字改了、英文排版从横变竖、
卡片立绘换了期）时，不去改 ALAS 源资产，而是：

1. 从 `graph/failed_clicks/` 或真机截图里裁一块稳定的图，放 `local/image/*.png`；
2. 在 `local/nodes.json` 里按**节点名**覆盖 `template` / `roi` / `target` / `threshold`；
   trace 补出的页（如 `page_exercise_prepare`）的 `check_element` 是 `PAGE_*` 分类器节点名，
   也在这里按同名 `PAGE_*` 键登记模板/roi/threshold——`build_classify.py` 从这份文件
   解析，不再复用上一版 `alas_nav_classify.json`；
3. `python sync_local.py` 把图片复制到资源包 `out/image/local/`，`maa_click_node` 运行时
   优先用这份覆盖；
4. 页面分类用的 check 模板在 `build_classify.py` 的 `CHECK_OVERRIDES` 里按**页名**覆盖。

`convert.py --clean` 默认只清 `out/` 下由转换器生成的 `pipeline/`、`image/`、`report.json`、
`assets.src.json`（且要求 `--out` 是项目内名为 `out` 的目录；`--force` 才整目录删除）。
重转后跑一次 `sync_local.py` + `build_classify.py` 就恢复：分类器只依赖 `pages.json` +
bundle + `local/`，与旧分类器无关。
覆盖项只认节点名/页名，所以 L1/L2 的边与节点名不变，不违反“图只由编译器写”的边界。

已补的覆盖（2026-11-13，均来自 failed_clicks 真机截图）：

| 节点 / 页 | 新模板 | 原因 |
| --- | --- | --- |
| `ALAS_UI_WHITE_MAIN_GOTO_EVENT_LIST_WHITE` | `local/event_list.png` | 原模板是活动卡立绘，换期就失效；改用稳定的“活动汇总”标签 |
| `ALAS_UI_ACADEMY_GOTO_GAME_ROOM` | `local/game_room.png` | 原 target 在屋顶，点不动；改点建筑主体 |
| `ALAS_UI_CAMPAIGN_MENU_GOTO_DAILY` | `local/daily.png` | 按钮文字从“每日任务”改成“每日挑战” |
| `ALAS_UI_REWARD_GOTO_TACTICAL` | `local/tactical.png` | “前往”配色/字号变了，旧模板最高 0.632 |
| `ALAS_UI_DORMMENU_GOTO_PRIVATE_QUARTERS` | `local/dorm_private_quarters.png` | 原模板是横排 `PRIVATE QUARTERS`，游戏里是竖排 |
| `page_private_quarters`（check） | `local/private_quarters.png` | 原 check 不匹配“选择宿舍”标题，整页判 None |
| `page_battle_pass`（check） | `local/battle_pass.png` | 原 check 是底部“奖励”图标，页面变暗/过渡时分数归零；改用顶部“世界巡游”标题 |
| `PAGE_page_exercise_prepare`（trace 页 check） | `alas/exercise/EXERCISE_PREPARATION.png` | `page_exercise_prepare` 只由 trace 补出，`check_element` 是分类器节点名；在 `local/nodes.json` 显式登记，避免 `convert --clean` 后无法重建 |

`import_pages.py` 会**整体覆盖** `graph/pages.json` / `graph/edges.json`：它从 `page.py` 与
trace 重新构建，不读旧 graph 文件，所以后跑的一方决定结果。当前顺序：`import_pages.py`
负责广度并从 trace 补边，`induct.py` 不再单独跑（它只认识 trace 里出现过的边）。

`induct.py` 只读 episode，不读 `out/pipeline`（唯一例外是取 `PAGE_CLASSIFY.next` 的顺序当 `priority`），
所以删掉 `graph/` 随时能重建。

`episodes/` 不进版本库（体积），只保留 `graph/` 与 `tasks/`。刻意为之：**证据可以丢，事实不能丢**。

## 9. 路线图

每阶段有可验证的退出条件，不满足不进下一阶段。

### M0：采集（已完成 2026-11-12）

落地情况：

- `maa_page` / `maa_click_node` / `maa_trace` 已注册，实现见 `maa-mcp/src/progressive.cpp`；
- `PAGE_CLASSIFY` 由 `tools/alas2maa/build_classify.py` 生成，当前 7 页：
  `page_main_white` / `page_main` / `page_fleet` / `page_campaign_menu` / `page_campaign` / `page_exercise` / `page_exercise_prepare`；
- 真实框架加载 `out/` 通过，2027 节点（2018 + 9 分类器）；
- 首个任务改为**演习**（不下单、不涉经济），链路
  `page_main_white → page_campaign_menu → page_exercise → page_exercise_prepare`，
  实测语料 6 个 episode / 24 步 / 4 条边全部单义：

| before | node | after | 次数 |
| --- | --- | --- | --- |
| `page_main_white` | `ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE` | `page_campaign_menu` | 6 |
| `page_campaign_menu` | `ALAS_UI_CAMPAIGN_MENU_GOTO_EXERCISE` | `page_exercise` | 6 |
| `page_exercise` | `ALAS_EXERCISE_NEW_OPPONENT` | `page_exercise` | 6 |
| `page_exercise` | `ALAS_EXERCISE_OPPONENT_0_0` | `page_exercise_prepare` | 6 |

退出条件核验（2026-11-12）：24 步 `ok:true`；`before.page` / `after.page` 无 `null`；
分类得分 0.892 ~ 0.996；每步均有 `shot_before` 与 `shot`。

与设计的偏差：

- 截图暂存 PNG（JPEG 编码未接入），单步约 1 MB，M1 前需换成 q75 或只留命中框；
- `page_main_white` 排在 `page_main` **之前**（白色 UI 按钮是新 UI 独有，旧 UI 不会误命中），与 4.2 节的描述相反，以代码为准；
- `DirectHit` 节点无识别框，`maa_click_node` 回退取节点定义的 `action.param.target` 作为点击框
  （`MaaResourceGetNodeData` 返回的是归一化后的节点，`target` 在 `action.param` 下，不在顶层）；
  两者都取不到时**报错不点**，绝不在 (0,0) 落点；
- `box_vs_target`（识别框中心 − 标称 target 中心）是可选字段：`DirectHit` 步没有识别框，不写该字段。
  它是逐节点的结构偏移，不是运行时漂移；真正的漂移由 L1 比较同一节点历次 `action.box` 得出。

### M1：归纳（已完成 2026-11-12）

- `maa-alas/induct.py` 已落地：读 `episodes/*/trace.jsonl`，生成 `graph/pages.json` + `graph/edges.json`；
- 纯统计、无第三方依赖、`--dry-run` 只打印不落盘。

实现口径（与 4.1 的字段对照后确定）：

| 项 | 口径 |
| --- | --- |
| `evidence.support` | **按 episode 去重**的落点数，同一 episode 内同一 `(from, button, to)` 只计 1 |
| `evidence.contradict` | `ok:false` 的 episode 数（该边点了却没到期望页） |
| `evidence.dist` | 每个落点各自由几个 episode 支撑，`len(dist) > 1` 即 `ambiguous` |
| `evidence.episodes` | 支撑该边的 episode 名单，出问题直接回到 L0 翻截图 |
| `mech.runs` / `mech.fails` | 执行**步数**（含失败），与 evidence 的 episode 计数不是一回事 |
| `mech.drift.dx/dy` | 同一节点历次 `action.box` 中心的**最大偏离均值**（离散度），不是与 `target` 的差 |
| `status` | `contradict=0 且 support≥5` → mechanized；`≥3` → confirmed；否则 observed |

退出条件核验：

- 同一份 trace 连跑两次，`pages.json` / `edges.json` 的 SHA256 完全一致；
- 已有 4 条单义边（support=6）表达完整，未新增字段；
- 用合成 episode 补测了三条 L0 里一次都没出现过的分支：歧义（同一按钮落两个页 → `ambiguous:true`、`dist` 分开计数）、失败（`ok:false` → `contradict:1`，`support` 达标也压回 `observed`）、页面未识别（`after.page=null` → 跳过并列出，不进边统计）。

**已知局限**：当前 4 条边全部 `mechanized`，但它们的 `evidence.episodes` 是同一批 6 个 episode——
一条链路重复 6 次，不是 6 种场景。`induct.py` 检测到这种「所有边同源」会在 stdout 打提示。
`status` 只是下界，真正的晋升闸门在 `compile.py`，它要看到失败样本才能确认 `contradict` 的可信度。

> 全项目最关键的检查点。schema 错了现在改是零成本，等 52 页全转完再改就是重做。

### M2：单点编译（已完成 2026-11-12）

落地情况：

- `maa-alas/compile.py`：只编译 `status=mechanized` 的边，产出
  `tools/alas2maa/out/pipeline/alas_nav_edges.json`；
- `maa_goto`（`maa-mcp/src/progressive.cpp`）：读 `graph/edges.json`，BFS 找最短路，逐段调 `click_node`；
- 验收脚本 `maa-mcp/tests/goto_check.py`（真机 stdio 驱动）与 `tests/degrade_check.py`（降级验证）。

`compile.py` 的五条断言，任一失败即退出码非 0：

1. `mechanized` 边的 `button` 必须能在 bundle 里找到节点，缺一个就整体报错（不静默跳过）；
2. `ambiguous:true` 的边只生成 `NAV_CLICK_<button>` + `ROUTE_AFTER_<button>`，**不得**出现 `NAV_STEP_<from>_to_<单页>`；
3. `PAGE_CLASSIFY.next` 末尾必须是 `PAGE_UNKNOWN`，否则导航后无法确认落点；
4. 节点名全局唯一——同一 `from` 有两个按钮通向同一 `to` 会撞名，此时报错要求人工处理，不自动加后缀；
5. 同样输入连续编译两次，序列化结果必须字节一致。

`maa_goto` 的判定口径：

| 场景 | 处理 |
| --- | --- |
| 单义边 | `click_node` 带 `expect_page`，落点必须等于它 |
| 歧义边 | 不带 `expect_page`，点完重判落点，只要落在该边 `to` 集合内即算过 |
| 自环边（`from == to`） | BFS 阶段跳过——「换对手」这类页内动作不是路径段 |
| 边状态非 `mechanized` | 加载图时直接丢弃，机械路径不会踩 `confirmed` / `observed` 的边 |
| 某段 `click_node` 返回失败 | 记为该段失败并降级，**不**把整次导航变成 RPC 错误 |
| 连续失败 2 次 | 返回 `degraded:true`，附 `failed_edge` 与提示，交回 AI |

降级不写回 L1：失败步已经由 `click_node` 写进 `trace.jsonl`，重跑 `induct.py` 会把
`evidence.contradict` 补上，`status` 自然退档。这样 L1 始终只有一个写入者。

退出条件核验（2026-11-12 真机，MuMu 实例 0）：

| 项 | 结果 |
| --- | --- |
| 机械路径连续 5 次 | `passed 5/5`，每次 `start=page_main_white → page_exercise_prepare`，3 步全 `ok`，`degraded:false` |
| 换错模板后失败 | `ALAS_UI_CAMPAIGN_MENU_GOTO_EXERCISE` 模板指向不存在的图，第 1 次 `ok:false` / `degraded:false`，第 2 次 `degraded:true` |
| 模板恢复后自愈 | 恢复原图后同一个 `maa_goto` 重新 3 步走通，`degraded` 计数清零 |

`compile.py` 两次编译 SHA256 一致；产物 4 个导航节点（3 条非自环边 + 1 条自环边也编译，但 BFS 不用它）。

一个真机踩到的坑：降级测试第一次跑时，`healed` 段在**与被改边无关的第一步**上失败——点击后 8 秒内没判出任何页面，
即 `page_after` 为空而非「判成别的页」。重跑一次即通过，属于点击落点偶发偏移导致的过渡态，不是降级逻辑的问题。
因此 `degraded` 只应作为「该边该检查了」的信号，不能当作「该边一定坏了」。

**M2 的边界**：机械路径只覆盖 `mechanized` 的边，图里 4 条边全是单义边，
所以「歧义边落点重判」这条代码路径**在真机上从未被走到过**——它只在合成数据里验证过逻辑。
真正的歧义验证要等 M3 把 `CAMPAIGN_MENU_GOTO_EVENT` 这类边采出来之后。

### M3：全量图（已完成 2026-11-13）

已落地 `maa-alas/import_pages.py`：**静态解析** `alas/module/ui/page.py`，不执行 Python，
也就不需要装 ALAS 那套 numpy 1.16 / mxnet 依赖。

口径：

| 项 | 做法 |
| --- | --- |
| 解析方式 | `ast.parse`，只认 `page_x = Page(CHECK)` 与 `page_x.link(button=..., destination=...)` |
| 注释掉的页 | AST 天然跳过，不需要额外过滤 |
| 按钮变量 → 节点名 | 显式 `import` 的变量按来源模块加前缀（`DOCK_CHECK` → `ALAS_RETIRE_DOCK_CHECK`），其余先试 `ALAS_UI_` / `ALAS_UI_WHITE_`，再退回后缀唯一匹配 |
| 歧义边 | 按 `(from, button)` 聚合 `to` 集合，`len > 1` 即 `ambiguous:true` |
| 状态 | 静态边标 `declared`；trace 归纳出的边沿用其 `status` 与 `evidence` |
| trace 补边 | `page.py` 只声明页面跳转，页内交互（如演习页点对手头像进准备页）它不管，这类边由 `induct` 从 `episodes/` 归纳后合并进来 |

实测产物：**54 页 / 123 边 / 2 条歧义边**（文档原先估计 52 页 95 边，实际多出来的部分
是同一按钮通向多页的聚合结果 + `page_unknown` 兜底页 + `page_exercise_prepare` 这类 trace 页）。
其中 `page.py` 直接给出 121 条，trace 补 2 条。`compile.py` 编译出 125 个节点
（121 个 `NAV_STEP_*` + 4 个歧义节点），两次编译 SHA256 一致。

**`page_exercise_prepare` 是个教训。** 它在 ALAS 里根本不是一个 `Page`，
`EXERCISE_PREPARATION` 只是 `module/exercise/assets.py` 里的一个按钮，`ui.py` 拿它做误点检测。
换句话说 M2 验证过的那条边是 M0 采集时自己命名的，`page.py` 里没有。纯静态导入会把它丢掉，
所以 `import_pages.py` 必须同时读 trace——**两边不是二选一，是互补**。

同理，`page_channel` 和 `page_rpg_city` 在 `page.py` 里**只有出边没有入边**，
是从主界面 BFS 不到的过渡页。所以静态图的可达集是 51/54，不是 54，这不是转换遗漏。

证据不再从上一版 `edges.json` 继承，而是每次从 `episodes/` 重新归纳。这样 L1 永远可以由
`page.py` + `episodes/` 两个源重建，不存在「产物里带着来历不明的旧数字」。

两条歧义边是真实存在的，不是解析噪声：

```text
page_campaign        ALAS_UI_CAMPAIGN_GOTO_EVENT      -> event, sp
page_campaign_menu   ALAS_UI_CAMPAIGN_MENU_GOTO_EVENT -> coalition, event, hospital, raid, rpg_stage, sp
```

它们是「活动入口，实际进哪个活动取决于当前活动」，ALAS 自己也是靠 `EVENT_CHECK` 之类的
动态判定处理，静态图只能记成多目标。

真机验证（2026-11-12，MuMu 实例 0）：

| 路径 | 结果 |
| --- | --- |
| `page_main_white → page_fleet` | 1 步 ok，走的是新导入的 `ALAS_UI_WHITE_MAIN_GOTO_FLEET_WHITE` |
| `page_main_white → page_campaign` | 2 步 ok，中间段 `ALAS_UI_CAMPAIGN_MENU_GOTO_CAMPAIGN` 是全新静态边 |

**分类器已扩到 53 页，且不需要采样本。** `tools/alas2maa/build_classify.py` 改成读
`maa-alas/graph/pages.json`：每页的 check 元素早在转 ALAS 时就把模板写进 bundle 了，
所以这是纯数据拼装，一张新图都不用截。探测顺序用 `pages.json` 的 `priority`
（分类链里的页按链序，其余按声明顺序），保证具体页排在通用页前面。
trace 补出来的页（`check_element` 记的是 `PAGE_*`）直接复用旧分类器的模板。

这一步顺带解掉了两个遗留问题：`ROUTE_AFTER_*` 的 6 个活动目标页现在都有 `PAGE_*` 节点了，
歧义边不再是「点了但判不出落点」；`compile.py` 的 unclassified 提示也从 46 页降到 0。

**性能：1.5 s → 53 ms，`< 300 ms` 已满足。** 2026-11-13 拆解了 `maa_page` 的耗时并做了
三处修正：

1. `build_classify.py` 生成的 `PAGE_CLASSIFY` / `PAGE_*` 不再使用 Maa 默认的
   `pre_delay=200 / post_delay=200`，稳定性交给调用方的 `settle_ms` 与轮询；
2. 未录制时 `maa_page` / `maa_click_node` 不再额外截一张只用于 trace 的图
   （原来一次分类要截两次图，约 350 ms）；
3. 启用 MuMu 的 EmulatorExtras 截图通道。

| 阶段 | 53 页 `maa_page` 中位数 |
| --- | --- |
| 优化前 | 1512 ms |
| 去掉节点前后延迟 | 743 ms |
| 再去掉重复截图 | 354~374 ms |
| 启用 MuMu EmulatorExtras | **53 ms**（预热后 `bench` 32 ms） |

**EmulatorExtras 之前“连接失败”不是 v5 不支持，而是没配 `extras.mumu.path`。**
MuMu 目录里确实有 `nx_main/sdk/external_renderer_ipc.dll`，Maa 的 `MuMuPlayerExtras`
会加载它；但只有控制器 config 里给了 `extras.mumu.enable/path/index` 才会启用。现在
`maa_connect` 会从已有的 `MuMuManager.exe` 路径反推安装根目录并自动填进去
（`mumu_root_from_manager`），用户不用手写配置：

```json
{"extras": {"mumu": {"enable": true, "path": "F:/app/game/mumu/MuMuPlayer", "index": 0}}}
```

启用后实测：`maa_screenshot` 51 ms、`maa_page` 53 ms、单模板 `maa_recognize` 28 ms。
之前对比过的慢通道（RawWithGzip 377 ms、Encode 722 ms）只在 extras 不可用时才会退回。

**分类准确率的可重复评估。** 新增 `maa-alas/eval_classify.py`：读
`alas_nav_classify.json` 的链序、roi、阈值、模板，用与 Maa 相同的
`cv2.matchTemplate + TM_CCOEFF_NORMED` 离线跑标注集：

```powershell
python maa-alas/eval_classify.py --labels maa-alas/eval/labels.jsonl --verbose
```

首批 17 张人工标注截图（来自 failed_clicks，覆盖 mail / island / shipyard / academy /
campaign / dormmenu / reward / campaign_menu / main_white / island_phone / private_quarters）：
**17/17 = 100%**。其中三张是修复前的真实错误，现在已纠正：

- `shipyard`：旧分类器判成 `page_dock`，现在是 `page_shipyard`（0.985）；
- `mail`：旧分类器 `page=None`，模板最高只有 0.747，现在给 `page_mail` 单独设 0.70
  阈值后命中（标题“邮箱”只在邮件页出现，放宽是安全的）；
- `private_quarters`：旧分类器 `page=None`，用 `local/private_quarters.png`（“选择宿舍”
  标题）替换 check 后命中 1.0。

这不是退出条件里的 100 张样本，只是把“失败现场”变成了可回归的标注集。

**回归语料：`maa-alas/capture_labels.py`。** 对可达页面做多轮机械导航，每轮到达后
再分类一次确认页面稳定（避免截到入场动画），然后存**无损 PNG**；标签就是导航目标，
别名页记代表页（`page_munitions` / `page_supply_pack` → `page_shop`）。3 轮共 **102 张**，
覆盖 34 个落点（32 个精确页 + 2 个别名页的重复落点）。

```powershell
python maa-alas/capture_labels.py --rounds 3
python maa-alas/eval_classify.py --labels maa-alas/eval/labels_captured.jsonl
# accuracy 102/102 = 100.0%
python maa-alas/eval_classify.py --labels maa-alas/eval/labels.jsonl
# accuracy 17/17 = 100.0%
python maa-alas/eval_classify.py --labels maa-alas/eval/labels_all.jsonl --verbose
# accuracy 113/113 = 100.0%（合并去重后的规范集）
```

合并去重后的规范集是 `maa-alas/eval/labels_all.jsonl`：**113 张唯一图，113/113 = 100%**。
原始 119 行里有 6 行是同一张 `page_shop` PNG 的重复记录（3 轮导航各 3 行共用一张图），
按 image 路径去重后为 113。17 行是人工看过画面的失败现场，96 行是机械导航到达后截的
唯一稳定帧（标签=目标页）。结论超过退出条件的 95%。

截图格式很关键：JPEG q80 会把商店页的 `SHOP_CHECK` 分数从 **0.878** 压到 **0.847**，
刚好跌破 0.85，离线评估就会误报成 `page_unknown`。同一张 PNG 上，Maa 与 `cv2`
的分数完全一致（0.878024 vs 0.878024），所以评估器用 PNG 才能对齐真机。

评估还揪出两个真实问题，已修：

- `page_shop` 与补给商店共用 check，标题分数在 0.847~0.878 波动，偶尔落到别名页 →
  代表页 `page_shop` 单独放宽到 0.80；
- `page_battle_pass` 原 check 是底部“奖励”图标，页面变暗/过渡时归零 → 改用顶部
  “世界巡游”标题（`local/battle_pass.png`），过渡帧也能命中。

**全量扫页（2026-11-12，`sweep` 从主界面逐页 goto）：`passed 20/53`。** 失败不是均质的，分四类：

| 类型 | 页数 | 典型 |
| --- | --- | --- |
| 停在中间页 | 14 | `page_shop` 停在 munitions、`page_os` 停在 campaign、`page_main` 停在 main_white |
| 落点判不出（`page=None`） | 9 | island 全系列 + `page_mail` |
| 歧义落点不符 | 7 | 活动入口：coalition / event / hospital / raid / rpg_stage / rpg_story / sp |
| 路径不存在 | 3 | `page_channel`、`page_rpg_city`、`page_island_manage` |

**扫出来的第一个真 bug：白 UI 页面套了旧 UI 的按钮模板。** `page_main_white` 的 13 条出边都叫
`ALAS_UI_WHITE_*_WHITE`，唯独去 `page_reshmenu` 的那条解析成了 `ALAS_UI_MAIN_GOTO_RESHMENU`
（旧 UI）。因为 `page.py` 里写的是不带 `_WHITE` 的 `MAIN_GOTO_RESHMENU`，而我的消歧规则
「先试 `ALAS_UI_`」正好选中了它就错了。两个模板的 roi 完全不同——旧的在右侧
`[999,274,133,98]`，白 UI 的在底部 `[616,626,207,94]`，所以永远匹配不到。

修法：**`from` 页名以 `_white` 结尾时，优先取白 UI 模块的节点**（`ALAS_UI_WHITE_<var>_WHITE`）。
这一条修掉了 5 个页的公共前置：`page_main`/`meta`/`research`/`reshmenu`/`shipyard` 全都卡在
这一步。修后实测 `page_reshmenu` 1 步、`page_research` 2 步、`page_shipyard` 2 步通过，
`page_main` 仍失败但与 reshmenu 无关（落点 `None`）。全量未重跑，按已复测的 3 页算约 23/53。

剩下的三类各有性质：

- **歧义落点不符 7 个全是活动入口**，落点都停在 campaign。这不是解析错，是当前游戏状态里
  这些活动本来就不开——ALAS 自己也要靠 `EVENT_CHECK` 之类的动态判定分流。这类边应该在
  `ROUTE_AFTER` 判不出落点时直接交回 AI，而不是期望它必然进某个页。
- **island 全系列判不出**：`page_island_phone` 反而是 ok 的，说明能进岛屿手机，但从手机
  往各子页走之后画面认不出来。要单独看 `ALAS_UI_ISLAND_CHECK` 的 roi 是否覆盖了真正的
  岛屿主界面标志。
- **路径不存在 3 个**是图本身的边界，不是缺陷。

**退出条件**：`maa_page` 对 52 页的判定准确率 ≥ 95%（手工标注 100 张截图对比）；分类器单次耗时 < 300 ms（需换截图通道）。

当前状态：`maa_page` **53 ms**（`< 300 ms` 已满足）；规范标注集
`labels_all.jsonl` 为 **113 张唯一图，113/113 = 100%**（原始 119 行里有 6 行共用
`page_shop` PNG，按 image 去重后为 113；≥ 95% 已满足）。
**M3 的两个退出条件都已达到。** 「`page=None` 已清零」是当时的结论，未留全量采样记录，
需设备恢复后用 `sweep` / `bench` 复核。

复核命令（需独占 MCP 客户端与真机；`maa-mcp/tests/goto_check.py` 手写 argv）：

```powershell
cd maa-mcp
python tests/goto_check.py sweep                 # 逐页 goto，打印 passed/失败清单
python tests/goto_check.py sweep page_unknown page_main page_channel page_rpg_city
python tests/goto_check.py bench 10              # maa_page 的 min/median/p90/max 与 probes
```

`sweep` 支持把要跳过的页作为参数传入（默认只跳 `page_unknown`）；`bench [n]` 默认 10 轮。

**2026-11-13 复测与修复（M3 续）**

扫页暴露的问题里，有几类是代码缺陷，已修：

| 现象 | 根因 | 修法 |
| --- | --- | --- |
| island 全系列 `page=None` | 进岛后要 8~10 s 才可识别，默认 8 s 超时正好卡在 LOADING（`failed_clicks/*GOTO_ISLAND*.png` 是纯加载画面） | `maa_click_node` / `maa_goto` 默认 `timeout_ms` 8 s → 15 s；岛主界面、岛屿手机复测通过 |
| 歧义边落点不符被记成反证 | 活动入口落点由当期活动决定，活动没开就停在 campaign；旧逻辑写进 `negatives.jsonl` 会把边永久禁掉 | 歧义边失败只返回 `ambiguous:true` + hint，不写负证据、不计降级 |
| 静态边整片“识别不到” | 转换丢了 ALAS 的 `offset=(30,30)`，roi 差 3~5 px 就匹配失败（`RESHMENU_GOTO_META` 实测差 3 px） | 分类器与 `maa_click_node` 都按节点 roi 外扩 30 px（`roi_margin` 可覆盖） |
| 从子页回主界面被记指错 | 当前客户端只有白 UI，`GOTO_MAIN` 落 `page_main_white`，而边声明的是 `page_main` | `page_main` 别名到 `page_main_white`；别名页的出边不参与 BFS，避免又选回旧 UI 的 `MAIN_GOTO_*` |
| 进商店被判成补给商店 | `priority` 从分类器 next 链继承，形成环，首次的字母序被固化 | 改为声明顺序，7 页真机链路固定在前 |
| 静态边点到了别的按钮 | 模板只是状态图标（`REWARD_GOTO_MAIN` 会命中食堂图标），或按钮坐标已平移 | 点击框：命中框与 `target` 重合时用命中框中心，否则用 `target`；trace 增记 `click_box` |
| 开发船坞被判成船坞 | `DOCK_CHECK` 的模板是“船坞”，是“开发船坞”的子串 | `page_shipyard` 优先级前移到 `page_dock` 之前（`PRIORITY_OVERRIDES`） |
| `page_mail` 判成 None | `MAIL_CHECK` 与当前标题的字体/缩放有固定差，最高只有 0.747 | 只对 `page_mail` 把阈值降到 0.70（“邮箱”标题只在邮件页出现） |
| 按钮/页面模板过期 | 游戏改版改了文字、排版或立绘（“每日任务”→“每日挑战”、横排→竖排、活动立绘换期） | `maa-alas/local/` 覆盖层：从失败截图裁新模板，`nodes.json` 按节点名覆盖；页面 check 在 `build_classify.py` 的 `CHECK_OVERRIDES` 按页名覆盖，`sync_local.py` 同步进资源包 |
| 共享页回主界面失效 | `GOTO_MAIN` 被解析成旧 UI 的 `ALAS_UI_GOTO_MAIN`，白 UI 右上角模板不匹配；反过来 OS/主线又只认旧 UI 图标 | `import_pages.resolve` 对 `GOTO_MAIN` 优先取白 UI 节点；`maa_click_node` 识别不到时自动试另一个 UI 的主界面按钮（只在这两个节点间回退） |

负证据改为**累计 2 次**才生效（与 `DEMOTE_AFTER_FAILS` 一致）：单次弹窗、过场、慢加载
不再永久禁掉一条边。

修复后仍失败的，是 M3 的边界与游戏状态，不是分类器错（以下为 2026-11-13 收口时的分类；
`commission` 一项已于 2026-11-14 用 `local/` 覆盖层修复并通过全量扫页，见下）：

- **活动入口**（event / hospital / coalition / raid / rpg_* / sp）落 campaign_menu（campaign
  入口则落 campaign）：当期活动未开，落点本来就不可预测；`maa_goto` 已按歧义边交回 AI，不写反证。
- **锁住的岛屿子页**（manage / order / storage / transport / map / season / shop / technology）：
  页面显示“未解锁”或点了不动，需要先做解锁任务，静态图不应绕过。
- **委托入口模板过期（已修复，非“委托完成态”）**：`page_commission` 的入口
  `ALAS_UI_REWARD_GOTO_COMMISSION` 在 2026-11-14 复测未命中（末条 trail score 0.000），落点仍为
  `page_reward`；现场界面显示“空闲 4 / 前往”。该失败应归为入口模板未命中/过期，不是“委托完成态”；
  已更新对应 `local/` 模板（`commission_go.png`）并复测通过（0.998），全量扫页中不再计入失败。
- **旧 UI / 无入边页**：`page_main`（旧 UI）、`page_channel`、`page_rpg_city` 不再是扫页目标。

全量扫页复核（2026-11-14，MuMu 实例 0，`python maa-mcp/tests/goto_check.py sweep page_unknown page_main page_channel page_rpg_city`，日志 `episodes/m3_full_sweep_20261114.log`）：

```text
passed 35/50 (exact 33, alias 2)
  alias: page_munitions / page_supply_pack -> page_shop
  歧义活动入口 7：coalition / event / hospital / raid / rpg_stage / rpg_story / sp
                  落点 campaign_menu（活动未开，已交回 AI，不记反证）
  锁定岛屿子页 8：manage / map / order / season / shop / storage / technology / transport
  commission：入口模板过期（0.000 / 界面“空闲 4 / 前往”，非委托完成态），已用 local/ 覆盖修复，
              本次通过（0.998），不再计入失败
```

> 11-13 的 `34/50` 是当时的现场历史结论（当时未保留 sweep 日志）。2026-11-14 已按上节 `sweep`
> 命令全量重跑并保留日志 `episodes/m3_full_sweep_20261114.log`，实测 `35/50`，比 34/50 多通过的
> 一页正是 `page_commission`（`ALAS_UI_REWARD_GOTO_COMMISSION` 入口模板 `local/` 覆盖修复）。
> 下面的 `page=None` 结论仍按历史结论对待。

对比 11-12 的 20/53，新增通过的是 `page_meta`（roi 3 px）、`page_shop`（顺序 + 别名）、
`page_shipyard`（顺序）、`page_munitions` / `page_supply_pack`（别名）、`page_os`、
`page_dorm`、`page_mail`（0.70 阈值）、`page_daily` / `page_event_list` / `page_game_room` /
`page_private_quarters` / `page_tactical`（`local/` 补模板）。**全量扫页是可达性/落点检查，
不等于退出条件里的分类准确率**——`page=None` 已经清零，其余失败都已经判出了所在页或按预期
交回 AI。单次全量扫页耗时从 ~35 min 降到 ~8 min（分类器 1.5 s → 0.053 s）。

**M3 收口（2026-11-13）**：两个退出条件都已满足：

| 退出条件 | 结果 |
| --- | --- |
| 52 页分类准确率 ≥ 95%（100 张标注） | **113/113 = 100%**（119 行去重后的规范集；17 人工 + 96 唯一导航帧） |
| 分类器单次 < 300 ms | **53 ms**（MuMu EmulatorExtras） |

剩余 15 个扫页失败（2026-11-14 全量扫页实测）已逐条归类为活动未开（7）、岛屿入口/锁定（8），
不是分类错误，也不是导航边缺陷。11-13 收口时该项为 16 个 = 活动未开（7）+ 岛屿入口/锁定（8）
+ 委托（1）；其中 `commission` 的 0.000 是入口模板过期、不是“委托完成态”，已用 `local/` 覆盖
修复并通过，不再计入失败。岛屿 8 个中，`order` / `transport` 的入口模板命中 0.997 但点击无反应，
`manage` / `storage` 模板未命中 0.000；现场截图显示“未解锁/带锁”，应归为锁定/不可点，
`target` 错位不是主因；模板与解锁状态需分别复核。

**M3 定向复测（2026-11-14，MuMu 实例 0）**：对 5 个此前归为「锁定/状态」的页做定点真机
`goto` 验收，命令固定为 `home` / `goto <page>` / `page`，不跑 `sweep`，每页最多 2 次尝试；
不进邮件页、不点领取、不购买/出击。表中记录各页最终一次尝试：`commission` 为尝试 1，
其余 4 个岛屿页为尝试 2；`degraded` 全为 false。`commission` 的 0.998 来自本次定向复测，
11-14 全量扫页只记录其 `ok`，未留存该次分数。

| 目标页 | 尝试 | ok | 落点 page | steps | 末条 trail 分数 | 结论 |
| --- | --- | --- | --- | --- | --- | --- |
| `page_commission` | 1 | true | `page_commission` | 2 | 0.998 | fixed (local overlay，见下；11-14 全量扫页复核通过) |
| `page_island_manage` | 2 | false | `page_island_phone` | 4 | 0.000 | blocked/state |
| `page_island_order` | 2 | false | `page_island_phone` | 4 | 0.997 | blocked/state |
| `page_island_storage` | 2 | false | `page_island_phone` | 4 | 0.000 | blocked/state |
| `page_island_transport` | 2 | false | `page_island_phone` | 4 | 0.997 | blocked/state |

- 4 个岛屿页都走到 `page_main_white → page_dormmenu → page_island → page_island_phone`，末节点
  `ISLAND_PHONE_GOTO_ISLAND_*` 点了不动：`order` / `transport` 模板命中 0.997 但 `ok=false`，
  `manage` / `storage` 未命中 0.000。现场截图显示岛屿手机里 订单中心 / 货运委托 标「未解锁」、
  仓库 / 管理 带锁图标，与「锁定岛屿子页」一致。`manage` 第 1 次停在 `DORMMENU_GOTO_ISLAND`
  落点未识别（2 步 / 末条 0.991），第 2 次才走到岛屿手机。
- `page_commission` 定向复测时停在 `page_reward`、`ALAS_UI_REWARD_GOTO_COMMISSION` 未命中 0.000
  （「军事委托」显示「空闲 4 / 前往」，并非委托全部完成态），是入口模板过期。2026-11-14 用
  `local/` 覆盖层修复：从真机截图裁「前往」按钮为 `local/commission_go.png`，`nodes.json` 按节点名
  覆盖 `template` / `roi=[372,233,186,100]` / `target=[402,263,126,40]`，`sync_local.py` 同步进资源包。
  修复后 `goto page_commission` **1 次即通过**：`ok=true`、`page=page_commission`、`steps=2`、
  末条 `score=0.998`（`box=[400,263,126,40]`，`box_vs_target=[-2,0]`）、`degraded=false`。落点是委托
  列表页（委托 DELEGATION / 任务计时 / 奖励图标），**不是结算或领取页，全程未点击领取、未进邮件页**；
  现场截图 `f:/Project/maaproject/episodes/ep_20261114_021229/shots/002.png`（点击前）、
  `f:/Project/maaproject/episodes/ep_20261114_021229/shots/003.png`（落点）。上表 commission 行是
  本次修复后的单次复测结果，与其余 4 页各 2 次的定向复测不是同一批次。2026-11-14 全量扫页
  （`sweep page_unknown page_main page_channel page_rpg_city`）中 `[8/50] page_commission ok`、
  全量 `passed 35/50`，委托页再次通过；该次全量扫页以 `page_mail` 为导航目标仅打开邮件页，
  未点击领取、未运行 `TASK_MAIL_CLAIM_ALL`。
- 收尾留在 `page_main_white`（score 0.943358）；`python maa-alas/compile.py --check` 退出码 0
  （123 边 / 125 节点 / 2 歧义 / 跳过 0；`TASK_MAIL_CLAIM_ALL` support=0 跳过）；
  `goto_check.py bench 3` 3/3 命中 `page_main_white`，min/median/p90/max 均 21 ms。
- 现场截图（绝对路径）：`f:/Project/maaproject/episodes/ep_20261114_014045/shots/002.png`
  （commission）、`ep_20261114_014225/shots/006.png`、`ep_20261114_014757/shots/006.png`
  （岛屿手机未解锁）。

### M4：任务层（2026-11-13 收口：`TASK_EXERCISE_PREPARE`）

目标不变：逐个任务把 `module/*/run()` 里"线性点击链"的部分转成 `TASK_*`，战斗/BOSS 决策不碰。

**验收任务改为演习准备页。** 原计划的邮件领取 `TASK_MAIL_CLAIM_ALL` 因账号船坞 `389/390`
且邮件含多艘舰船，被游戏直接拒绝（“领取失败 您的船坞剩余空间不足”）；邮件是重要资产，
用户明确要求停止一切领取。该提议保留在 `tasks/proposals/` 作为证据，但 `support = 0`
（`outcomes.rejected = 29`），**不作为 M4 验收项，也不会被编译**。

**落地组成**

| 文件 | 作用 |
| --- | --- |
| `maa-alas/tasks/proposals/TASK_EXERCISE_PREPARE.json` | 验收任务：主界面 → 活动 → 演习 → 准备页 |
| `maa-alas/tasks/proposals/TASK_MAIL_CLAIM_ALL.json` | 保留但阻塞（support=0，不编译） |
| `maa-mcp/src/progressive.cpp`（`Progressive::task`） | `maa_task` 执行器 |
| `maa-mcp/src/mcp_tools.cpp` | 注册 `maa_task` |
| `maa-alas/induct_tasks.py` | trace → proposal.evidence（support 只算真正达成目标） |
| `maa-alas/compile.py` | proposal → `out/pipeline/alas_nav_tasks.json` |
| `maa-mcp/tests/task_check.py` | 真机验收：`run` / `fail` / `resume` |
| `maa-alas/tests/test_compile_tasks.py` | 闸门 + “rejected 不涨 support”自测 |

**实际链路**（真机 MuMu 0，2026-11-13）

| # | node | mode | 期望 |
| --- | --- | --- | --- |
| 1 | `ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE` | click | `page_campaign_menu` |
| 2 | `ALAS_UI_CAMPAIGN_MENU_GOTO_EXERCISE` | click | `page_exercise` |
| 3 | `ALAS_EXERCISE_NEW_OPPONENT` | click_if_present | `page_exercise`（自环，可选） |
| 4 | `ALAS_EXERCISE_OPPONENT_0_0` | click | `page_exercise_prepare` |

要点：

- `entry = page_main_white`；入口页不符时直接返回 `degraded:true` + 当前页 + hint，不点任何东西。
- 每步都有 `expect` 页；某步落点不符即停，返回 `{ok:false, page, failed_step, degraded, hint}`。
- 第 3 步 `optional`：演习页没有“换一批对手”时跳过，不算失败。
- 成功 outcome 由 proposal 的 `success_outcome` 指定（本任务 `reached`），不再是笼统的 `claimed`。
- 不涉及邮件、经济、战斗：不进邮件页、不点领取、不购买、不出击、不退役。

**evidence 口径（本次修正）**

`maa_task` 每步写一行 `action.op:"task"`，结束时写一条 summary（`action.summary=true` /
`action.outcome` / `action.mechanical_ok`）。`induct_tasks.py` 按 episode 去重统计：

| 字段 | 含义 |
| --- | --- |
| `support` | **真正完成目标**的 episode 数：`claimed` / `empty` / `reached` |
| `contradict` | 机械链自身失败（节点识别不到、期望超时、退出失败） |
| `outcomes` | claimed / empty / reached / rejected / failed 分布 |
| `last_ok` / `last_claimed` | 最近一次 support / 最近一次真正领到 |

`rejected` 是业务拒绝（例如船坞满），**只进 outcomes，不涨 support**；
`contradict = 0` 且 `support < 3` 的提议不会被编译。这样“机械链走通但目标没达成”
不会误晋升。`TASK_MAIL_CLAIM_ALL` 就是这个口径下的反面样本：`rejected 29 / support 0`。

**编译**

`compile.py --tasks` 默认读 `tasks/proposals`，接纳 `support >= 3` 且 `contradict == 0`
（`TASK_PROMOTE_SUPPORT = 3`，写死）。Maa pipeline 不适合表达多步校验，所以
`TASK_EXERCISE_PREPARE` 只是一个 `DirectHit + DoNothing` 节点，steps 放在 `attach`，
执行仍由 `maa_task` 读 proposal；`--check` 只校验不写盘。

**验收（真机 2026-11-13）**

`python maa-mcp/tests/task_check.py run TASK_EXERCISE_PREPARE 10`：

| trace round | ok | page | steps | outcome | cost_ms |
| --- | --- | --- | --- | --- | --- |
| 1 | true | `page_exercise_prepare` | 4 | reached | 11050 |
| 1（首轮重跑） | true | `page_exercise_prepare` | 4 | reached | 5642 |
| 2 | true | `page_exercise_prepare` | 4 | reached | 5624 |
| 3 | true | `page_exercise_prepare` | 4 | reached | 5091 |
| 4 | true | `page_exercise_prepare` | 4 | reached | 5132 |
| 5 | true | `page_exercise_prepare` | 4 | reached | 5111 |
| 6 | true | `page_exercise_prepare` | 4 | reached | 5152 |
| 7 | true | `page_exercise_prepare` | 4 | reached | 5104 |
| 8 | true | `page_exercise_prepare` | 4 | reached | 5045 |
| 9 | true | `page_exercise_prepare` | 4 | reached | 5053 |

**10/10 = 100%**，`outcomes.reached = 10`、`contradict = 0`，10 个带 trace 的 episode
即 `evidence.support` 的来源。10 个 episode 的 summary intent 里 round 是
**1、1、2…9**（首轮重跑了一次，没有 round 10），因此「10 轮 1..10」的表述不准确；
数量结论不变。这 10 个 episode 全部在 2026-11-13 23:49–23:52，没有 2026-11-14 的数据。

强制失败与续跑：

```text
# 错误入口（page_fleet）
goto wrong page page_fleet -> {"ok": true, "page": "page_fleet"}
forced: {"ok": false, "page": "page_fleet", "entry": "page_main_white", "degraded": true,
         "reason": "not at entry page",
         "hint": "maa_goto page_main_white first, then retry TASK_EXERCISE_PREPARE"}
resume goto page_main_white -> {"ok": true, "page": "page_main_white", "steps": 1}
resumed: {"ok": true, "steps": 4, "page": "page_exercise_prepare", "outcome": "reached", ...}

# 链中途失败（fixture 故意把第 1 步 expect 写成 page_fleet）
bad task: {"ok": false, "steps": 1, "failed_step": 1,
           "reason": "page did not become page_fleet within 5000 ms",
           "outcome": "failed", "degraded": true, "page": "page_campaign_menu", ...}
resume goto page_exercise_prepare from page_campaign_menu -> {"ok": true,
           "page": "page_exercise_prepare", "steps": 2}
```

两条都证明：失败后不需要从头重来，AI 用 `maa_goto` 从当前页继续即可。

编译产物：

```text
tasks 2 / 编译 1 节点 / 未达标 1
  跳过 TASK_MAIL_CLAIM_ALL      support=0 contradict=0
compiled: ['TASK_EXERCISE_PREPARE']
```

两次编译字节一致：`alas_nav_tasks.json` SHA256 `3218F638…`，`alas_nav_edges.json`
`1EB58EF9…`；`compile.py --check` 退出码 0。

**已知限制**

1. **邮件领取已标记为阻塞，不作为 M4 验收项**：船坞 `389/390`，游戏拒绝批量领取；
   用户确认邮件是重要资产，停止一切领取。提议保留、`support=0`、不编译。
   现场截图：`docs/evidence/mail_claim_dock_full.png`。
2. 演习页状态依赖：当期活动未开或对手列表为空时，`ALAS_EXERCISE_NEW_OPPONENT` /
   `ALAS_EXERCISE_OPPONENT_0_0` 识别不到，任务第 3/4 步失败并交回 AI，不会乱点。
3. 本阶段只验收这一个任务；战斗/BOSS/多账号/OCR 仍未触碰。

### M5：任务层扩展（2026-11-14 收口：3 个导航型任务）

**目标**：把 M4 的单任务执行器扩成“多任务可编译、可验收”的层，只收**纯导航**任务
（到达页面即成功），不点领取、不购买、不出击、不进邮件领取按钮。

**新增提议**（`maa-alas/tasks/proposals/`）

| 任务 | 链路 | 步数 |
| --- | --- | --- |
| `TASK_COMMISSION_OPEN` | `page_main_white → page_reward → page_commission` | 2 |
| `TASK_DORM_OPEN` | `page_main_white → page_dormmenu → page_dorm` | 2 |
| `TASK_DAILY_OPEN` | `page_main_white → page_campaign_menu → page_daily` | 2 |
| `TASK_ISLAND_PHONE` | `page_main_white → page_dormmenu → page_island → page_island_phone` | 3 |

`TASK_COMMISSION_OPEN` 依赖 M3 的 local 模板修复（`ALAS_UI_REWARD_GOTO_COMMISSION`，
0.998）；`TASK_DAILY_OPEN` 复用 M4 已验证的 `ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE`。

**真机验收（2026-11-14，MuMu 实例 0，`task_check.py run <id> 3`）**

| 任务 | 轮次 | 结果 | 落点 | cost_ms |
| --- | --- | --- | --- | --- |
| `TASK_COMMISSION_OPEN` | 3 | **3/3 reached** | `page_commission` | 3073 / 3042 / 3006 |
| `TASK_DORM_OPEN` | 3 | **3/3 reached** | `page_dorm` | 4458 / 2654 / 2830 |
| `TASK_DAILY_OPEN` | 3 | **3/3 reached** | `page_daily` | 2417 / 2391 / 2399 |
| `TASK_ISLAND_PHONE` | 3 + 3 + 9 + 3 | 首轮 5/6；M6 后连跑 12/12（累计 18 轮、17/1，见 M7） | `page_island_phone` | 8.3–14.8 s |

表中 `cost_ms` 来自 `task_check.py` 的 stdout；episode 的 task summary 不写该字段，
因此只能从 trace 复核 `ok` / `outcome` / 落点，不能复核耗时。

`TASK_ISLAND_PHONE` 的失败轮（`ep_20261114_113330`）第 2 步 `ALAS_UI_DORMMENU_GOTO_ISLAND`
点击后 `page=null` 持续 12 s，报 `page did not become page_island within 12000 ms`；
其余 5 轮 `page_island` 得分 0.864、`page_island_phone` 0.990–0.997。`induct_tasks.py`
因此记 `support=5 / contradict=1`，**被编译闸门挡下**（需 `contradict==0`），
保留为下一阶段的可靠性输入，不算 M5 验收项。

**证据口径**：`induct_tasks.py` 从 episode 的 task summary 统计，`support` 只算
`reached`；失败轮进 `contradict`，不会因为“机械链走过”而晋升。

**编译产物**（`python maa-alas/compile.py`）

```text
edges 123 / 编译 125 节点 / 歧义 2 / 跳过 0
tasks 6 / 编译 4 节点 / 未达标 2
  跳过 TASK_ISLAND_PHONE        support=14 contradict=1（需 support>=3, contradict=0）
  跳过 TASK_MAIL_CLAIM_ALL      support=0 contradict=0（需 support>=3, contradict=0）
written: tools/alas2maa/out/pipeline/alas_nav_tasks.json  # 4 个任务
```

> 该输出是 **M6 之后的快照**（island 已累计 14 次 reached、1 次 failed）；M5 当时是
> `support=5 / contradict=1`（首轮 6 次里 5 成功）。M7 时间窗后 island 被采纳，当前为
> 5 个任务、窗口 12/0、全历史 17/1，见 M7 一节。

`alas_nav_tasks.json` 连续两次编译字节一致（SHA256 `B3E59632…`），`compile.py --check` 退出码 0。

**退出条件核验**

| 条件 | 结果 |
| --- | --- |
| 新增任务 ≥ 3 个 | 3（commission / dorm / daily） |
| 每个新任务真机 ≥ 3/3 通过 | 3/3、3/3、3/3 |
| 每个新任务 `support≥3` 且 `contradict=0` | 3/0、3/0、3/0（M5 当时；M6 回归后各 +1，现为 4/0） |
| 编译进 `alas_nav_tasks.json` | 4 个任务 = 3 个新增 + M4 `TASK_EXERCISE_PREPARE`，两次字节一致 |
| 不点领取/购买/邮件/出击 | 全链路只点导航按钮，未出现领取或购买页 |

**已知限制**

1. 岛上入口偶发“点了但页面认不出”（改动前 1/6）；M6 已把 `maa_goto` 的有界恢复接到
   `maa_task` 步骤等待（见下），接入后连跑 12/12；但恢复分支本身尚未在真机被触发。
2. 三个新任务都是**到达即成功**，不校验页面状态（例如每日任务是否已完成），不做业务语义。
3. `TASK_ISLAND_PHONE` 在 M5 当时不编译：历史失败 episode 让 `contradict=1`，闸门要求
   `contradict==0`；M7 用 `evidence_since` 时间窗重新入编（见 M7）。

### M6：任务步骤恢复（2026-11-14）

**目标**：`maa_task` 的步骤等待复用 `maa_goto` 的有界 doze/PAGE_UNKNOWN 恢复，消除
“点了岛入口、`page=null` 12 s 后失败”的同类抖动。

**实现**（`maa-mcp/src/progressive.cpp`、`include/maa_mcp/progressive.hpp`）

- `run_proposal_step` 增加 `recovery_attempts`（引用，跨步共享）与 `recovered`（本步是否恢复）出参。
- 步骤 `wait_for_page` 超时且末次 `after.page` 为空时，调用既有 `recover_unknown_page`：
  仅 BACK + 固定中性点，deny-list 守卫不变，绝不按名字点节点。
- 预算在 `task()` 作用域声明，主循环与 `exit` 步共用，整次 `maa_task` **最多 3 次**。
- 恢复成功后用 3000 ms 短等待复检 `expect`，命中则本步成功，trace 行写
  `recovery:true` + `recovery_attempts`；未命中保留原失败格式。

**验收**

| 项 | 结果 |
| --- | --- |
| `build.ps1` | exit 0（exe `2026-11-14 11:45:49`） |
| `recovery_decision_test.exe` | PASS |
| `TASK_ISLAND_PHONE` 真机（改动后） | 9/9 reached，8.3–9.9 s（M7 再追加 3 轮，累计 12/12） |
| `TASK_COMMISSION_OPEN` / `DORM` / `DAILY` 回归 | 各 1/1 reached |
| island 历史证据 | 累计 17/1（唯一失败在改动前），M7 用时间窗重新入编 |
| `compile.py --check` | exit 0；island 当时仍被闸门跳过（M7 已解决） |
| `eval_classify.py` | 113/113 = 100% |

**未验证项**：9 轮真机没有复现 `page=null`，所以恢复分支本身在设备上仍未触发；
目前只有 `dbg_recovery`（Trigger A 耗尽）与 `tap_hits_box` 几何单测覆盖。
不把“9/9 通过”当成“恢复已验证”。

### M7：任务证据时间窗（2026-11-14）

**目标**：修好之后的任务可以重新晋升，同时**不删除**历史失败证据。M6 修复了 island 的
doze 抖动，但历史 `contradict=1` 会把 `TASK_ISLAND_PHONE` 永久挡在编译闸门外。

**实现**

| 文件 | 改动 |
| --- | --- |
| `maa-alas/induct_tasks.py` | proposal 支持可选 `evidence_since`；`load_episodes` 读 `meta.started_at` 存为 `ep_started`；`aggregate(since=...)` 只统计窗口内 episode，另存 `support_total` / `contradict_total` / `no_timestamp` |
| `maa-alas/compile.py` | 闸门仍看窗口内 `support>=3` 且 `contradict==0`（无新规则）；输出打印 `（窗口自 …）`；`attach.evidence` 带 `since` 与全历史 total |
| `maa-alas/tests/test_compile_tasks.py` | 新增窗口可编译/被拒、`attach.evidence.since`、伪造 `t` 不影响窗口、缺失时间戳 fail-closed 用例 |

窗口锚点优先级：`meta.started_at`（录制端写、不可注入）→ trace 首行 `t` → 目录名
`ep_YYYYMMDD_HHMMSS`；三者都不可解析时**排除**该 episode 并累加 `no_timestamp`。

**island 重新入编**

- `evidence_since = 2026-11-14T11:46:00`，晚于恢复版 exe（`11:45:49`）；窗口判定为
  **`ts >= since`（含等号）**，首个窗口 episode 为 `ep_20261114_114600`（`started_at`
  `11:46:00.229`；毫秒后缀使其在严格大于下也会入选）；
- 窗口内 **12/0**（12 次 reached，0 contradict），全历史 **17/1**（旧失败保留在 total）；
- `no_timestamp = 0`。

**验收**

| 项 | 结果 |
| --- | --- |
| `py_compile`（induct / compile / test） | 0 |
| `test_compile_tasks.py` | exit 0（含窗口与伪造时间戳用例） |
| `induct_tasks.py` | island `support=12 contradict=0`，`support_total=17 contradict_total=1` |
| `compile.py` | 采纳 5 个任务；跳过 `TASK_MAIL_CLAIM_ALL` |
| 两次编译字节一致 | SHA256 `713EE911…` |
| `attach.evidence` | 含 `since` / `support_total` / `contradict_total` |

**限制**

1. `evidence_since` 是**声明式**锚点：写错日期仍能把失败挪出窗口，靠 code review 与本文
   约束（since 必须晚于最后一次代码/模板改动），编译器无法证明。
2. 时间戳为本地墙钟、无时区；跨机器/跨时区证据不能直接比较。
3. island 的 12 轮窗口证据全部来自恢复版代码之后，但恢复分支本身仍未在真机触发。
4. **`outcomes` 是窗口口径，totals 是全历史口径**：`induct_tasks.py` 只在 `in_window`
   时累加 `outcomes`，`support_total` / `contradict_total` 全历史累加。因此 island 会出现
   `outcomes.failed = 0` 但 `contradict_total = 1`，不是数据矛盾，是两个口径。
5. 编译产物 `attach.evidence` 只保留 `support / contradict / support_total /
   contradict_total / outcomes / last_ok / last_claimed / since`；`no_timestamp` 与
   `episodes` 不写入 bundle，M7 的「`no_timestamp = 0`」「窗口 12 条」只能回 proposal 复核。

### M8：意图配置层（2026-11-14）

**目标**：让用户用一句话表达“今天做什么”，由上层 AI 翻译成 `plan.json`，仓库负责
**校验 + 顺序执行**；不改变任何既有导航/任务/恢复/证据逻辑。

**schema v1**（`maa-alas/plan.py` docstring）

| 字段 | 说明 |
| --- | --- |
| `id` / `title` / `created` | 计划标识与日期（`YYYY-MM-DD`） |
| `entry` | 起始页，必须是 `pages.json` 里的页面 |
| `steps[]` | 每步 `kind`（`task`/`goto`）、`ref`（`TASK_*`/`page_*`）、`optional`、`on_fail`（`stop`/`skip`/`home`） |

**安全规则**

- `TASK_*` 必须在 `tasks/proposals` 存在且过编译闸门（窗口内 `support>=3`、`contradict==0`）；
- `page_*` 必须存在；
- 拒绝 `TASK_MAIL_CLAIM_ALL`，以及任何含 `claim`/`confirm`/`purchase`/`buy`/`receive` 的 id/entry/ref；
- 拒绝未知键、重复 id、缺 entry；
- 执行层 `plan_run.py` 再挡一次危险引用（双保险）。

**产物位置（本次踩过的坑）**

计划产物是 `tools/alas2maa/out/plans/alas_nav_plans.json`，**不能**放进 `out/pipeline/`：
MaaFramework 会把该目录每个 JSON 当 pipeline 节点解析，一个 plans 文档会让整个 bundle
加载失败（验收时实测 `failed to load resource bundle`，移走即恢复）。`plan.py` 现在默认写
`out/plans/`，并在编译时清理 `out/pipeline/alas_nav_plans.json` 旧残留；测试断言输出不在
pipeline 内。

**验收**

| 项 | 结果 |
| --- | --- |
| `py_compile`（plan / test_plan） | 0 |
| `test_plan.py` | 0（9 例：未知 ref、禁用任务、低 support、确定性、不在 pipeline、旧文件清理、改名领取任务、成员校验） |
| `test_plan_run.py` | 0（7 例：同源校验、字符串布尔陷阱、skip/home 回锚、回主失败中止） |
| `plan.py --plan plans/today.example.json --check` | 接受 1 / 拒绝 0 |
| 产物 | `out/plans/alas_nav_plans.json`，两次字节一致（`F7FFF9EC…`） |
| bundle 可加载 | `goto_check.py page` 正常 |
| 真机执行 `plan_run.py plans/today.example.json` | **opened 3/3**：commission → daily → dorm（`outcome=reached`） |
| `compile.py --check` | 0；5 个任务 hash `713EE911…` 未变 |
| 对抗用例 | 伪造 `TASK_FAKE_CLAIM`：validator 拒绝（exit 1），runner 未连设备即拒绝（exit 2） |

**评审核验后的加固**

| 项 | 处理 |
| --- | --- |
| 执行绕过校验 | `plan_run.py` 执行前调用 `plan.py` 的同一校验器，未通过直接退出 2，不连设备 |
| 改名绕过 deny-list | 扫描所引用 proposal 的真实节点名与 expect 页（含 exit/empty_check），并要求任务已进入 `alas_nav_tasks.json` 编译成员 |
| `on_fail` 语义 | `skip` 先回主界面再 `goto` 该任务 entry，回不去即中止；`home` 同样回锚，二者保留为不同取值 |
| 措辞 | 每步打印 `outcome`（reached/…），最终输出 `opened X/Y`；`reached` 只表示到达页面，不等于“完成委托/日常” |

**限制**

1. 自然语言到 plan 的翻译由上层 AI 完成，仓库不内置模型；它只能校验“引用合法 + 危险词”，
   不能判断语义是否正确（例如用户说“领取”时，AI 应拒绝或改写）。
2. v1 没有重复次数、时间窗、前置条件、成功判据；现有 5 个任务的 `success_outcome` 都是
   `reached`，所以计划成功只说“页面到达”，不代表任务业务完成。
3. `skip` 会先回主界面并 goto 该任务 entry；若回锚失败则中止整条计划，不会带病继续。
4. 执行入口目前是 Python `plan_run.py`（复用 `maa_goto`/`maa_task`），未注册成 MCP 工具；
   需要的话可在后续 JIT 阶段加，不动现有节点。

### M9：计划 v2（2026-11-14）

**目标**：把 plan 从“按顺序打开页面”升级成能表达“今天把委托和日常做好”的可执行、可续跑计划。
只改 Python 与文档：不动 C++、`pages.json`、`edges.json`、proposals 与
`tools/alas2maa/out/pipeline/` 下的既有产物。v1 计划不写任何新字段，行为与 M8 完全一致。

**schema v2（新增三个可选 step 字段，缺省等于 v1）**

| 字段 | 取值 | 默认 | 说明 |
| --- | --- | --- | --- |
| `expect_outcome` | `reached` / `claimed` / `empty` | `reached` | 该步算成功的 outcome；不匹配按 `on_fail` 处理 |
| `repeat` | 整数 `1..5` | `1` | 最多尝试次数；命中 expect 即停，`empty` 或硬失败提前停 |
| `once_per_day` | `true` / `false` | `false` | 同一天成功过即跳过该步（依赖台账） |

沿用 v1 的 `kind` / `ref` / `optional` / `on_fail`；未知键拒绝；三步安全校验全部保留：
TASK 必须在 proposals 且过闸门、必须已编译进 `alas_nav_tasks.json`、禁止词（M10 收窄为
`purchase`/`buy`）与 `TASK_MAIL_CLAIM_ALL` 拒绝。`repeat` 是真整数（`true`/`"3"` 拒绝），`once_per_day`
是严格布尔（`"false"` 字符串拒绝）——避免 JSON 字符串布尔被当成真值。

**向后兼容（v1 → v2 重编译）**：同一个 id 重编译时，仅补齐 `expect_outcome` / `repeat` /
`once_per_day` 视为允许的变更，打印 `upgraded: <id>（仅补齐 v2 字段）` 后覆盖；改 `ref`、
增删步骤等实质内容仍报 `PlanError`，需先删掉该 id 再编译。

**once_per_day 台账**

- 文件：`plans/ledger/.plan-ledger.json`（与计划目录同级的 `ledger/` 子目录；runner 可用
  `--ledger` 覆盖）。**不放 `plans/` 根目录**：`plan.py` 的 `glob("*.json")` 会把根目录的
  `.plan-ledger.json` 当计划解析，导致整批校验失败；`ledger/` 不在一层 glob 范围内，
  `collect_plan_files` 另外显式排除该文件名做双保险。
- 键：`date|plan id|step index|ref`（date 用本地时区），值 `{"outcome": "..."}`；按键排序。
- 原子写：先写 `*.tmp` 再 `os.replace`，不会留下半截台账。
- **fail-closed**：台账 JSON 损坏或结构非法时抛 `PlanError`，runner 在连设备前就退出 2，
  绝不把损坏台账当成“今天什么都没做”。
- 语义：runner 执行某步前先查台账；同一天已成功过则打印 `SKIPPED` 并跳过
  （不调 `maa_task`/`maa_goto`，**不计入 passed/opened**）。once_per_day 优先于 repeat。
- 只有 outcome 命中 `expect_outcome` 且不是 `empty` 才写台账；失败、不匹配、提前停都不写。
- 跨日不 skip；台账文件缺失时按空台账处理（与“损坏”不同）。

**runner 执行规则（`maa-mcp/tests/plan_run.py`）**

1. 执行前仍调用 `plan.py` 的同一校验器，未通过即退出 2，不连设备。
2. **outcome 是唯一真值源**：缺 `outcome` 一律记 `unknown`，绝不由 `ok` 合成 `reached`；
   `ok` 只用于展示，不参与成功判定。
3. `repeat`：最多 N 次；命中 `expect_outcome` 即成功停；出现 `empty` 或硬失败
   （`failed`/`blocked`/`unknown`）提前停；仅“到了但 outcome 不符”时重试，次数用尽按
   `on_fail` 处理。
4. `empty` 表示“本来就没有可做的事”，**不算完成**：即使 `expect_outcome=empty` 也不计
   passed、不写台账，只用于提前结束重试。
5. `expect_outcome` 不匹配（含 `blocked`/`unknown`）不算成功，按 `on_fail` 处理，并在备注
   里写 `expect=… 实际=…`。
6. 每步有总预算：次数上限 `repeat`（≤5）+ 墙钟 `STEP_TIME_BUDGET_S`（默认 60 s，可通过
   `run_plan(..., time_budget_s=…)` 调整），避免无限循环。
7. 输出拆成 required / optional 两类：
   `opened 2/2 required, 1 optional failed`（可选步未执行/台账跳过记 `optional skipped`）。
   绝不写 done/completed；`SKIPPED` 不计入 required 的 opened。
8. 退出码只看 required：所有 required 通过即 exit 0；required 有失败才 exit 1。
   optional 失败不影响退出码（`optional` 的本义就是“允许失败”）。

**验收命令（2026-11-14 实跑）**

```text
$ python -m py_compile maa-alas/plan.py maa-mcp/tests/plan_run.py maa-alas/tests/test_plan.py
（无输出，exit 0）

$ python maa-alas/tests/test_plan.py
[PASS] valid accepted           accepted=1 errors=[]
[PASS] unknown task rejected    errors=[('bad_task.json', 'steps[0] 未知的 TASK 引用: TASK_NO_SUCH')]
[PASS] unknown page rejected    errors=[('bad_page.json', 'steps[0] 未知的 page 引用: page_no_such')]
[PASS] forbidden task rejected  errors=[('forbidden.json', 'steps[0].ref 含禁止词: TASK_MAIL_CLAIM_ALL')]
[PASS] weak proposal rejected   errors=[('weak.json', 'steps[0] TASK 未过闸门: TASK_WEAK（需 support>=3, contradict<=0，实际 support=2 contradict=0）')]
[PASS] renamed claim-like rejected errors=[('fake.json', 'steps[0].ref 含禁止词: TASK_FAKE_CLAIM')]
[PASS] uncompiled task rejected errors=[('nc.json', 'steps[0] 任务 TASK_NOT_COMPILED 未在 alas_nav_tasks.json 中编译（非已验证成员）')]
[PASS] deterministic + not in pipeline len1=1315 len2=1315 legacy1_exists=False
[PASS] legacy pipeline cleanup  stale_exists=False new_exists=True
[PASS] v2 fields accepted       steps=[{'kind': 'task', 'ref': 'TASK_COMMISSION_OPEN', 'optional': False, 'on_fail': 'skip', 'expect_outcome': 'claimed', 'repeat': 3, 'once_per_day': True}, {'kind': 'goto', 'ref': 'page_reward', 'optional': False, 'on_fail': 'stop', 'expect_outcome': 'reached', 'repeat': 1, 'once_per_day': False}] errors=[]
[PASS] v2 invalid rejected      rejected=7/7 passed_through=[]
[PASS] ledger subdir + atomic   path=C:\Users\...\Temp\tmpyqf2cw42\plans\ledger\.plan-ledger.json scan_ok=True no_tmp=True
[PASS] ledger corrupt fail-closed load_raises=True runner_raises=True calls=0
[PASS] ledger key semantics     wrote=True same_day=True cross_day=False entries=1
[PASS] ledger same-day SKIPPED  calls=0 opened=0/1
[PASS] ledger cross-day runs    calls=1 opened=1/1 wrote_day2=True
[PASS] ledger failure not written entries={}
[PASS] missing outcome -> unknown opened=0/1 calls=1 entries={}
[PASS] repeat stops on empty    calls=1 opened=0/1
[PASS] repeat retries mismatch  calls=2 opened=1/1
[PASS] repeat stops on failure  calls=1 opened=0/1
[PASS] mismatch goes on_fail    calls=2 opened=0/2
[PASS] step time budget         calls=1 opened=0/1
[PASS] v2 field upgrade allowed errors=[] repeat=2
[PASS] real content change blocked raised=True
[PASS] optional failure exit 0  exit=0 opened=2/2 stdout=['opened 2/2 required, 1 optional failed']
failed 0/26

$ python maa-alas/plan.py --plan plans/today.example.json --check
接受 1 个计划 / 拒绝 0 个
  通过 PLAN_DAILY_ROUTINE           entry=page_main_white    steps=3
check only, not written

$ python maa-alas/compile.py --check
edges 123 / 编译 125 节点 / 歧义 2 / 跳过 0
tasks 6 / 编译 5 节点 / 未达标 1
  采纳 TASK_COMMISSION_OPEN     support=4 contradict=0
  采纳 TASK_DAILY_OPEN          support=4 contradict=0
  采纳 TASK_DORM_OPEN           support=4 contradict=0
  采纳 TASK_EXERCISE_PREPARE    support=10 contradict=0
  采纳 TASK_ISLAND_PHONE        support=12 contradict=0（窗口自 2026-11-14T11:46:00）
  跳过 TASK_MAIL_CLAIM_ALL      support=0 contradict=0（需 support>=3, contradict=0）
check only, not written
```

`test_plan_run.py` 7 例回归同样 0 失败（`skip`/`home` 再锚定与字符串布尔拒绝未受 v2 影响）。

**限制**

1. `expect_outcome` 只表达“这一步的 outcome 标签”，仍不校验业务完成度；
   `reached` 依旧只代表到达页面（M8 措辞不变）。
2. 台账是本地文件，按本地日期分天；没有时区、没有加锁，多进程并发写同一台账可能丢条目。
3. `repeat` 只重试“到了但 outcome 不符”的情况；硬失败与 `empty` 立即停，不做退避重试。
4. 本次未接真机：v2 只做了源码级验收；`once_per_day` 的端到端效果需在真机跑计划时复核。
5. 由于 outcome 是唯一真值源，`goto` 步需要服务端返回 `outcome`；当前 `maa_goto` 只回
   `ok`/`page`，所以 goto 步会记 `unknown` 并走 `on_fail`。接线前请只用 task 步，或后续
   给 `maa_goto` 补 `outcome` 字段（不在本次改动范围）。

6. **委托入口是状态相关的**：2026-11-14 验收时 `page_reward` 的军事委托变成
   「完成 3 / 进行 1」，按钮从「前往」变成「完成」，`ALAS_UI_REWARD_GOTO_COMMISSION`
   得分 0.000，`TASK_COMMISSION_OPEN` 因此失败。runner 没有点「完成」（属于领取语义），
   只按 `on_fail` 回主界面继续；示例计划已把该步标为 `optional`。委托可再次接取后，
   该步才应恢复为必需。（注：M10 起领取/完成已被授权，此条关于“点完成属禁止语义”的
   旧判断失效，仅保留为当时的验收记录。）

### M10：安全边界调整（2026-11-14 授权）

**授权日期**：2026-11-14（用户明确授权，M10 前置）。

**允许**：领取类动作（`claim` / `receive` / `confirm` / 领取 / 完成，**不含邮件**），以及
出击/战斗相关流程。

**继续禁止**：

- 邮件：任何 `id` / `ref` / `entry` 含 `mail`，`page_mail` 精确匹配，以及
  `TASK_MAIL_CLAIM_ALL`（邮件领取仍不编译：船坞 `389/390`，用户此前要求邮件不动）；
- 购买：`purchase` / `buy` / 购买。
- 实现位置：`plan.py` 的 `FORBIDDEN_TOKENS = ("purchase", "buy", "mail")` +
  `FORBIDDEN_PAGES` / `FORBIDDEN_TASKS`；`plan_run.py` 的 `FORBIDDEN_EXEC` /
  `FORBIDDEN_PAGES_EXEC` / `FORBIDDEN_TASKS_EXEC` 同口径（执行层双保险）。
- `confirm` **没有**被恢复为禁词：确认弹窗属于领取流程，已授权。

**证据口径修正**：`induct_tasks.py` 的 `SUPPORT_OUTCOMES` 收窄为 `("claimed", "reached")`，
`empty` 不再计入 `support`（只进 `outcomes`）。原因是空邮箱连跑会产出大量 `empty`，
足以把邮件任务推过 `support>=3` 闸门；改为只有真正完成后才涨 support。
（M13 的步级 `empty_if_missing` 正是产出这个 `empty` 的途径：节点未出现即 `outcome=empty`、
`ok=true`，且天然不计 support。）

**Python 层与 C++ 层强度不同**：本次只放宽 Python（plan 校验 + plan_run 防御）层。
C++ 的 `recovery_tap_blocked` deny-list 仍保持 5 个词
（`claim` / `confirm` / `purchase` / `buy` / `receive`），只作用于未知页恢复时的中性点击守卫，
**比 Python 层更严**，本次不改（宁严勿松）。

**验收（2026-11-14 实跑，只做源码级）**

| 用例 | 结果 |
| --- | --- |
| 含 `claim` / `receive` / `confirm` 的 ref 与节点 | 通过校验（正例） |
| `goto page_mail` | 拒绝（负例） |
| 改名邮件任务 `TASK_FAKE_MAIL`（含 `ALAS_UI_FAKE_MAIL` 节点） | 拒绝（负例） |
| 含 `purchase` / `buy` 的 ref | 拒绝（负例） |
| `TASK_MAIL_CLAIM_ALL` | 仍拒绝（负例） |
| 改名任务 `TASK_FAKE_SHOP` + 节点 `ALAS_UI_FAKE_PURCHASE` | 被节点扫描拒绝 |
| 3 个 `empty` episode | `support=0`，不编译 |

未连设备，未改动 `tools/alas2maa/out/pipeline/` 下任何产物（`compile.py --check` 仍为
5 个任务、hash `713EE911…`）。

### M11：JSON 表的懒加载与 TTL 卸载（2026-11-14）

**目标**：`maa-mcp` 加载的图相关 JSON 表（`pages.json` / `edges.json` / `local` 节点覆盖）不再
常驻内存，而是按 TTY 自动卸载，空闲时释放派生结构，连设备再自动重新加载。

**新增**：`include/maa_mcp/json_cache.hpp` 一个**设备无关**的缓存——键是绝对路径，值是解析后的
`mjson::Value`；字段 `loaded_at` / `last_used`，时钟可注入（测试用假时钟）。

- `get(path, loader)`：首次通过 `loader` 读盘并解析，之后返回缓存值，每次命中刷新 `last_used`；
- `touch(path)`：刷新 `last_used`（导航活跃期间 `ensure_graph` 会 touch 图表，避免被误卸载）；
- `sweep(now, ttl)`：把 `now - last_used > ttl` 的条目卸出，返回被卸的 path 列表；
- `stats()`：返回 `{path, age_ms}`；`clear()`：全清并返回数量。

**TTL 默认 600000 ms（10 分钟）**，由 `config/mcp.local.json` 的 `cache_ttl_ms` 覆盖（缺省 600000）。

**集成进 `progressive.cpp`**：

- 三个图相关表都走缓存：空闲超过 TTL 时 `sweep` 卸出；若卸的是图表文件，一并清空派生的
  `nav_edges_` / `page_alias_` / `local_nodes_` / `negative_counts_`，内存真正释放，下次导航调用
  重新加载。
- **无独立线程**：每次工具入口（`maa_page` / `maa_click_node` / `maa_goto` / `maa_task`）开头调一次
  `sweep_cache()`，空闲卸载随调用自然发生。
- **只在控制器已连接时加载图相关表**：`ensure_graph(require_connected=true)` 在未连接时直接返回
  清晰错误（`controller not connected: call maa_connect ...`），不加载、不占内存。离线诊断
  `nav_check` 走 `require_connected=false`，照常只读图不碰设备。

**新工具 `maa_cache`**：`{op:"stats"}` 返回 `{loaded:[{path,age_ms}], ttl_ms}`；
`{op:"clear"}` 返回 `{cleared:n}` 并释放派生内存。注册在 `mcp_tools.cpp`。

**验收（2026-11-14 实跑）**

| 用例 | 结果 |
| --- | --- |
| `powershell -ExecutionPolicy Bypass -File maa-mcp/scripts/build.ps1` | exit 0 |
| `json_cache_test.exe` | PASS（假时钟：load / touch / sweep 前后 / clear / reload / 多表仅卸 stale） |
| `recovery_decision_test.exe` | PASS（回归） |
| `maa_cache` `{op:"stats"}` | 返回已加载表与 `ttl_ms` |
| `maa_cache` `{op:"clear"}` | `cleared` 等于已加载数量，派生结构清空 |

未连设备、未改动 `tools/alas2maa/out/pipeline/` 下任何产物；导航/任务语义与 `pages.json` /
`edges.json` 内容不变。

### M12：出击入口（2026-11-14）

**结论：出击页不需要新页面，它已经是 `page_campaign_menu`。**

真机验证（`maa_click_node` + trace）：

```text
page_main_white --ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE--> 出击页
  click ok=true  score=0.943  box=[1132,529,55,28]
  maa_page -> page_campaign_menu  0.996
```

屏幕上标题就是「出击 WEIGH ANCHOR」，含 主线 / 大型作战 / 每日挑战 / 委托任务 / 演习。
所以：

- `page_campaign_menu` 的语义是“出击菜单”，不是“活动菜单”；
- 出击入口复用 `TASK_DAILY_OPEN` / `TASK_EXERCISE_PREPARE` 的第 1 步，不需要新增导航任务；
- 再往下点「主线 / 每日挑战」才会进入地图与开战，属于 M13 的可逆性边界，本轮不碰。

**失败记录**：Trae 的 M12 尝试在 `ALAS_UI_WHITE_MAIN_GOTO_FLEET_WHITE`（编队页）上折返，
没有新增页面；`failed_clicks` 里 14:54 的 BACK 失败截图即这次尝试。

**已固化任务**：`TASK_SORTIE_ENTRY`（`page_main_white → page_campaign_menu`，1 步），
真机 3/3 `reached`（`ep_20261114_154144/49/55`），`support=3 contradict=0`，已编译进
`alas_nav_tasks.json`（编 6 个任务）。

### M13：任务奖励的 `empty_if_missing`（2026-11-14，C++ 已实现并验收）

**背景**：`TASK_MISSION_CLAIM` 的「全部领取」按钮 `ALAS_REWARD_MISSION_MULTI` 只在有已完成
任务时出现。领完后按钮消失，旧的线性链会把“找不到节点”当成机械失败（`failed` →
contradict），每天第二次跑就污染证据。

**proposal 变更**（只改 proposal，未动 C++）：

```json
{
    "node": "ALAS_REWARD_MISSION_MULTI",
    "expect_node": "ALAS_UI_MISSION_CONTINUE",
    "goal": true,
    "reject_if_node": "ALAS_REWARD_MISSION_EMPTY",
    "empty_if_missing": true,
    "intent": "全部领取已完成的每日任务奖励"
}
```

- `empty_if_missing: true`：目标节点不存在时直接返回 `outcome=empty`、`ok=true`，
  不点击、不继续后续步；`goal` / `reject_if_node` 保留，按钮在但游戏侧拒绝时仍走 `rejected`。
- 边界：`empty` 只表示“今天没有可领”，**不计 support**（M10 起）也不写 once_per_day
  台账；只有 `claimed`（出现「获得道具」弹窗并关掉）才涨 support。
- 若节点存在但点击失败，仍按 `goal` 步规则判定 `rejected` / `failed`，不会被 `empty`
  掩盖。

**真机证据（M13 前置观察，2026-11-14）**

- 有可领：点 `ALAS_REWARD_MISSION_MULTI`（全部领取）→ 「获得道具」弹窗，用
  `ALAS_UI_MISSION_CONTINUE` 关闭并回到 `page_mission`；现场截图由验收方保存。
- 无可领：任务页奖励行变成 `0/1` 的「前往」，`ALAS_REWARD_MISSION_MULTI` 探测 0 命中，
  `ALAS_REWARD_MISSION_EMPTY` / 前往按钮可见。

**预期输出**

| 场景 | 结果 |
| --- | --- |
| 有可领 | `ok=true, steps=3, outcome=claimed`（涨 support） |
| 无可领（按钮缺失） | `ok=true, outcome=empty`（不涨 support） |
| 按钮在但游戏拒绝 | `ok=false, outcome=rejected`（不涨 support，不算 contradict） |
| 点击/识别异常 | `ok=false, outcome=failed`（contradict） |

本轮未跑 `task_check`：等 hy3 的 C++ 实现合入后由验收方执行
`python maa-mcp/tests/task_check.py run TASK_MISSION_CLAIM 3`。

### M14：每周任务领取（2026-11-14）

现场：任务页左侧「每周」页签有红点，切过去后 3 条 `COMPLETE` + 右上「全部领取」。

`TASK_WEEKLY_CLAIM`（4 步）：主界面 → 任务页 → 切每周页签 → 全部领取 → 关闭「获得道具」弹窗。

真机：

```text
round1: ok=True steps=4 outcome=claimed  cost=21293ms
episode: ep_20261114_164133
induct: support=1 contradict=0 outcomes.claimed=1
```

未编译：`support=1 < 3`。每周奖励每周才刷新一次，需要跨 3 周才能攒够 3 条 `claimed`；
这期间重复跑会因 `empty_if_missing` 返回 `empty`（不计 support，也不污染 contradict）。

`ALAS_UI_MISSION_CONTINUE` 是本轮新增的本地模板（“点击继续”），
`ALAS_REWARD_MISSION_WEEKLY_RED_DOT` 用于切页签。

### M15：导航任务扩容（2026-11-14）

新增并编译 6 个一跳导航任务：

| 任务 | 链路 | 真机 |
| --- | --- | --- |
| `TASK_DOCK_OPEN` | `page_main_white → page_dock` | 3/3 `reached` |
| `TASK_MISSION_OPEN` | `page_main_white → page_mission` | 3/3 `reached` |
| `TASK_REWARD_OPEN` | `page_main_white → page_reward` | 3/3 `reached` |
| `TASK_FLEET_OPEN` | `page_main_white → page_fleet` | 3/3 `reached` |
| `TASK_DORMMENU_OPEN` | `page_main_white → page_dormmenu` | 3/3 `reached` |
| `TASK_BUILD_OPEN` | `page_main_white → page_build` | 3/3 `reached` |
| `TASK_EVENTLIST_OPEN` | `page_main_white → page_event_list` | 3/3 `reached` |
| `TASK_GUILD_OPEN` | `page_main_white → page_guild` | 3/3 `reached` |
| `TASK_RESHMENU_OPEN` | `page_main_white → page_reshmenu` | 3/3 `reached` |
| `TASK_STORAGE_OPEN` | `page_main_white → page_storage` | 3/3 `reached` |
| `TASK_ARCHIVES_OPEN` | `page_main_white → page_campaign_menu → page_archives` | 3/3 `reached` |
| `TASK_ACADEMY_OPEN` | `page_main_white → page_dormmenu → page_academy` | 3/3 `reached` |
| `TASK_RESEARCH_OPEN` | `page_main_white → page_reshmenu → page_research` | 3/3 `reached` |
| `TASK_MEOWFFICER_OPEN` | `page_main_white → page_dormmenu → page_meowfficer` | 3/3 `reached` |
| `TASK_SHIPYARD_OPEN` | `page_main_white → page_reshmenu → page_shipyard` | 3/3 `reached` |
| `TASK_TACTICAL_OPEN` | `page_main_white → page_reward → page_tactical` | 3/3 `reached` |
| `TASK_BATTLEPASS_OPEN` | `page_main_white → page_reward → page_battle_pass` | 3/3 `reached` |
| `TASK_OS_OPEN` | `page_campaign_menu → page_os` + `exit`: BACK → 确认离开 | 4/4 `reached` |
| `TASK_GAMEROOM_OPEN` | `page_main_white → page_dormmenu → page_academy → page_game_room` | 3/3 `reached` |
| `TASK_CAMPAIGN_OPEN` | `→ page_campaign_menu → page_campaign` | 3/3 `reached` |
| `TASK_EXERCISE_OPEN` | `→ page_campaign_menu → page_exercise` | 3/3 `reached` |
| `TASK_ISLAND_OPEN` | `→ page_dormmenu → page_island` | 3/3 `reached` |
| `TASK_META_OPEN` | `→ page_reshmenu → page_meta` | 3/3 `reached` |
| `TASK_PRIVATEQUARTERS_OPEN` | `→ page_dormmenu → page_private_quarters` | 3/3 `reached` |
| `TASK_MUNITIONS_OPEN` | `→ page_dormmenu → page_academy → page_munitions` | 3/3 `reached`（落点别名 `page_shop`） |

编译结果：31 个任务，两次编译字节一致（SHA256 `91683E52…`）。

**失败记录**：`TASK_ISLANDMAP_OPEN` 的 `ALAS_UI_ISLAND_GOTO_ISLAND_MAP` 在岛屿页 3/3 探测
0 命中（与 manage/order/storage/transport 同属未解锁子页），草稿已删除。
同日追加验证 `island_season` / `island_shop` / `island_technology` 三个入口，均为 3/3
`node not found`（岛屿子页整体未解锁），草稿一并删除；解锁后可复用同一模板重建。

**OS 模态框修复**：`page_os` 的返回会弹「需要暂时离开大型作战么？取消/确定」，`go_home`
不处理该模态框。已在 proposal 加 `exit` 步骤：`ALAS_UI_BACK_ARROW` → `ALAS_HANDLER_POPUP_CONFIRM`
→ 回到 `page_campaign_menu`，随后 4 轮全部 `reached`，`support=4 contradict=0`。

失败记录：`TASK_SHOP_OPEN` 的 `ALAS_UI_WHITE_MAIN_GOTO_SHOP_WHITE` 在白 UI 主界面
探测 0 命中（3/3 failed），说明该节点不适用于当前主界面布局；草稿已删除，未编译。
商店入口需要另找节点或走底部导航，留待后续。

### M16：proposal 静态检查器 `task_lint.py`（2026-11-14）

**用途**：在把 `TASK_*` 交给真机之前离线拦住“节点写错 / 期望页写错 / 链路不连续 /
触碰禁词 / outcome 非法”的坏任务（只读，不连设备，不跑 task_check）。

**检查项**

| 检查 | 规则 |
| --- | --- |
| id | 与文件名（去 `.json`）一致；不含禁词、不在 `TASK_MAIL_CLAIM_ALL` 名单 |
| entry | 必须是 `pages.json` 里的页，且不含禁词 |
| node | 必须在 `out/pipeline/*.json` 节点集合或 `maa-alas/local/nodes.json` 里；`mode: key` 的按键步可无 node |
| expect | `expect` 必须是已知页（`null` 视为未声明）；`expect_node` 必须是已知节点 |
| 链路 | 第 N 步 `expect`（页）应属于第 N+1 步 node 在 `edges.json` 中的来源页；推不出则跳过并计数 |
| 禁词 | `purchase` / `buy` / `mail`（大小写不敏感）+ `TASK_MAIL_CLAIM_ALL`，与 `plan.py` 同口径 |
| outcome | `success_outcome` ∈ {`claimed`, `reached`, `empty`} |

**命令与退出码**

```bash
python maa-alas/task_lint.py --check   # 只报告，不写文件
# 退出码 0 = 全部通过；1 = 至少一个 proposal 有错误
```

**当前结论（2026-11-14，28 个 proposal：通过 27 / 失败 0 / BLOCKED 1）**

- 通过 27 个，覆盖全部导航任务、`TASK_COMMISSION_CLAIM`、`TASK_MISSION_CLAIM`、
  `TASK_WEEKLY_CLAIM`、`TASK_SORTIE_ENTRY` 等。
- `TASK_MAIL_CLAIM_ALL` 输出 **BLOCKED (expected)**：它是故意保留的阻塞证据（邮件任务被
  M10 封禁，`compile.py` 也不会编译）。命中原因仍逐条列出（禁词 id / `entry: page_mail` /
  多个 `ALAS_FREEBIES_MAIL_*` 节点 / 缺 `success_outcome`），但**不计入错误数、不影响
  退出码**。改名邮件任务（如 `TASK_FAKE_MAIL`）仍按普通错误 FAIL，退出码 1。
- 链路检查每条任务 0–3 条可判定；不可判定的相邻步单独计入“跳过”，不误报为错误。

### M18：项目状态面板与 routines 计划集（2026-11-14）

**一条命令看状态**

```bash
python maa-alas/project_status.py --check   # 人类可读；有缺口/断链时退出码 1
python maa-alas/project_status.py --json    # 机器可读（CI/脚本）
```

输出内容：`proposals` 数、`compiled` 数、未达标 proposal 清单（support / contradict / since）、
compiled 缺口清单、proposal 链断裂清单、每个 compiled 任务的 support 矩阵
（support / contradict / reached / claimed / empty / last_ok）、`alas_nav_tasks.json` 的
SHA256、最近 episode 时间（取 `eval/labels_all.jsonl` 文件名时间戳的最大值）、labels 条数。

退出码：**0** = compiled 任务全部 `support>=3 且 contradict=0`、且 proposal 无链断裂；
**1** = 存在 compiled 缺口或断链（`--check` 才会启用该判定）。

**routines 计划集** `plans/`

采用**拆分单计划文件**方案（M18 验收最终形态），每个文件都是 v1/v2 单计划，
`--plan` 直接可用，不需要 `--plan-set`：

```bash
python maa-alas/plan.py --plan plans/daily_nav.json --check
python maa-alas/plan.py --plan plans/sortie_prep.json --check
```

| 计划文件 | 计划 | 步骤 | 验收口径 |
| --- | --- | --- | --- |
| `plans/daily_nav.json` | `PLAN_DAILY_NAV` | `TASK_DAILY_OPEN` → `TASK_MISSION_OPEN` → `TASK_DORM_OPEN`，均 `optional: true` + `on_fail: skip` | 任一页打开失败只跳过，不阻断其余 |
| `plans/sortie_prep.json` | `PLAN_SORTIE_PREP` | `TASK_SORTIE_ENTRY` → `TASK_EXERCISE_OPEN`，`on_fail: stop` | 出击菜单 → 演习页，只导航不开战 |

`--plan-set` 仍保留，用于以后确实需要 `{"plans": [...]}` 多计划容器时：

```bash
python maa-alas/plan.py --plan plans/routines.json --check --plan-set
```

**weekly_claim 暂存**：`plans/pending/weekly_claim.json`（`TASK_WEEKLY_CLAIM`，
once_per_day / on_fail home）不在 `plans/*.json` 扫描范围内。它目前 `support=1 < 3`、
未被 `alas_nav_tasks.json` 编译，`plan.py` 会拒绝，因此暂存在 `pending/`。
等跨周攒够 3 条 `claimed` 并编译后再移回 `plans/`，避免计划目录长期处于拒绝态。

**验收口径**：`plans/*.json` 下每个文件 `plan.py --check` 退出码均为 0。

**maa-mcp/README**：`project_status.py` / `task_lint.py` 是 `maa-alas` 侧的源码检查脚本，
不是 MCP 工具；M18 阶段工具数仍为 26（M19 后 27，M20 后 28）。

### M19：计划执行进入 MCP Server（2026-11-14）

M19 把「跑计划」从 Python 搬进服务端：新增工具 `maa_plan`，由 C++ 直接读
`plans/*.json` 并顺序调用内部的 `maa_task` / `maa_goto`，不再 shell 到 Python。
`maa-alas/plan.py` 与 `maa-mcp/tests/plan_run.py` 保留为**调试入口**（手工排障、对照输出），
生产执行以 `maa_plan` 为准。

**参数**

| 参数 | 说明 |
| --- | --- |
| `plan` | 计划文件路径；可指向单计划文件或多计划容器。省略时按 `plan_id` 在 `plans/*.json` 中查找 |
| `plan_id` | 计划 id（如 `PLAN_DAILY_NAV`）；只给 `plan_id` 时扫描 `plans` 目录；容器含多个计划时必须用它选择 |
| `session_note` | 写入每次 `maa_task` / `maa_goto` intent 的备注 |
| `once_per_day` | 为 `true` 时本次所有步骤都按天去重（叠加 step 自身的 `once_per_day`） |

`plan` 与 `plan_id` 至少给一个。当前仓库的 `plans/` 是 M18 拆分后的单计划文件
（`daily_nav.json` / `sortie_prep.json`；`weekly_claim.json` 暂存 `plans/pending/`）；
若放回 `plans/routines.json` 这类 `{"plans": [...]}` 容器，`maa_plan` 同样直接支持。

**返回**

```json
{
  "ok": true,
  "plan": "PLAN_DAILY_NAV",
  "steps": [{ "ref": "TASK_DAILY_OPEN", "outcome": "reached", "page": "page_daily" }],
  "passed": 0,
  "required_total": 0,
  "ledger_skipped": 0,
  "all_skipped": false,
  "note": "no required steps (all optional); ok is true by definition"
}
```

汇总口径：

- `passed` 只统计真正命中 `expect_outcome` 的 required 步。
- 台账跳过的 required 步不计入 `passed`，但视为“今天已完成”，参与 `ok` 判定：
  **`ok = (passed + skipped_required == required_total)`**。
- 同一天第二次运行同一 `once_per_day` 计划时，所有步骤都是 `skipped`：
  `passed=0`、`ledger_skipped=N`、`all_skipped=true`、`ok=true`（幂等成功）。
- `required_total == 0`（全 optional）：`ok` 恒为 true，并用 `note`
  说明“没有 required 步”。
- `steps` 中未执行的步骤记 `outcome=not_run`，台账命中的步骤记 `outcome=skipped`，
  两者都不计入 `passed`。

**校验（与 `plan.py` 同口径）**

- 容器兼容 `{"plans": [...]}` 与 `{"plans": {id: plan}}`；单计划文件直接解析。
- 顶层键白名单 `id/title/created/entry/steps`，step 键白名单
  `kind/ref/optional/on_fail/expect_outcome/repeat/once_per_day`。
- `entry` / `goto ref` 必须存在于 `graph/pages.json`；`task ref` 必须是
  `tools/alas2maa/out/pipeline/alas_nav_tasks.json` 的已编译成员。
- 禁词 `purchase / buy / mail`（大小写不敏感）与显式名单
  `page_mail` / `TASK_MAIL_CLAIM_ALL`；还会扫描 proposal 的
  `node / expect / expect_node / expect_any / exit / empty_check`，挡住改名后的购买类任务。
- `expect_outcome ∈ {reached, claimed, empty}`；`repeat ∈ 1..5`；
  `optional` / `once_per_day` 必须是 JSON 布尔（字符串 `"false"` 直接拒绝）。

**执行语义（v1/v2 保持不变）**

- 每次尝试前先 `maa_goto page_main_white` 回锚点；`on_fail=skip/home` 失败后再回主界面，
  回不去则中断计划；`home` 时若下一步是 task 且 entry 不是主界面，会先导航到其 entry。
- `repeat`：命中 `expect_outcome` 即停；`empty` 提前停且不算完成；`failed/blocked/unknown`
  硬失败提前停；其它已知 outcome 不匹配时重试。
- `outcome` 是唯一真值源：`maa_task` 没给 outcome 一律记 `unknown`；`maa_goto` 本身不产出
  业务 outcome，这里按 `ok` 映射为 `reached` / `failed`（这是与 Python runner 的唯一差异，
  Python 侧 goto 步会落到 `unknown`）。

**台账**

- 路径：计划文件同级的 `ledger/.plan-ledger.json`（`plans/daily_nav.json` →
  `plans/ledger/.plan-ledger.json`），与 `plan.py` 共用同一份台账。
- 键：`date|plan|step_index|ref`（step_index 从 0 开始，日期取服务端本地时区）。
- 只有命中 `expect_outcome` 才写；`empty` 不写；`once_per_day=false` 不写。
- 原子写：先写 `<name>.tmp`，再用替换语义落盘（Windows 用 `MoveFileExW`）。
- 损坏/结构非法时 fail-closed：在连接设备之前直接返回错误，绝不把损坏台账当成空台账。

**验证**

```powershell
# 纯单测（schema / 禁词 / 成员 / v1 兼容 / 台账）
g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/plan_schema_test.cpp -o maa-mcp/build/plan_schema_test.exe
maa-mcp/build/plan_schema_test.exe
# build.ps1 已内置编译并运行该测试
powershell -File maa-mcp/scripts/build.ps1
```

设备无关的 `dbg`/mock 冒烟（`tests/mock/MaaFramework.dll`）覆盖：禁词拒绝、容器缺
`plan_id`、台账 SKIPPED、真实 `maa_task` 失败路径、`plans/daily_nav.json` 与容器选择；
真机执行未在本里程碑验证。

### M20：服务端看守 `maa_watch`（2026-11-14）

**场景**：每日/委托刷新（`TASK_COMMISSION_CLAIM` / `TASK_MISSION_CLAIM`）过去依赖外部
Python 守护进程每 5 分钟探测一次。现在服务端内建 `maa_watch`：按间隔重试计划或任务，
命中条件或到达截止时间自动停止。**内部 watch 优先，外部脚本只作兜底**——两者不要同时
盯同一目标，避免重复领取。

**参数**

| 参数 | 说明 |
| --- | --- |
| `op` | `start` / `status` / `stop` / `list`，默认 `status` |
| `plan` | 计划文件路径（与 `task` 二选一），走 `maa_plan` 同一套校验与台账 |
| `task` | 任务 id（与 `plan` 二选一），如 `TASK_COMMISSION_CLAIM` |
| `interval_ms` | 重试间隔，默认 `300000`（5 分钟），下限 100ms |
| `deadline_ms` | 最长等待，默认 `21600000`（6 小时） |
| `stop_on` | `claimed` / `reached` / `empty` / `any_success`，默认 `any_success` |
| `dry_run` | `true` 时只跑一次“空尝试”并立即停止，不碰设备（用于验证启动链路） |
| `id` | `status` / `stop` 指定 watch；省略时取当前 watch |

**返回**

`start` 返回 `{ok, watch}`；`status` 返回
`{id, plan, task, started_at, attempts, running, last_outcome, last_page, stopped, stop_reason, next_run_ms}`；
`stop` 返回停止后的同一结构（`ok=true`）；`list` 返回 `{count, watches:[...]}`。
`attempts` 在设备调用开始前就 +1，进行中时 `running=true`、`last_outcome="running"`，
所以长步骤期间 `status` 也能实时看到进度；`next_run_ms` 从本次尝试开始计时
（`0`=立即，`-1`=已停止）。`dry_run` 的目标只校验启动参数，不执行设备步骤。

**停止规则**

- 首次尝试在 `start` 后立即开始（`attempts` 在执行前就 +1，`running=true`），
  之后每隔 `interval_ms` 一次。
- 计划中**任一 step** 的 outcome 命中 `stop_on` 即停；`any_success` = `claimed/reached/empty`。
- 到达 `started_at + deadline_ms` 停止，不再产生新尝试（进行中的那次会跑完）。
- 计划因台账返回 `all_skipped=true` 时停止，`stop_reason=ledger_skipped`（今天已完成，
  不再空等到截止）。
- 校验/台账/设备调用错误时停止，`stop_reason=error: ...`，避免无效循环。
- `stop` 置停止标志并 **join** 后台线程；服务正常退出时析构同样 join，线程不悬挂。
  正在执行的设备调用不会被强杀，`stop` 会等它返回。

**安全边界**

- **单设备锁**：同一时刻只允许一个 watch，第二个 `start` 返回 `{ok:false, busy:true, active:<id>}`。
- 启动前拒绝 `purchase / buy / mail` 与 `TASK_MAIL_CLAIM_ALL`；计划本身在每次尝试时仍走
  `plan_schema` 全量校验（entry 页、已编译成员、proposal 节点扫描）。
- watch 运行期间不要同时手工调用设备类工具（`maa_task` / `maa_plan` / `maa_goto` 等）：
  二者共享同一个 `Progressive`，watch 不会与手工调用互相加锁。
- 每次尝试都会在活动 episode 里追加一条 `watch <id> attempt N outcome X` 的 note；
  `intent` 同样带 watch id。没有活动 episode 时 note 自动跳过。

**台账**：`plan` 模式复用 `maa_plan` 的 `once_per_day` 台账；命中 `claimed` 后写入，
同一天再次启动会直接 `all_skipped` 并停止，不会重复领取。`task` 模式没有台账，
需要去重时请用计划。

**验证**：`tests/watch_policy_test.cpp` 用假时钟覆盖间隔、截止、`stop_on` 与 busy；
`build.ps1` 编译并运行。mock/dbg 冒烟覆盖 dry_run、busy、status/stop/list、task 模式与
禁词拒绝；真机看守未在源码环境验证。

### M22：覆盖率 / 缺口报告 `coverage.py`（2026-11-14）

**用途**：只读汇总“页面有没有任务覆盖、任务为什么没编译、证据有多新”，不连设备、不改任何输入。

**输入**（全部只读）：`tools/alas2maa/out/pipeline/alas_nav_classify.json`、
`maa-alas/graph/pages.json`、`maa-alas/graph/edges.json`、`maa-alas/tasks/proposals/*.json`、
`tools/alas2maa/out/pipeline/alas_nav_tasks.json`、`maa-alas/eval/labels_all.jsonl`。

**命令**

```powershell
python maa-alas/coverage.py                              # 人类可读
python maa-alas/coverage.py --json                       # 机器可读（含 check.issues）
python maa-alas/coverage.py --markdown docs/coverage.md  # 生成报告文件
python maa-alas/coverage.py --check                      # 有阻断缺口时退出码 1
```

**退出码**：`0` 无阻断；`1` 存在“可达但无任务覆盖（missing_task）”或“compiled 但 support<3”；
`2` 输入文件读取失败。`--json` 的 `check.ok` / `check.issues` 与退出码同义。
`unreachable`（图中无路径的锁定/无入口页）**不计入失败**。

**可达性口径**：从 `page_main_white` 出发，只用 `edges.json` 里 `ambiguous=false` 且
`to` 只有一个元素的单义边做 BFS；歧义边与多落点边不参与。

**当前摘要（2026-11-14）**

- 页面覆盖 **33/53**；未覆盖 20 = **missing_task 11** + **unreachable 9**。
- missing_task（可达但无任务，计入失败）：`page_island_manage`、`page_island_map`、
  `page_island_order`、`page_island_season`、`page_island_shop`、`page_island_storage`、
  `page_island_technology`、`page_island_transport`、`page_main`、`page_shop`、`page_supply_pack`。
- unreachable（图中无路径，不计失败）：`page_channel`、`page_coalition`、`page_event`、
  `page_hospital`、`page_raid`、`page_rpg_city`、`page_rpg_stage`、`page_rpg_story`、`page_sp`。
- 任务证据：proposals **35** / compiled **31** / 未编译 **4** / compiled 缺口 **0**。
- 未编译：`TASK_COMMISSION_CLAIM`（contradict=6）、`TASK_MAIL_CLAIM_ALL`（禁词 + 缺 outcome）、
  `TASK_MISSION_CLAIM`（contradict=1）、`TASK_WEEKLY_CLAIM`（support=1）。
- 因此当前 `--check` 退出码为 **1**，只剩 11 个真实缺口；此前混在里面的 9 个锁定页已不计。
- 最新报告：[`docs/coverage.md`](coverage.md)（每次运行 `--markdown` 覆盖生成）。

**测试**：`maa-alas/tests/test_coverage.py`（4 例：全通过、可达无任务、不可达不计失败、
compiled support 缺口），纯临时目录假数据，不读真实仓库、不碰设备。

### M24：`maa_task` 离线 dry-run 校验（2026-11-15，source-only）

**为什么**：CI / 离线环境没有模拟器，但每次改 `tasks/proposals/*.json` 或重建
`tools/alas2maa/out/pipeline` 后，仍要能检查「提议里的节点/页面名是否还在、导航链是否还通」。
真跑一次 `maa_task` 要先 `maa_connect` → `maa_goto entry` → 逐步点击，设备离线时做不到。
`dry_run:true` 把校验从「靠真机跑一遍」变成「只读源数据算一遍」：**控制器不可用也能用，且永远
不连 / 不分类 / 不点击**。

**实现分层**：纯逻辑在 `include/maa_mcp/task_validation.hpp`（只依赖 `json.hpp` + 标准库），
`Progressive::task` 的 dry_run 分支负责读盘（proposal / `pages.json` / `edges.json` /
`local/nodes.json` / `pipeline/*.json`，其中图表用 `ensure_graph(err, false)` 在没有设备时加载）
后调用同一套 `validate()`；`tests/task_dry_run_test.cpp` 用内存 fixture 调的还是这套 helper。
所以单测与服务端结果口径一致，都不需要设备。

**校验内容**

- 解析 proposal 的 `id` / `entry` / `success_outcome` / `steps` / `exit`（`dir` 是调用参数）；
- 每个 `step.node` 必须存在于「资源包 pipeline 节点 ∪ `local/nodes.json`」；
- `step.expect` 必须是 `pages.json` 里的已知页名；`expect_node` / `expect_any` 必须是已知节点/页名；
- `entry` 必须是已知页（`entry_reachable`）；
- 链路可达性：任务步是「从当前页单击一下」，不调 `maa_goto`。对有 `expect` 页的步，要求
  `edges.json` 里存在 `button == node`、`from == 上一页`、`to` 含 `expect` 的可机械执行边；
  第 1 步从 `entry` 起，第 N 步从第 N-1 步的 `expect` 起。逐行回报
  `{index, node, expect, reachable_from_previous}`。

**返回**：`{ok, dry_run:true, task, entry, steps:[...], issues:[...], route_ok, entry_reachable}`。
`ok=false` **只**表示校验失败（节点/页面名非法、链路断点、提议缺失/解析失败）；**没有设备错误**——
校验结果一律写在 JSON 里，`err` 始终为空，因此不会触发 MCP 的 `isError`。`route_ok` 是链路可行性汇总。

**用法**（`maa_task` 工具，stdio JSON-RPC，无需 `maa_connect`）：

```json
{"name": "maa_task", "arguments": {"id": "TASK_DAILY_OPEN", "dry_run": true}}
```

```json
{"name": "maa_task", "arguments": {"id": "TASK_EXERCISE_BAD", "dir": "maa-mcp/tests/fixtures/proposals", "dry_run": true}}
```

`resource_path` 可选：显式指定资源包根（含 `pipeline/`），省略时从仓库根自动定位
`tools/alas2maa/out/pipeline`。`build.ps1` 会编译并运行 `task_dry_run_test`（PASS）。

**局限**

- 只读源数据：节点名来自磁盘上的 pipeline JSON 与 `local/nodes.json`，**不**查询框架已加载的
  `MaaResourceGetNodeData`；模板图是否被改、阈值是否过时、实况能不能命中，都不在校验范围内。
- `entry_reachable` 只表示「entry 是已知页」，不等于「能从任意当前页机械导航到它」；任务本身要求
  调用方先 `maa_goto entry`。
- 链路判断用的是 `ensure_graph` 筛过的可机械执行边（declared / mechanized）。按钮不在 `edges.json`、
  或该步用 `expect_node` / `expect_any` / `mode=key` 验证（没有 `expect` 页）时，nav 图无法推断，
  按「不矛盾」处理、不算失败——因此 dry-run 是导航型任务的门禁，不是领取类任务的完整语义校验
  （与 `task_lint.py` 「推不出来就跳过」的口径一致）。
- `success_outcome` 会解析但**不**作为硬校验（沿用既有 task 语义）；本工具不改动真机运行的
  导航 / 任务行为，也不写 pages / edges / proposals。

### M25：商店入口模板修复（2026-11-16）

hy4 离线分析结论：入口在 `page_main_white` 左下角，3/3 0 命中是 **ALAS 旧模板缺「限时上架」角标**，不是入口缺失。

修复：从 `failed_clicks/20261114_170254_...png` 裁 `shop_go.png`（146×47，离线匹配 0.99995），
在 `local/nodes.json` 覆盖 `ALAS_UI_WHITE_MAIN_GOTO_SHOP_WHITE`（roi `[0,626,194,94]`，
target `[18,656,146,47]`，阈值 0.9），`sync_local` 后真机 **3/3 reached**。

`evidence_since = 2026-11-16T10:40:00` 排除模板修复前的 3 条失败，窗口内 `support=3 contradict=0`，
已编译（任务数 31 → 32）。

同日真机领取：`TASK_MISSION_CLAIM`（窗口自 00:00）`claimed` +1、`contradict=0`、support=2；
`TASK_WEEKLY_CLAIM` 新周 `claimed` +1、support=2。两者都还差 1 条。

### M26：CLI 端到端测试（2026-11-16）

`maa-alas/tests/test_cli_e2e.py` 用真实 subprocess 调 `maa-alas/cli.py`（不连设备），6 个用例覆盖 status / lint / plan-check（单计划通过、pending 周领取被拒）/ compile-check / 未知子命令。
退出码口径：成功 0（status / lint / daily_nav / compile-check）、校验失败 1（weekly_claim，support=1）、自身参数错误 2（invalid choice）。
父/子进程固定 UTF-8（`PYTHONIOENCODING=utf-8` 加 `encoding="utf-8"`、`errors="replace"`），并断言输出无 `\ufffd`，避免 Windows 默认 GBK 在中文上崩溃。
命令：`python maa-alas/tests/test_cli_e2e.py` → 6 tests OK。

### M28：全任务 dry-run（2026-11-16）

`maa-mcp/tests/dry_run_check.py` 从 `tools/alas2maa/out/pipeline/alas_nav_tasks.json` 遍历全部已编译任务，逐个调 `maa_task` 的 dry_run（source-only）。
不给 `--resource` / `--config`，只给 `--framework-dir` 指向 build.ps1 产出的 mock MaaFramework.dll：session.load 成功但不 `maa_connect`、零设备依赖。
通过判据为 `dry_run && ok && route_ok` 且 issues 为空；末尾另验坏 fixture `TASK_EXERCISE_BAD` 必须 `ok=false / route_ok=false` 且有 issues，否则整体不算过。
命令：先 `scripts/build.ps1`，再 `python maa-mcp/tests/dry_run_check.py`；全通过且坏 fixture 被拒 → 退出 0，否则 1，缺 exe 或任务 JSON → 2。
当前结果：32/32（2026-11-16，随编译任务数变化）。

### M29：离线计划模拟 `--simulate`（2026-11-16，source-only）

**为什么**：模拟器 / MCP Server 离线时，改完 `plans/*.json` 或重建图之后，仍要能回答
「这个计划每一步会落在哪个页面、从当前页走不走得到」。真跑一遍需要 `maa_connect` →
`maa_goto` / `maa_task`，离线做不到。`--simulate` 把这件事变成**只读源数据算一遍**：
不连设备、不分类、不点击、不写盘，也不改 `--check` / 编译（compile）的任何行为。

**输入（全部只读）**

| 数据 | 用途 |
| --- | --- |
| `maa-alas/graph/edges.json` | BFS 路径；只取 `ambiguous:false` 且 `to` 单落点的单义边（与 `coverage.py` 可达性口径一致） |
| `maa-alas/graph/pages.json` | `alias_of` 别名归一化（`page_main` → `page_main_white` 等），对齐 `maa_goto`「同一别名组即算到达」 |
| `maa-alas/tasks/proposals/*.json` | 解析引用任务：取 `entry` 与最后一步 `expect` |
| `tools/alas2maa/out/pipeline/alas_nav_tasks.json` | 已编译任务集合，验证 task 引用确实编译过 |

不读 `pages/edges/proposals` 之外的东西，不写其中任何一个。

**逐步口径**

| step kind | `to`（落点） | `route_steps` |
| --- | --- | --- |
| `task` | 提议 `steps` 里最后一步的 `expect`（无则退到 `exit` 的 `expect`，再无则 `success_outcome` 兜底）；并校验该任务在 `alas_nav_tasks.json` 中已编译 | 从当前页到**任务 entry** 的 BFS 边数；entry 等于当前页为 `0` |
| `goto` | `ref` 目标页 | 从当前页到目标页的 BFS 边数；同页为 `0` |

`current` 从 `plan.entry` 起，每步取该步的 `to` 作为下一步的 `from`，据此串起整条计划。
task 步的「链入」检查就是「任务 entry 是否等于当前页、或图上有没有到它的路径」；
任务内部 `steps` 把落点从 entry 带到 `to`，这部分已在编译产物里验证过，模拟不再展开。
`optional` / `on_fail` / `once_per_day` **不改变模拟结果**，只在每个 `simulated` 条目里原样回显
（缺省分别为 `false` / `stop` / `false`）。

**输出与退出码**（以 `plans/daily_nav.json` 为例的输出形态）

```json
{
  "ok": true,
  "plan": "PLAN_DAILY_NAV",
  "simulated": [
    {"kind": "task", "ref": "TASK_DAILY_OPEN", "from": "page_main_white",
     "to": "page_daily", "route_steps": 0,
     "optional": true, "on_fail": "skip", "once_per_day": false},
    {"kind": "task", "ref": "TASK_MISSION_OPEN", "from": "page_daily",
     "to": "page_mission", "route_steps": 1,
     "optional": true, "on_fail": "skip", "once_per_day": false},
    {"kind": "task", "ref": "TASK_DORM_OPEN", "from": "page_mission",
     "to": "page_dorm", "route_steps": 1,
     "optional": true, "on_fail": "skip", "once_per_day": false}
  ],
  "issues": [],
  "unreachable": []
}
```

- `ok = (issues 空 且 unreachable 空)`；CLI **退出码 1** 当且仅当任一计划有 `issues` 或 `unreachable`。
- `issues`：引用了不存在的提议、任务未在 `alas_nav_tasks.json` 编译、落点取不到页面、未知 `kind`。
- `unreachable`：BFS 无路径（goto 目标 / 任务 entry 到不了），逐条带 `index / kind / ref / from / to / reason`。
- 无路时该步 `route_steps = -1`，仍继续预测后续步（按「runner 最终会到达该落点」推进 `current`）。
- `--plan-set` 的 `{"plans": [...]}` 容器同样可用：每个计划打印一个 JSON 对象（换行分隔），
  任一计划失败则整体退出 1。`--simulate` 与 `--check` 同时给出时以模拟为准，仍不写盘。

**验证命令**（只读，离线可执行）

```powershell
python -m py_compile maa-alas/plan.py maa-alas/tests/test_plan_simulate.py
python maa-alas/tests/test_plan_simulate.py
python maa-alas/plan.py --plan plans/daily_nav.json --simulate
python maa-alas/plan.py --plan maa-alas/tests/fixtures/plans/plan_uncompiled_task.json --simulate
```

最后一条是失败样例：`TASK_WEEKLY_CLAIM` 未编译，`issues` 非空、退出码 1。
`maa-alas/tests/test_plan_simulate.py` 用纯临时目录 fixture 覆盖 3 类：合法计划路线、
缺失任务、不可达目标，不读真实仓库、不碰设备。

**限制**

- 只读静态数据：模板是否过期、按钮点不点得动、当期活动开没开，都不在模拟范围内
  （与 M24 dry-run 同边界）。
- 歧义边（活动入口）落点由游戏状态决定，不计入 BFS；因此含歧义边目标的 goto 会判
  `unreachable`，这是「静态图无法保证到达」，不是图缺边。
- `success_outcome` 兜底只在提议完全没有页面 `expect` 时触发，得到的是 outcome 标签而非页名，
  会记一条 issue；当前已编译任务都有末步 `expect`，不会走到该分支。

## 10. 边界：明确不做

- **不转任务脚本的决策逻辑**：`module/*/<task>.py` 的 while / 计数 / 异常重试不翻译，只把验证过的线性链固化成 `TASK_*`；
- **不做战斗内决策**：血量判断、阵型、撤退一律留给 AI 或独立模块；
- **不做多账号调度**：`meta.json` 只记 `account` 字段，编排在外部；
- **不做 OCR 语义**：`expected` 原样保留，语义理解交给 AI；
- **不改 `maa-mcp` 现有工具的行为**（设计稿写 19 个，现有 28 个）：新增工具与旧工具并存，旧工具保持可自由点击；坐标点击不写 trace。

## 11. 风险

| 风险 | 触发条件 | 应对 |
| --- | --- | --- |
| 分类器误判 | 旧 UI 残留、加载动画未结束 | 分类前固定 `wait` 300 ms + 连续两次判定一致才采信 |
| 模板过时 | 游戏改版 | `drift ≥ 15px` 主动降级，不静默点错 |
| 误晋升 | AI 兜底成功被当成机械成功 | 只有 `source:mech` 的步计入 `support`；`source:ai` 只计 `observed` |
| 循环爆炸 | 导航闭环 | `max_hit` + 检查 `after.page`，不看任务返回值 |
| 截图爆盘 | 长任务 | 300 MB 上限 + 机械成功步剪枝 |
| 多服坐标漂移 | 切 `--server` | `graph` 按服分目录，不共用 `evidence` |

## 12. 附录：走通「演习」（真机实测）

一个 episode 的 `trace.jsonl` 摘录：

```text
step 1  click  node=ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE  box=[1132,529,55,28]
               before=page_main_white(0.943)  after=page_campaign_menu(0.996)  ok
step 2  click  node=ALAS_UI_CAMPAIGN_MENU_GOTO_EXERCISE     box=[1011,586,95,52]
               before=page_campaign_menu(0.996)  after=page_exercise(0.966)  ok
step 3  click  node=ALAS_EXERCISE_NEW_OPPONENT              box=[1065,340,139,42]
               before=page_exercise(0.966)  after=page_exercise(0.892)  ok
step 4  click  node=ALAS_EXERCISE_OPPONENT_0_0              box=[104,77,212,304]
               before=page_exercise(0.892)  after=page_exercise_prepare(0.987)  ok
```

`induct.py` 从 6 个 episode / 24 步归纳出 4 条边（`support=6`、`contradict=0`）：

```json
[
  { "from": "page_main_white", "button": "ALAS_UI_WHITE_MAIN_GOTO_CAMPAIGN_WHITE", "to": ["page_campaign_menu"], "support": 6 },
  { "from": "page_campaign_menu", "button": "ALAS_UI_CAMPAIGN_MENU_GOTO_EXERCISE", "to": ["page_exercise"], "support": 6 },
  { "from": "page_exercise", "button": "ALAS_EXERCISE_NEW_OPPONENT", "to": ["page_exercise"], "support": 6 },
  { "from": "page_exercise", "button": "ALAS_EXERCISE_OPPONENT_0_0", "to": ["page_exercise_prepare"], "support": 6 }
]
```

`support=6` 已过 `confirmed` 阈值，但离 `mechanized` 的「成功 5 次且失败 0 次」还缺独立场景覆盖——
同一段链路连跑 6 次只是重复而非多样化，M1 的 `induct.py` 需要按 episode 去重计数，否则会自我强化。

第三、四条边构成自环 + 出边，正好用来验证「一个页面上多个按钮」不产生歧义；`compile.py` 会为它们生成：

```json
"NAV_STEP_page_exercise_to_prepare": {
  "recognition": "DirectHit", "roi": [0, 0, 0, 0],
  "action": "Click", "target": [104, 77, 212, 304],
  "pre_delay": 200, "next": ["PAGE_CLASSIFY"]
}
```

此后 `maa_goto(page_exercise_prepare)` 走机械路径，AI 不再参与；直到某次 `PAGE_CLASSIFY` 不再命中 `page_exercise_prepare`，该边降级回 `confirmed`。

