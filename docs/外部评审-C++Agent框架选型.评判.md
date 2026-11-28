# 外部评审（C++ Agent 框架选型）评判

> 被评对象：`docs/外部评审-C++Agent框架选型.md`（561 行 / 73,511 B）
> 任务书：`docs/_评审任务书.md`
> 方法：每条结论都用本仓库「文件:行」或命令输出核对；不复述原文观点。
> 数据口径：**顶层 `episodes/`（414 个 trace / 1024 步）**，不用 `maa-alas/episodes/` 的 24 步小样本
> （后者是偏慢子集，中位 4311 ms，属 p90 尾部）。

## 0. 三句话结论

1. **方向对**：不换 Agent 框架、MAA 当执行内核——正是本仓库现状（C++ 同进程执行层）。
2. **文章的「换内核不变快」成立**，但它和我们此前都把"53 页匹配"当大头，**实测差两个数量级**：
   全量 53 页模板匹配 **20.35 ms**（0.384 ms/页），而单步中位 **1248 ms**。
3. **单步耗时主体是"截图"**：一 step 至少 4 次截屏（2 次 classify × 2 张，见 §四），
   `settle` 350 ms 次之；识别不足 4%。所以"缩页数"不是 JIT 的落点。

---

## 一、关键事实主张逐条对照

| # | 文章主张 | 本仓库证据 | 结论 |
| --- | --- | --- | --- |
| 1 | Agent Server 有 Issue #1118（`get_task_detail()` O(N)，几小时后回调几十秒） | `maa-mcp/src/maa_api.cpp`：`MAA_API_FN` 声明 **79**、`MAA_RESOLVE` **61**，含 `Agent` 的 **0**；`MaaAgentServerAPI.h` 仅在 `third_party/MaaFramework/include`，全仓无 `MaaAgentServer` 调用 | **不适用**：我们不启用 AgentServer，路径没接进来 |
| 2 | MAA 对 MuMu 有 `EmulatorExtras`（IPC 直连），Very Fast / Lossless | `maa_api.cpp:434-445` 拼 `{"extras":{"mumu":{...}}}`；`mcp_tools.cpp:126-127` 映射 `screencap:"emulator_extras"`；参数见 `mcp_tools.cpp:601-603` | **部分支持**：通道/参数齐备，但默认走 `MaaAdbScreencapMethod_Default`（`maa_api.cpp:450`），需 opt-in；**未真机验证** |
| 3 | 换 MAA 的 C++ 内核不会让 Agent 变快，99% 时间在等截图 | 1024 步：median **1248 ms**、mean 2352、p90 4684；53 页全量模板匹配 **20.35 ms**（cv2 实测 0.384 ms/页）；每 classify 前还有一次额外 `capture_png`（`progressive.cpp:624-633`） | **成立，且可定量**：识别 <4%，截屏+`settle` 占九成 |
| 4 | MAA 没有内置 JIT | `MaaFramework/source` grep `\bJIT\b|JustInTime` = **0**；本仓库有 9 个 JIT 组件（`task_index`/`route_cache`/`node_cache`/`jit_stats`/`disk_cache`/`usage_view`/`guard` …）+ `compile.py` 的 L1→L2 固化 | **对 MAA 成立，对本仓库不成立** |
| 5 | 必须把 JIT 固化放进 `CustomAction` | `MaaResource.h:40-44` 有注册接口，但 `pipeline/*.json` 里 `"Custom"` 出现 **0 次**；固化在编译期（`compile.py:216`）+ 运行期缓存 | **不同，且不该做** |

**文章把"JIT 固化"当成未来要做的事——这点它错了，本仓库已经在做**：
`compile.py:2` 自述「L1 图 → L2 pipeline，把可机械执行的边编译成 MAA 节点」；
闸门 `compile.py:30 TASK_PROMOTE_SUPPORT = 3`；产物 33 个任务在
`tools/alas2maa/out/pipeline/alas_nav_tasks.json`。

**为什么不该搬进 CustomAction**：固化产物是 JSON 节点，可离线校验（`dry_run_check` 33/33、18 个单测全 device-free）；
搬进回调就不可离线测，且每次动作都被调一遍 = 把"编译"降级成"每次重算"。

