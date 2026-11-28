# PAGE 分类器 53 页性能分析

日期：2026-11-20　范围：只读（未改代码/pipeline/graph，未开设备）
代码根：`F:\Project\maaproject\maa-mcp`、`F:\Project\maaproject\maa-alas`、`F:\Project\maaproject\MaaFramework`

> 结论先行：`PAGE_CLASSIFY` 确实是 53 页顺序匹配、命中即停。但仓库 trace 显示，你给的 24 步（`maa-alas/episodes/ep_20261112_*` 共 6 个 episode）命中位次只有 0–6，模板匹配只占 ~0.2s，4.3s 主体是 4 次截图 + 点击 + settle 的固定开销；邻居优先对这批数据几乎无收益。详见第四节。

## 一、53 页的模板资产现状

模板资源根：`tools/alas2maa/out/image/`（pipeline 的 `template` 是相对该目录的路径）。

| # | page 名 | priority | template | roi | threshold |
|---|---|---|---|---|---|
| 1 | page_main_white | 0 | alas/ui_white/MAIN_GOTO_CAMPAIGN_WHITE.png | 1072,469,175,148 | 0.85 |
| 2 | page_main | 1 | alas/ui/MAIN_GOTO_FLEET.png | 799,312,197,158 | 0.85 |
| 3 | page_fleet | 2 | alas/ui/FLEET_CHECK.png | 984,581,319,169 | 0.85 |
| 4 | page_campaign_menu | 3 | alas/ui/CAMPAIGN_MENU_CHECK.png | 295,379,266,187 | 0.85 |
| 5 | page_campaign | 4 | alas/ui/CAMPAIGN_CHECK.png | 113,18,141,140 | 0.85 |
| 6 | page_exercise | 5 | alas/ui/EXERCISE_CHECK.png | 1005,280,259,162 | 0.85 |
| 7 | page_exercise_prepare | 6 | alas/exercise/EXERCISE_PREPARATION.png | 513,509,258,120 | 0.85 |
| 8 | page_daily | 217 | alas/ui/DAILY_CHECK.png | 0,596,157,154 | 0.85 |
| 9 | page_event | 223 | alas/ui/EVENT_CHECK.png | 63,3,203,166 | 0.85 |
| 10 | page_sp | 230 | alas/ui/SP_CHECK.png | 63,3,203,166 | 0.85 |
| 11 | page_coalition | 266 | alas/coalition/HORROR_COALITION_CHECK.png | 144,0,166,141 | 0.85 |
| 12 | page_os | 272 | alas/ui/OS_CHECK.png | 553,0,134,124 | 0.85 |
| 13 | page_archives | 278 | alas/ui/WAR_ARCHIVES_CHECK.png | 35,0,139,149 | 0.85 |
| 14 | page_reward | 283 | alas/ui/REWARD_CHECK.png | 159,47,168,171 | 0.85 |
| 15 | page_mission | 289 | alas/ui/MISSION_CHECK.png | 60,0,173,130 | 0.85 |
| 16 | page_guild | 295 | alas/ui/GUILD_CHECK.png | 61,0,198,129 | 0.85 |
| 17 | page_commission | 302 | alas/ui/COMMISSION_CHECK.png | 62,0,173,129 | 0.85 |
| 18 | page_tactical | 309 | alas/ui/TACTICAL_CHECK.png | 62,0,229,128 | 0.85 |
| 19 | page_battle_pass | 315 | local/battle_pass.png | 90,0,180,70 | 0.8 |
| 20 | page_event_list | 320 | alas/ui/EVENT_LIST_CHECK.png | 63,0,229,129 | 0.85 |
| 21 | page_raid | 333 | alas/ui/RAID_CHECK_20260827.png | 71,0,197,133 | 0.85 |
| 22 | page_shipyard | 338 | alas/ui/SHIPYARD_CHECK.png | 0,71,172,137 | 0.85 |
| 23 | page_dock | 339 | alas/retire/DOCK_CHECK.png | 61,0,174,129 | 0.85 |
| 24 | page_research | 346 | alas/ui/RESEARCH_CHECK.png | 58,0,172,129 | 0.85 |
| 25 | page_meta | 354 | alas/ui/META_CHECK.png | 60,0,209,125 | 0.85 |
| 26 | page_storage | 358 | alas/ui/STORAGE_CHECK.png | 60,0,175,130 | 0.85 |
| 27 | page_reshmenu | 364 | alas/ui/RESHMENU_CHECK.png | 61,0,173,129 | 0.85 |
| 28 | page_dormmenu | 373 | alas/ui/DORMMENU_CHECK.png | 201,427,193,220 | 0.85 |
| 29 | page_dorm | 380 | alas/ui/DORM_CHECK.png | 889,540,176,174 | 0.85 |
| 30 | page_meowfficer | 385 | alas/ui/MEOWFFICER_CHECK.png | 82,0,190,128 | 0.85 |
| 31 | page_academy | 390 | alas/ui/ACADEMY_CHECK.png | 61,0,174,129 | 0.85 |
| 32 | page_private_quarters | 395 | local/private_quarters.png | 80,0,280,70 | 0.8 |
| 33 | page_island | 400 | alas/ui/ISLAND_CHECK.png | 1148,0,160,154 | 0.85 |
| 34 | page_island_shop | 403 | alas/ui/ISLAND_SHOP_CHECK.png | 934,0,142,136 | 0.85 |
| 35 | page_island_map | 407 | alas/ui/ISLAND_MAP_CHECK.png | 64,0,213,136 | 0.85 |
| 36 | page_island_season | 411 | alas/ui/ISLAND_SEASON_CHECK.png | 64,0,192,136 | 0.85 |
| 37 | page_island_technology | 415 | alas/ui/ISLAND_TECHNOLOGY_CHECK.png | 64,0,214,135 | 0.85 |
| 38 | page_island_phone | 419 | alas/ui/ISLAND_PHONE_CHECK.png | 973,578,167,166 | 0.85 |
| 39 | page_island_order | 424 | alas/ui/ISLAND_ORDER_CHECK.png | 65,0,215,136 | 0.85 |
| 40 | page_island_transport | 428 | alas/ui/ISLAND_TRANSPORT_CHECK.png | 142,75,290,167 | 0.85 |
| 41 | page_island_storage | 432 | alas/ui/ISLAND_STORAGE_CHECK.png | 101,39,154,138 | 0.85 |
| 42 | page_island_manage | 436 | alas/ui/ISLAND_MANAGE_CHECK.png | 63,0,215,134 | 0.85 |
| 43 | page_game_room | 441 | alas/ui/GAME_ROOM_CHECK.png | 923,0,159,143 | 0.85 |
| 44 | page_shop | 446 | alas/ui/SHOP_CHECK.png | 89,0,163,134 | 0.8 |
| 45 | page_munitions | 452 | alas/ui/MUNITIONS_CHECK.png | 0,301,164,154 | 0.85 |
| 46 | page_supply_pack | 459 | alas/ui/SUPPLY_PACK_CHECK.png | 0,172,164,153 | 0.85 |
| 47 | page_build | 464 | alas/ui/BUILD_CHECK.png | 61,0,174,130 | 0.85 |
| 48 | page_mail | 470 | alas/ui_white/MAIL_CHECK.png | 81,0,160,131 | 0.7 |
| 49 | page_channel | 479 | alas/ui/CHANNEL_CHECK.png | 725,601,159,149 | 0.85 |
| 50 | page_rpg_stage | 483 | alas/raid/RPG_GOTO_STORY.png | 0,431,145,145 | 0.85 |
| 51 | page_rpg_story | 484 | alas/raid/RPG_GOTO_STAGE.png | 0,435,145,145 | 0.85 |
| 52 | page_rpg_city | 496 | alas/raid/RPG_LEAVE_CITY.png | 628,582,143,142 | 0.85 |
| 53 | page_hospital | 504 | alas/event_hospital/HOSIPITAL_CHECK.png | 0,0,157,150 | 0.85 |

（另有 `page_unknown` priority 9999，对应 `PAGE_UNKNOWN` 的 DirectHit 兜底，不是模板节点。）

统计：

- 模板文件总数：**53 个，53 页一一对应，无复用**
- 总体积：**258,857 B ≈ 252.8 KiB**
- 平均单张：**4,884 B**
- 最大单张：**15,293 B**（`local/private_quarters.png`）
- 最小单张：**1,073 B**（`alas/ui/WAR_ARCHIVES_CHECK.png`）
- 阈值分布：**0.85 × 49 页、0.8 × 3 页（battle_pass / private_quarters / shop）、0.7 × 1 页（mail）**
- ROI 分布：**53 页全部是局部 ROI（0 页全屏）**，ROI 尺寸约 100–320 px，绝大多数在屏幕顶部/四角
- priority 范围：0–6（7 页）+ 217–504（46 页）+ 9999（unknown）

## 二、PAGE_CLASSIFY 在 MaaFramework 侧怎么执行

### 2.1 结构：1 个节点 + 54 项 next

`tools/alas2maa/out/pipeline/alas_nav_classify.json`：`PAGE_CLASSIFY` 只做 `DirectHit`，`next` 是 53 个 `PAGE_*` + `PAGE_UNKNOWN` 共 **54 项**；每个 `PAGE_*` 是独立节点（TemplateMatch、action=DoNothing、next=[]）。