---

## 二、三条路径的增量价值

### 路径一：MAI（Planner-Executor-Verifier + pHash + 循环检测）→ **只借一块，且暂不做**

| MAI | 本仓库 | 位置 |
| --- | --- | --- |
| Planner | `maa_plan` + `plan.py --check/--simulate` | `plan_runner.cpp`、`maa-alas/plan.py` |
| Executor | `maa_task` / `maa_click_node` | `progressive.cpp:1800` / `:879` |
| Verifier | `expect_page` + `outcome`(reached/claimed/empty/rejected) + 负证据降级 | `progressive.cpp:679`、`recovery.hpp`、`graph/negatives.jsonl` |
| pHash 校验 | **无**；我们判"是否生效"用语义（页面名到达 + outcome 达标） | — |
| 循环检测 | `recovery.max_attempts`、`max_dismiss_per_step`、watch deadline | `recovery.hpp`、`watch_policy.hpp` |

**判断**：架构不照搬（语义校验强于像素相似度）；pHash 的"廉价帧比较"思想可借，
但分类只占 <4%，**现在做它收益小于新增误判风险**（帧误判会把"已变"当成"没变"）。

### 路径二：GAIA C++（编译进宿主，零 IPC）→ **不需要（重复造轮子）**

`mcp_server.cpp:166 handle_line()` 与 `Progressive` 同进程；`LoadLibraryA`（`maa_api.cpp:131`）直连 DLL；
实测 `tools/call` 往返 **median 0.04 ms**。GAIA 是 LLM agent 运行时，不解决截图/等待这两件真正费时的事。

### 路径三：Agno（Python，40ms/循环）→ **不需要，边界划得对**

`40 / 1248 = 3.2%`（中位）/ `40 / 2352 = 1.7%`（均值）。`maa-alas` 15 个脚本全部离线
（compile/induct/coverage/usage/safety/lint/cli），在线热路径 100% 在 C++。**边界正确，不需要改。**

---

## 三、用户构想的三件事

### 3.1 「省去 MCP 宿主开销」——**本仓库不存在这个开销**

`mcp_server.cpp:166` 的 `handle_line()` 与执行层同进程直调；`tools/call` 往返 **0.04 ms**，
对 1248 ms 中位步长是 **0.003%**。跨进程只有 agent↔server 的 stdio，每步一次、不随步数增长。

### 3.2 「宿主直接设为 MAA 二改版」——**没有 fork，也不该 fork**

`maa-mcp/third_party/MaaFramework/`：**0 个 `.cpp`、57 个 `.h`**；运行时 `LoadLibraryA`（`maa_api.cpp:131`）。
现状是「同进程 + 直连 DLL」。要改的东西都在我们这层，模板漂移已由 `maa-alas/local/nodes.json`（14 条）覆盖，fork 收益 0、代价是跟不动上游。

### 3.3 「JIT 优化随时间加快」——**已在做，但天花板是截屏不是 JIT**

闸门 `compile.py:30`；固化后 `maa_task` 读编译产物 + 索引，不再调 LLM。
实测 JIT 收益：节点集合 19.09 → 2.90 ms、跨进程冷启动 27.3 → 9.5 ms。
但中位步长 1248 ms 里 JIT 省的是十几毫秒的"准备"，**不是"操作"**。

---

## 四、只补一件事：去掉 classify 前的重复截图（记录器开销）

### 现状（文件:行）

`Progressive::classify`（`progressive.cpp:620`）：

```cpp
if (keep_shot) {                       // :624  记录器启用时
    session_.capture_png(...)          // :631  额外截一张
    recorder_.save_shot(png, shot, ...);
}
session_.run_task(classify_entry_, ...) // :636  内部 PipelineTask 还会再截一张
```

而 `run_task(PAGE_CLASSIFY)` 内部在 `MaaFramework/source/MaaFramework/Task/PipelineTask.cpp`
里 `need_screencap ? screencap() : ...` 必然再截一次。

**所以每步 = 2 次 classify × 2 张截图 = 4 张截图**；只有记录器启用时才有这第二张，
而**我们所有 `cost_ms` 都在记录器启用下测得**——即：我们测到的耗时里，有一半截图是"为了测量而付的"。