### 2.2 命中即停，不是全部跑完

依据（文档 + 源码，强度：强）：

1. `MaaFramework/docs/zh_cn/3.1-任务流水线协议.md:206`：
   > 「按顺序识别 next 中的每个节点，只执行第一个识别到的。」
2. `MaaFramework/source/MaaFramework/Task/PipelineTask.cpp:303-351`：`recognize_list` 用 `for (const auto& node : list)` 顺序识别，命中即 `return node_name`；后续节点不再识别。
3. `PipelineTask.cpp:184` 把同一张 `image` 传给 `recognize_list`，同一轮 next 内只截一张图。

`PAGE_UNKNOWN` 是 DirectHit，永远在最后命中；因此「全页都不匹配」时才会扫满 53 页。

### 2.3 排序现状

`next` 严格按 `pages.json` 的 `priority` 升序：`main_white(0) → main(1) → … → exercise_prepare(6) → daily(217) → … → hospital(504) → unknown(9999)`。

实测命中位次（0-based，53 页口径）：

- 你给的 24 步（`maa-alas/episodes/ep_20261112_170223_mumu0` 等 6 个）：只访问 `main_white / campaign_menu / exercise / exercise_prepare`，平均位次 **4.0**（0–6）。
- 仓库顶层 `episodes/` 全部 414 个 episode、2550 次 classify：平均位次 **16.49**（0–47）。

也就是说：当前排序对「主界面 / 战役 / 演习」这类高频页非常有利（前 7 位），对岛屿/宿舍/商店等页则要扫到 28–45 位。

## 三、页面转移的可预测性

数据源：`maa-alas/graph/edges.json`。

| 指标 | 数值 |
|---|---|
| 边总数 | **126**（declared 113 / mechanized 10 / observed 3） |
| 涉及页 | 53（53 个真实页全部有出边；`page_unknown` 无出边） |
| 每页出边数 | 平均 **2.38**，最大 **13**（`page_main`、`page_main_white`），最小 **1** |
| 唯一目标页数 | 50（`Σ唯一目标 = 131`） |
| 下一跳候选页数（唯一目标 + 自环） | 平均 **3.47**，最大 **14**，最小 **2** |
| 出边数分布 | 1 条 30 页、2 条 10 页、3 条 3 页、4–5 条 5 页、6–8 条 3 页、9+ 条 2 页 |
| 2 跳闭包 + 自环 | 平均 **16.31** 页，最大 38 |

候选页数算式：`Σ(每页唯一目标数 + 1) / 53 = (131 + 53) / 53 = 3.47`。

出边最多的 12 页：

| 页 | 出边数 | 下一跳候选页数 |
|---|---:|---:|
| page_main | 13 | 14 |
| page_main_white | 13 | 14 |
| page_campaign_menu | 8 | 13 |
| page_dormmenu | 6 | 7 |
| page_island_phone | 6 | 7 |
| page_island | 5 | 6 |
| page_exercise | 4 | 5 |
| page_reshmenu | 4 | 5 |
| page_reward | 4 | 5 |
| page_academy | 4 | 5 |
| page_rpg_stage | 3 | 4 |
| page_campaign | 3 | 5 |
| （53 页平均） | **2.38** | **3.47** |

参考：2 跳闭包平均 16.31，与全部 episode 的平均命中位次 16.49 几乎重合，说明「当前排序的平均成本 ≈ 2 跳闭包」。

## 四、「邻居优先」能省多少

### 4.1 候选页数

已知当前页时，候选 = 出边唯一目标 ∪ {当前页}，平均 **3.47 页**（53 → 3.47，理论上限约 **15.3 倍**；把无出边的 `page_unknown` 算进去是 3.43）。

### 4.2 单次 classify 估算（两种假设，均为估算，不是实测）

**假设 A：完全按你给的口径**（classify ≈ 2000ms 全是 53 页匹配，且与页数线性）