### 改什么

`keep_shot` 分支不再预先 `capture_png`，改为 classifiy 结束后用
`MaaControllerCachedImage`（已绑定：`MAA_API_FN(MaaControllerCachedImage)`）把 `run_task` 用的同一帧编码保存。

### 为什么它比其他候选更值得

| 候选 | 收益 | 判断 |
| --- | --- | --- |
| 邻居优先（53→3.47 页） | 每 classify ≤ **20 ms**（全量 53 页才 20.35 ms） | 收益 <2%，且有漏页风险 |
| 换 Agent 框架 | 40 ms/步 = 1.7%~3.2% | 引入新运行时，不划算 |
| 减少 settle 350 ms | 最多 350 ms/步 | 会改变"等动画"语义，需真机校准 |
| **去掉重复截图** | **最多 2 张/步**（按 1248 ms 中位、4 张 ≈ 900 ms 估，约 **450 ms/步 ≈ 36%**） | 不改语义，只去掉纯浪费 |

### 怎么验证

1. mock 计数器：`MaaControllerPostScreencap` 调用次数，断言「记录模式下每步 screencap 次数 = 2」→ 改造后 = 1；
2. 真机：同一任务 3 轮对比 `cost_ms` 中位数（改造前/后）；
3. 回归：`dry_run_check 33/33`、18 个 C++ 单测、`guard_check` 不变。

---

## 五、任务书 §5：53 页能否缩到 5~10 页

**结论：机制已存在、技术上可行，但收益被高估——上限是每次 classify 约 20 ms。**

### 机制已在

- `maa-alas/graph/pages.json` **54 个页面全部带 `priority`**（0..504，`page_unknown`=9999）；
- `tools/alas2maa/build_classify.py:96-115` 明确「pages.json → 探测顺序」；
- 产物 `PAGE_CLASSIFY.next` 长度 **54**，`recognize_list` 是**命中即 return**
  （`MaaFramework/source/MaaFramework/Task/PipelineTask.cpp:349`），所以顺序真的决定跑了多少页。

### 按频次重排能省多少（2550 条真实 before/after 页观测）

| 方案 | 平均识别次数 | 相对现状 |
| --- | --- | --- |
| 现状（声明顺序） | **17.5** | — |
| 只提 top5 | 8.6 | −51% |
| 全按频次 | **5.1** | −71% |

### 换算成毫秒

- 实测 0.384 ms/页 → 17.5 页 **6.7 ms**，5.1 页 **2.0 ms**，**差 4.8 ms/classify**；
- 一 step 两次 classify → **差约 9.6 ms**；对中位 1248 ms = **0.8%**；
- 即便按最坏（每 classify 全量 53 页）也只有 **20.35 ms**。

### 为什么 Trae 那份回归式的斜率不能当匹配成本

它给出 `cost_ms ≈ 1312 + 22.46 × (before位次 + after位次)`（n=874）。
按这个斜率，53 页全扫应是 `22.46 × 53 ≈ 1190 ms`——**与直接微基准 20.35 ms 冲突 58 倍**。
更合理的解释：位次与"页面类型"强相关（排后面的多是重资源页/长动画页），
斜率捕捉到的是**页面加载时长**，不是模板匹配。因此该回归可用于"固定开销确实占主体"的结论，
但**不能用于估算邻居优先的收益**。

### 结论

邻居优先可以做，但**上限 20 ms/classify**；要做必须先解决漏页兜底
（候选未命中 → 同一 classify 内立刻全量重扫）。它**不是**"JIT 加快"的落点，
落点在 §四 的重复截图与 `settle`。

---

## 附：三处口径更正（以本仓库实测为准）

| 项 | 原口径 | 实测 |
| --- | --- | --- |
| 单步耗时 | 4288 ms（`maa-alas/episodes/` 24 步，p90 尾部） | **median 1248 / mean 2352**（顶层 `episodes/` 1024 步） |
| `MAA_API_FN` | 120 个 | 声明 **79** / resolve **61**（Agent 0） |
| `third_party/MaaFramework` | 93 个头文件 | **57** 个 `.h`、**0** 个 `.cpp`；`LoadLibraryA` 在 `maa_api.cpp:131` |