- 每页 `2000 / 53 = 37.7ms`
- 邻居优先：`3.47 × 37.7 ≈ 131ms`
- 问题：该假设与实测位次冲突——24 步平均命中第 4 页，线性算下来 classify 应只需 ~150ms，而不是 2000ms。

**假设 B：用仓库 874 个 step 的回归**（`cost_ms ≈ 1312 + 22.46 × (before位次 + after位次)`，n=874，均值 2017ms、平均位次和 31.37；这是回归估算，不是实测）

- 当前匹配成本：`22.46 × 31.37 ≈ 705ms/步`
- 邻居优先后位次和 ≈ `3.47 × 2 = 6.94`：`22.46 × 6.94 ≈ 156ms`
- 预计节省 **≈ 0.55s/步**，平均步耗时 `2017ms → ~1468ms`（降幅约 27%）
- 你给的 24 步：位次和仅约 8，匹配成本约 180ms；邻居优先最多再省 0.1–0.2s，**4.3s 基本不变**。

**为什么和背景冲突**：`progressive.cpp:624-633` 在 classify 前会为记录器额外 `capture_png`，而 `run_task(PAGE_CLASSIFY)` 内部还要再截一张；一 step 两次 classify = 4 次截图。24 步数据每步 4.3s、匹配只占 ~0.2s，说明固定开销（截图/IPC + click + `settle_ms=350`）才是主体。

### 4.3 单步 4.3s 能降到多少

- 按假设 A（上限）：`4.3s - 4.0s + 2×0.131s ≈ 0.56s`
- 按假设 B（回归）：`4.3s → 约 1.5s`；若 24 步那台设备的固定开销就是 4.0s，则仍约 4.1s
- 结论：**邻居优先只能优化模板匹配段；要真正打掉 4.3s，优先解决 4 次截图与 settle，而不是 53 页。**

### 4.4 风险与兜底

漏页场景：

1. 弹窗/公告/网络错误页不在邻居集合内，会一路扫到 `PAGE_UNKNOWN`
2. 意外跳转（点错、动画未结束、一次跳两页）
3. 页面假阴性（0.85 阈值在低画质/缩放窗口下漏判）
4. `edges.json` 以 declared 为主（113/126），可能包含未观测边，也可能缺边

兜底策略（建议）：

- 候选集固定加入全局白名单：`page_unknown`、`page_main_white`、`page_main`、弹窗类页
- 邻居扫描未命中 → **同一次 classify 内立刻全量 53 页重扫**，不要等到下一步
- 连续 2 次全量仍未命中 → 返回 `PAGE_UNKNOWN` 并暂停流程，不继续点击
- 每步用 after 页校验是否等于预期目标；不等即按「意外跳转」处理
- 优先只用 `observed/mechanized` 边，`declared` 边按需加入

## 五、改动代价评估（不实施）

| 层 | 改什么 | 风险 | 评价 |
|---|---|---|---|
| MaaFramework pipeline（生成的 JSON） | 生成 53 个 `PAGE_CLASSIFY_<page>` 变体，每个 `next` 只放邻居；或改用 `set_classifier`（`progressive.hpp:110`，当前 0 调用）动态切入口 | 中：pipeline 体积 ×53、必须与 `edges.json` 同步；MaaFramework 不用改 | 可行但不优雅 |
| `Progressive::classify`（`src/progressive.cpp:620`） | 把 `:636` 的 `run_task(classify_entry_, "", 8000, …)` 第二参数换成 override：`{"PAGE_CLASSIFY":{"next":[邻居+兜底]}}`，候选由已加载的 `nav_edges_`（`progressive.hpp:264`）+ 上一次页面构造 | **低–中**：`Context.cpp:412-421` 的 override 以资源节点为默认值做局部合并，只传 `next` 即可，其余字段不变；不需要重编 MaaFramework | **推荐**，改动集中在 MCP 侧，约 30–50 行 |
| `RouteCache`（`include/maa_mcp/route_cache.hpp`） | 缓存的是 BFS 路径规划结果，不参与识别 | 低，但**无效**：不会减少 classify 的模板数 | 不适用 |

建议顺序：先在 `classify()` 记录 `probes.size()` 与两段耗时（截图 vs `run_task`），确认匹配占比；若 < 30%，先做截图复用/减少 settle，再决定是否上邻居优先。邻居优先实现时选 `progressive.cpp` 的 override 层，并保留「未命中全量重扫」的兜底。
